// SPDX-License-Identifier: MIT
#include "kit_host.h"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <locale.h>
#include <string_view>
#include <sys/stat.h>
#if defined(__APPLE__)
#include <xlocale.h>
#endif

namespace sp16plugins::kit
{

// ---- Library ----------------------------------------------------------------------------------------------------

std::string resolveBinary(const std::string& path)
{
    struct stat st{};
    if (stat(path.c_str(), &st) != 0)
        return {};
    if (! S_ISDIR(st.st_mode))
        return path;
    // A macOS bundle: Foo.clap/Contents/MacOS/Foo
    std::string base = path;
    while (! base.empty() && base.back() == '/')
        base.pop_back();
    std::string name = base.substr(base.find_last_of('/') + 1);
    if (name.size() > 5 && name.compare(name.size() - 5, 5, ".clap") == 0)
        name.resize(name.size() - 5);
    const std::string candidate = base + "/Contents/MacOS/" + name;
    return stat(candidate.c_str(), &st) == 0 && ! S_ISDIR(st.st_mode) ? candidate : std::string{};
}

Library::~Library()
{
    close();
}

bool Library::open(const std::string& path, std::string& error)
{
    close();
    std::error_code ec;
    path_ = std::filesystem::absolute(path, ec).string();
    if (ec)
    {
        error = "cannot resolve the plug-in path: " + ec.message();
        return false;
    }
    const std::string binary = resolveBinary(path_);
    if (binary.empty())
    {
        error = "no such file or bundle binary";
        return false;
    }
    handle_ = dlopen(binary.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (! handle_)
    {
        const char* e = dlerror();
        error = e ? e : "dlopen failed";
        return false;
    }
    entry_ = static_cast<const clap_plugin_entry_t*>(dlsym(handle_, "clap_entry"));
    if (! entry_)
    {
        error = "no clap_entry symbol";
        dlclose(handle_);
        handle_ = nullptr;
        return false;
    }
    report_ = reinterpret_cast<sp16plugins_conformance_report_fn>(dlsym(handle_, SP16PLUGINS_CONFORMANCE_REPORT_SYMBOL));
    return true;
}

bool Library::init()
{
    if (! entry_ || initialized_ || ! entry_->init)
        return initialized_;
    initialized_ = entry_->init(path_.c_str());
    return initialized_;
}

void Library::deinit()
{
    if (entry_ && initialized_ && entry_->deinit)
        entry_->deinit();
    initialized_ = false;
}

void Library::close()
{
    deinit();
    if (handle_)
        dlclose(handle_);
    handle_ = nullptr;
    entry_ = nullptr;
    report_ = nullptr;
}

void Library::abandon()
{
    handle_ = nullptr;
    entry_ = nullptr;
    report_ = nullptr;
    initialized_ = false;
}

const clap_plugin_factory_t* Library::pluginFactory() const
{
    return entry_ && initialized_ && entry_->get_factory
               ? static_cast<const clap_plugin_factory_t*>(entry_->get_factory(CLAP_PLUGIN_FACTORY_ID))
               : nullptr;
}

const clap_preset_discovery_factory_t* Library::presetFactory() const
{
    if (! entry_ || ! initialized_ || ! entry_->get_factory)
        return nullptr;
    auto* f = static_cast<const clap_preset_discovery_factory_t*>(entry_->get_factory(CLAP_PRESET_DISCOVERY_FACTORY_ID));
    if (! f)
        f = static_cast<const clap_preset_discovery_factory_t*>(
            entry_->get_factory(CLAP_PRESET_DISCOVERY_FACTORY_ID_COMPAT));
    return f;
}

// ---- AudioThread --------------------------------------------------------------------------------------------------

AudioThread::AudioThread()
{
    std::unique_lock<std::mutex> hold(lock_);
    thread_ = std::thread([this] { loop(); });
    wake_.wait(hold, [this] { return id_ != std::thread::id{}; });
}

AudioThread::~AudioThread()
{
    stop();
}

void AudioThread::stop()
{
    {
        std::lock_guard<std::mutex> hold(lock_);
        quit_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable())
        thread_.join();
}

void AudioThread::run(const std::function<void()>& job)
{
    std::unique_lock<std::mutex> hold(lock_);
    if (quit_)
        return;
    job_ = &job;
    done_ = false;
    wake_.notify_all();
    wake_.wait(hold, [this] { return done_; });
    job_ = nullptr;
}

void AudioThread::loop()
{
    std::unique_lock<std::mutex> hold(lock_);
    id_ = std::this_thread::get_id();
    wake_.notify_all();
    for (;;)
    {
        wake_.wait(hold, [this] { return quit_ || (job_ && ! done_); });
        if (quit_)
            return;
        const auto* job = job_;
        hold.unlock();
        (*job)();
        hold.lock();
        done_ = true;
        wake_.notify_all();
    }
}

// ---- Host -------------------------------------------------------------------------------------------------------

namespace
{
Host& self(const clap_host_t* h)
{
    return *static_cast<Host*>(h->host_data);
}

void paramsRescan(const clap_host_t* h, clap_param_rescan_flags)
{
    self(h).mainOnly("clap_host_params.rescan");
    ++self(h).paramRescans;
}
void paramsClear(const clap_host_t* h, clap_id, clap_param_clear_flags)
{
    self(h).mainOnly("clap_host_params.clear");
}
void paramsRequestFlush(const clap_host_t* h)
{
    self(h).notAudio("clap_host_params.request_flush");
    self(h).flushPending = true;
}
const clap_host_params_t hostParams = {paramsRescan, paramsClear, paramsRequestFlush};

void logLog(const clap_host_t* h, clap_log_severity severity, const char* msg)
{
    static const char* const names[] = {"debug", "info", "warning", "error", "fatal", "host-misbehaving",
                                        "plugin-misbehaving"};
    const char* name = severity >= 0 && severity <= 6 ? names[severity] : "?";
    self(h).addLog(std::string(name) + ": " + (msg ? msg : ""));
}
const clap_host_log_t hostLog = {logLog};

bool isMain(const clap_host_t* h)
{
    return std::this_thread::get_id() == self(h).mainThread();
}
bool isAudio(const clap_host_t* h)
{
    return std::this_thread::get_id() == self(h).audioThread();
}
const clap_host_thread_check_t hostThreadCheck = {isMain, isAudio};

void stateDirty(const clap_host_t* h)
{
    self(h).mainOnly("clap_host_state.mark_dirty");
    ++self(h).stateMarks;
}
const clap_host_state_t hostState = {stateDirty};

void latencyChanged(const clap_host_t* h)
{
    self(h).mainOnly("clap_host_latency.changed");
}
const clap_host_latency_t hostLatency = {latencyChanged};

void tailChanged(const clap_host_t* h)
{
    self(h).audioOnly("clap_host_tail.changed");
    ++self(h).tailChanges;
}
const clap_host_tail_t hostTail = {tailChanged};

uint32_t noteDialects(const clap_host_t* h)
{
    self(h).mainOnly("clap_host_note_ports.supported_dialects");
    return CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
}
void noteRescan(const clap_host_t* h, uint32_t)
{
    self(h).mainOnly("clap_host_note_ports.rescan");
    ++self(h).noteRescans;
}
const clap_host_note_ports_t hostNotePorts = {noteDialects, noteRescan};

void noteNamesChanged(const clap_host_t* h)
{
    self(h).mainOnly("clap_host_note_name.changed");
}
const clap_host_note_name_t hostNoteName = {noteNamesChanged};

bool audioRescanSupported(const clap_host_t* h, uint32_t)
{
    self(h).mainOnly("clap_host_audio_ports.is_rescan_flag_supported");
    return false;
}
void audioRescan(const clap_host_t* h, uint32_t)
{
    self(h).mainOnly("clap_host_audio_ports.rescan");
}
const clap_host_audio_ports_t hostAudioPorts = {audioRescanSupported, audioRescan};

void remoteChanged(const clap_host_t* h)
{
    self(h).mainOnly("clap_host_remote_controls.changed");
}
void remoteSuggest(const clap_host_t* h, clap_id)
{
    self(h).mainOnly("clap_host_remote_controls.suggest_page");
}
const clap_host_remote_controls_t hostRemote = {remoteChanged, remoteSuggest};

void presetError(const clap_host_t* h, uint32_t, const char*, const char*, int32_t, const char* msg)
{
    self(h).mainOnly("clap_host_preset_load.on_error");
    ++self(h).presetErrors;
    self(h).addLog(std::string("preset-load error: ") + (msg ? msg : ""));
}
void presetLoaded(const clap_host_t* h, uint32_t, const char*, const char*)
{
    self(h).mainOnly("clap_host_preset_load.loaded");
}
const clap_host_preset_load_t hostPresetLoad = {presetError, presetLoaded};

void screenRedraw(const void* clapHost) // any thread (SPEC 9.1)
{
    const auto* h = static_cast<const clap_host_t*>(clapHost);
    ++self(h).redrawRequests;
    self(h).redrawPending = true;
}
const sixteen_host_screen_t hostScreen = {sizeof(sixteen_host_screen_t), SIXTEEN_SCREEN_VERSION, screenRedraw};

void requestRestart(const clap_host_t* h)
{
    ++self(h).restartRequests;
}
void requestProcess(const clap_host_t* h)
{
    self(h).processPending = true;
}
void requestCallback(const clap_host_t* h)
{
    self(h).callbackPending = true;
}
} // namespace

Host::Host(Offer offer, std::thread::id mainThread, std::thread::id audioThread)
    : offer_(offer), main_(mainThread), audio_(audioThread)
{
    const bool plain = offer == Offer::OtherStrings; // a plug-in must not depend on the host's strings (SPEC 14.3)
    host_.clap_version = CLAP_VERSION;
    host_.host_data = this;
    host_.name = plain ? "x" : "sp16plugins-check";
    host_.vendor = plain ? "" : "sp16plugins";
    host_.url = plain ? "about:blank" : "";
    host_.version = plain ? "0" : "0.2.0";
    host_.get_extension = &Host::getExtension;
    host_.request_restart = requestRestart;
    host_.request_process = requestProcess;
    host_.request_callback = requestCallback;
}

const void* Host::getExtension(const clap_host_t* h, const char* id)
{
    if (self(h).offer_ == Offer::None || ! id)
        return nullptr;
    if (! std::strcmp(id, CLAP_EXT_PARAMS))
        return &hostParams;
    if (! std::strcmp(id, CLAP_EXT_LOG))
        return &hostLog;
    if (self(h).offer_ == Offer::LogAndParams)
        return nullptr;
    if (! std::strcmp(id, CLAP_EXT_THREAD_CHECK))
        return &hostThreadCheck;
    if (! std::strcmp(id, CLAP_EXT_STATE))
        return &hostState;
    if (! std::strcmp(id, CLAP_EXT_LATENCY))
        return &hostLatency;
    if (! std::strcmp(id, CLAP_EXT_TAIL))
        return &hostTail;
    if (! std::strcmp(id, CLAP_EXT_NOTE_PORTS))
        return &hostNotePorts;
    if (! std::strcmp(id, CLAP_EXT_NOTE_NAME)) // SPEC 14.1: the checker reads note names (4.11)
        return &hostNoteName;
    if (! std::strcmp(id, CLAP_EXT_AUDIO_PORTS))
        return &hostAudioPorts;
    if (! std::strcmp(id, CLAP_EXT_REMOTE_CONTROLS) || ! std::strcmp(id, CLAP_EXT_REMOTE_CONTROLS_COMPAT))
        return &hostRemote;
    if (! std::strcmp(id, CLAP_EXT_PRESET_LOAD) || ! std::strcmp(id, CLAP_EXT_PRESET_LOAD_COMPAT))
        return &hostPresetLoad;
    if (! std::strcmp(id, SIXTEEN_EXT_SCREEN_HOST) && self(h).offer_ != Offer::ScreenV1)
        return &hostScreen;
    return nullptr;
}

void Host::mainOnly(const char* what)
{
    if (std::this_thread::get_id() != main_)
    {
        std::lock_guard<std::mutex> hold(lock_);
        threadErrors_.push_back(std::string(what) + " called off the main thread");
    }
}

void Host::audioOnly(const char* what)
{
    if (std::this_thread::get_id() != audio_)
    {
        std::lock_guard<std::mutex> hold(lock_);
        threadErrors_.push_back(std::string(what) + " called off the audio thread");
    }
}

void Host::notAudio(const char* what)
{
    if (std::this_thread::get_id() == audio_)
    {
        std::lock_guard<std::mutex> hold(lock_);
        threadErrors_.push_back(std::string(what) + " called on the audio thread");
    }
}

void Host::addLog(const std::string& line)
{
    if (printLog)
        std::fprintf(stderr, "  plug-in log: %s\n", line.c_str());
}

std::vector<std::string> Host::takeThreadErrors()
{
    std::lock_guard<std::mutex> hold(lock_);
    auto out = std::move(threadErrors_);
    threadErrors_.clear();
    return out;
}

void Host::pump(const clap_plugin_t* plugin)
{
    if (callbackPending.exchange(false) && plugin && plugin->on_main_thread)
        plugin->on_main_thread(plugin);
}

// ---- Events -----------------------------------------------------------------------------------------------------

EventList::EventList()
{
    iface_.ctx = this;
    iface_.size = [](const clap_input_events_t* list) -> uint32_t
    { return static_cast<const EventList*>(list->ctx)->size(); };
    iface_.get = [](const clap_input_events_t* list, uint32_t index) -> const clap_event_header_t*
    {
        const auto* self = static_cast<const EventList*>(list->ctx);
        return index < self->items_.size() ? &self->items_[index].header : nullptr;
    };
}

void EventList::note(uint16_t type, uint32_t time, int16_t key, int32_t id, double velocity, int16_t channel,
                     int16_t port)
{
    Storage s{};
    s.note.header = {sizeof(clap_event_note_t), time, CLAP_CORE_EVENT_SPACE_ID, type, 0};
    s.note.note_id = id;
    s.note.port_index = port;
    s.note.channel = channel;
    s.note.key = key;
    s.note.velocity = velocity;
    items_.push_back(s);
}

void EventList::midi(uint32_t time, uint8_t status, uint8_t data1, uint8_t data2, uint16_t port)
{
    Storage s{};
    s.midi.header = {sizeof(clap_event_midi_t), time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI, 0};
    s.midi.port_index = port;
    s.midi.data[0] = status;
    s.midi.data[1] = data1;
    s.midi.data[2] = data2;
    items_.push_back(s);
}

void EventList::param(uint32_t time, clap_id id, double value, void* cookie)
{
    Storage s{};
    s.param.header = {sizeof(clap_event_param_value_t), time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0};
    s.param.param_id = id;
    s.param.cookie = cookie;
    s.param.note_id = -1;
    s.param.port_index = -1;
    s.param.channel = -1;
    s.param.key = -1;
    s.param.value = value;
    items_.push_back(s);
}

void EventList::gesture(uint16_t type, uint32_t time, clap_id id)
{
    Storage s{};
    s.gesture.header = {sizeof(clap_event_param_gesture_t), time, CLAP_CORE_EVENT_SPACE_ID, type, 0};
    s.gesture.param_id = id;
    items_.push_back(s);
}

void EventList::transport(const clap_event_transport_t& t)
{
    Storage s{};
    s.transport = t;
    items_.push_back(s);
}

void EventList::push(const clap_event_header_t& e)
{
    Storage s{};
    std::memcpy(&s, &e, std::min<std::size_t>(e.size, sizeof s));
    items_.push_back(s);
}

OutEvents::OutEvents()
{
    items.reserve(256);
    iface_.ctx = this;
    iface_.try_push = [](const clap_output_events_t* list, const clap_event_header_t* e) -> bool
    {
        auto* self = static_cast<OutEvents*>(list->ctx);
        if (! e || e->space_id != CLAP_CORE_EVENT_SPACE_ID || self->items.size() >= 4096)
            return true;
        if (e->type == CLAP_EVENT_PARAM_VALUE && e->size >= sizeof(clap_event_param_value_t))
        {
            const auto* p = reinterpret_cast<const clap_event_param_value_t*>(e);
            self->items.push_back({e->type, p->param_id, p->value});
        }
        else if ((e->type == CLAP_EVENT_PARAM_GESTURE_BEGIN || e->type == CLAP_EVENT_PARAM_GESTURE_END) &&
                 e->size >= sizeof(clap_event_param_gesture_t))
            self->items.push_back({e->type, reinterpret_cast<const clap_event_param_gesture_t*>(e)->param_id, 0});
        return true;
    };
}

// ---- Ports and buffers ------------------------------------------------------------------------------------------

bool readPorts(const clap_plugin_t* plugin, Ports& ports)
{
    ports = {};
    const auto* ext = static_cast<const clap_plugin_audio_ports_t*>(plugin->get_extension(plugin, CLAP_EXT_AUDIO_PORTS));
    if (! ext || ! ext->count || ! ext->get)
        return false;
    for (int dir = 0; dir < 2; ++dir)
    {
        const bool input = dir == 0;
        const uint32_t n = std::min<uint32_t>(ext->count(plugin, input), 64);
        for (uint32_t i = 0; i < n; ++i)
        {
            clap_audio_port_info_t info{};
            if (! ext->get(plugin, i, input, &info))
            {
                // Keep the index: buffer k is port k (CLAP). A port it cannot describe gets no channels.
                ++ports.failedGets;
                (input ? ports.in : ports.out).push_back({CLAP_INVALID_ID, 0, 0, "(get failed)"});
                continue;
            }
            PortInfo p;
            p.id = info.id;
            p.channels = std::min<uint32_t>(info.channel_count, 64);
            p.flags = info.flags;
            info.name[sizeof info.name - 1] = '\0';
            p.name = info.name;
            (input ? ports.in : ports.out).push_back(p);
        }
    }
    return true;
}

void Buffers::setup(const Ports& ports, uint32_t maxFrames)
{
    auto build = [maxFrames](const std::vector<PortInfo>& list, auto& data, auto& ptrs, auto& bufs)
    {
        data.assign(list.size(), {});
        ptrs.assign(list.size(), {});
        bufs.assign(list.size(), clap_audio_buffer_t{});
        for (std::size_t p = 0; p < list.size(); ++p)
        {
            data[p].assign(list[p].channels, std::vector<float>(maxFrames, 0.0f));
            for (auto& ch : data[p])
                ptrs[p].push_back(ch.data());
            bufs[p].data32 = ptrs[p].empty() ? nullptr : ptrs[p].data();
            bufs[p].data64 = nullptr;
            bufs[p].channel_count = list[p].channels;
            bufs[p].latency = 0;
            bufs[p].constant_mask = 0;
        }
    };
    build(ports.in, inData_, inPtr_, inBuf_);
    build(ports.out, outData_, outPtr_, outBuf_);
}

// ---- Streams ----------------------------------------------------------------------------------------------------

OStream::OStream(std::size_t maxChunk) : maxChunk_(maxChunk ? maxChunk : 1)
{
    iface_.ctx = this;
    iface_.write = [](const clap_ostream_t* s, const void* buffer, uint64_t size) -> int64_t
    {
        auto* self = static_cast<OStream*>(s->ctx);
        if (! buffer && size)
            return -1;
        const auto n = static_cast<std::size_t>(std::min<uint64_t>(size, self->maxChunk_));
        const auto* bytes = static_cast<const uint8_t*>(buffer);
        self->data.insert(self->data.end(), bytes, bytes + n);
        return static_cast<int64_t>(n);
    };
}

IStream::IStream(std::vector<uint8_t> bytes, std::size_t maxChunk) : data_(std::move(bytes)), maxChunk_(maxChunk ? maxChunk : 1)
{
    iface_.ctx = this;
    iface_.read = [](const clap_istream_t* s, void* buffer, uint64_t size) -> int64_t
    {
        auto* self = static_cast<IStream*>(s->ctx);
        if (! buffer && size)
            return -1;
        const std::size_t left = self->data_.size() - self->pos_;
        const auto n = static_cast<std::size_t>(std::min<uint64_t>(std::min<uint64_t>(size, left), self->maxChunk_));
        if (n)
            std::memcpy(buffer, self->data_.data() + self->pos_, n);
        self->pos_ += n;
        return static_cast<int64_t>(n);
    };
}

// ---- params-v1 ----------------------------------------------------------------------------------------------------

namespace
{
// The "C" locale for this thread while it lives: a plug-in may have set another (a decimal comma) with setlocale.
class CLocale
{
  public:
    CLocale() : c_(newlocale(LC_ALL_MASK, "C", static_cast<locale_t>(nullptr))), old_(c_ ? uselocale(c_) : nullptr) {}
    ~CLocale()
    {
        if (c_)
        {
            uselocale(old_);
            freelocale(c_);
        }
    }
    CLocale(const CLocale&) = delete;
    CLocale& operator=(const CLocale&) = delete;

  private:
    locale_t c_, old_;
};
} // namespace

std::string writeParamsV1(const std::vector<std::pair<clap_id, double>>& values)
{
    const CLocale c;
    std::string out = "params-v1:[";
    bool first = true;
    for (const auto& [id, v] : values)
    {
        if (! std::isfinite(v))
            continue;
        char item[64];
        std::snprintf(item, sizeof item, "%s[%u,%.17g]", first ? "" : ",", static_cast<unsigned>(id), v);
        out += item;
        first = false;
    }
    return out + "]";
}

namespace
{
// The decimal spelling decides whether an id is integral. Converting to a double first can round a fraction to
// a whole number, including underflow to zero.
bool isNonnegativeInteger(std::string_view token)
{
    const auto marker = token.find_first_of("eE");
    const auto coefficient = token.substr(0, marker);
    const auto lastDigit = coefficient.find_last_of("123456789");
    if (lastDigit == std::string_view::npos)
        return true; // both spellings of zero
    if (coefficient.front() == '-')
        return false;

    const auto dot = coefficient.find('.');
    const auto point = dot == std::string_view::npos ? coefficient.size() : dot;
    if (marker == std::string_view::npos)
        return lastDigit < point;

    auto exponent = token.substr(marker + 1);
    const bool negative = exponent.front() == '-';
    if (negative || exponent.front() == '+')
        exponent.remove_prefix(1);
    std::size_t places = 0;
    if (std::from_chars(exponent.data(), exponent.data() + exponent.size(), places).ec == std::errc::result_out_of_range)
        return ! negative;
    if (negative)
        return lastDigit < point && places <= point - lastDigit - 1;
    return lastDigit < point || places >= lastDigit - point;
}

struct Json
{
    const std::string& s;
    std::size_t i;
    void ws()
    {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r'))
            ++i;
    }
    bool eat(char c)
    {
        ws();
        if (i < s.size() && s[i] == c)
        {
            ++i;
            return true;
        }
        return false;
    }
    static bool digit(char c) { return c >= '0' && c <= '9'; }
    // One JSON number (RFC 8259 section 6), with its spelling when the caller needs it.
    bool number(double& v, std::string_view* spelling = nullptr)
    {
        ws();
        const std::size_t start = i;
        if (i < s.size() && s[i] == '-')
            ++i;
        if (i >= s.size() || ! digit(s[i]))
            return false;
        if (s[i] == '0')
            ++i;
        else
            while (i < s.size() && digit(s[i]))
                ++i;
        if (i < s.size() && s[i] == '.')
        {
            ++i;
            if (i >= s.size() || ! digit(s[i]))
                return false;
            while (i < s.size() && digit(s[i]))
                ++i;
        }
        if (i < s.size() && (s[i] == 'e' || s[i] == 'E'))
        {
            ++i;
            if (i < s.size() && (s[i] == '+' || s[i] == '-'))
                ++i;
            if (i >= s.size() || ! digit(s[i]))
                return false;
            while (i < s.size() && digit(s[i]))
                ++i;
        }
        const std::string token = s.substr(start, i - start);
        v = std::strtod(token.c_str(), nullptr);
        if (spelling)
            *spelling = std::string_view(s).substr(start, i - start);
        return true;
    }
};
} // namespace

bool readParamsV1(const std::string& text, std::vector<std::pair<clap_id, double>>& values, std::string& error)
{
    const CLocale c;
    values.clear();
    error.clear();
    std::vector<std::pair<clap_id, double>> parsed;
    static const char prefix[] = "params-v1:";
    if (text.compare(0, sizeof prefix - 1, prefix) != 0)
    {
        error = "does not start with params-v1:";
        return false;
    }
    Json j{text, sizeof prefix - 1};
    if (! j.eat('['))
    {
        error = "no [ after params-v1:";
        return false;
    }
    if (! j.eat(']'))
    {
        do
        {
            double id = 0, v = 0;
            std::string_view idSpelling;
            if (! j.eat('[') || ! j.number(id, &idSpelling) || ! j.eat(',') || ! j.number(v) || ! j.eat(']'))
            {
                error = "malformed [id, value] pair near byte " + std::to_string(j.i);
                return false;
            }
            if (id >= 0 && id < CLAP_INVALID_ID && isNonnegativeInteger(idSpelling))
                parsed.emplace_back(static_cast<clap_id>(id), v);
        } while (j.eat(','));
        if (! j.eat(']'))
        {
            error = "no closing ] near byte " + std::to_string(j.i);
            return false;
        }
    }
    j.ws();
    if (j.i != text.size())
    {
        error = "text after the array";
        return false;
    }
    values = std::move(parsed);
    return true;
}

} // namespace sp16plugins::kit
