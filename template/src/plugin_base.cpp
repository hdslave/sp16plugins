// SPDX-License-Identifier: MIT
#include "plugin_base.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace tpl
{

void installGlue(clap_plugin_t& p); // the CLAP entry points, at the end of this file

PluginBase::PluginBase(const clap_host_t* host, const PluginDef& def) : host_(host), def_(def)
{
    for (uint32_t i = 0; i < def_.paramCount; ++i)
    {
        values_[i].store(def_.params[i].def);
        applied_[i] = def_.params[i].def;
    }
    plugin_ = {};
    plugin_.desc = def_.descriptor;
    plugin_.plugin_data = this;
    installGlue(plugin_);
}

int PluginBase::indexOf(clap_id id) const
{
    for (uint32_t i = 0; i < def_.paramCount; ++i)
        if (def_.params[i].id == id)
            return static_cast<int>(i);
    return -1;
}

double PluginBase::clamp(uint32_t index, double v) const
{
    const ParamInfo& p = def_.params[index];
    if (! std::isfinite(v))
        return p.def;
    v = std::min(p.max, std::max(p.min, v));
    return (p.flags & CLAP_PARAM_IS_STEPPED) ? std::round(v) : v;
}

void PluginBase::setFromHost(uint32_t index, double v)
{
    v = clamp(index, v);
    hostRevision_[index].fetch_add(1, std::memory_order_relaxed);
    values_[index].store(v, std::memory_order_relaxed);
    if (applied_[index] != v)
    {
        applied_[index] = v;
        onParamChanged(index, v);
    }
}

void PluginBase::syncParams()
{
    for (uint32_t i = 0; i < def_.paramCount; ++i)
    {
        const double v = values_[i].load(std::memory_order_relaxed);
        if (v != applied_[i])
        {
            applied_[i] = v;
            onParamChanged(i, v);
        }
    }
}

bool PluginBase::paramEvent(const clap_event_header_t* e)
{
    if (e->space_id != CLAP_CORE_EVENT_SPACE_ID || e->type != CLAP_EVENT_PARAM_VALUE)
        return false;
    const auto* ev = reinterpret_cast<const clap_event_param_value_t*>(e);
    // A value with a note id, key or channel would be per-note automation; these parameters have none (no
    // CLAP_PARAM_IS_AUTOMATABLE_PER_* flag), so every value applies to the whole plug-in.
    const int i = indexOf(ev->param_id);
    if (i >= 0)
        setFromHost(static_cast<uint32_t>(i), ev->value);
    return true;
}

void PluginBase::setAllFromMain(const double* values)
{
    // A load supersedes queued values and ends any screen drags. Only gestures the host saw need an END.
    loadGeneration_.fetch_add(1, std::memory_order_release);
    for (uint32_t i = 0; i < def_.paramCount; ++i)
        values_[i].store(clamp(i, values[i]), std::memory_order_relaxed);
    screenEdited_ = false; // the load replaced what the drags changed
    for (uint32_t i = 0; i < def_.paramCount; ++i)
        endScreenGesture(i);
    screenChanged();
}

void PluginBase::requestScreenFlush()
{
    if (hostParams_ && hostParams_->request_flush)
        hostParams_->request_flush(host_);
    else if (active_ && host_->request_process)
        host_->request_process(host_);
}

void PluginBase::stateChanged()
{
    if (hostState_ && hostState_->mark_dirty)
        hostState_->mark_dirty(host_);
}

// One mark when the last open drag ends, not one for each value: a host may save soon after each mark.
void PluginBase::markScreenEdits()
{
    if (! screenEdited_ || reservedSlots_ != 0)
        return;
    screenEdited_ = false;
    stateChanged();
}

void PluginBase::editFromScreen(uint32_t index, double v, Gesture gesture)
{
    const bool open = screenGestureOpen_[index];
    const bool begins = gesture == Gesture::Begin || gesture == Gesture::Single;
    const bool ends = gesture == Gesture::End || gesture == Gesture::Single;
    if (begins == open)
        return; // a new gesture needs a closed parameter; an update or END needs an open one

    uint32_t w = queueWrite_.load(std::memory_order_relaxed);
    const uint32_t free = kQueueSize - (w - queueRead_.load(std::memory_order_acquire));
    const uint32_t needed = 1u + begins + ends;
    // Admit the whole edit or leave the current value in place. An admitted drag always has room to finish.
    const uint32_t reserved = reservedSlots_ + (gesture == Gesture::Begin ? 2u : 0u)
                                             - (gesture == Gesture::End ? 2u : 0u);
    if (free < needed + reserved)
        return;

    screenGestureOpen_[index] = ! ends;
    reservedSlots_ = reserved;

    v = clamp(index, v);
    const uint32_t generation = loadGeneration_.load(std::memory_order_relaxed);
    const uint32_t revision = hostRevision_[index].load(std::memory_order_relaxed);
    if (begins)
        queue_[w++ % kQueueSize] = {0.0, index, CLAP_EVENT_PARAM_GESTURE_BEGIN, generation, revision};
    queue_[w++ % kQueueSize] = {v, index, CLAP_EVENT_PARAM_VALUE, generation, revision};
    if (ends)
        queue_[w++ % kQueueSize] = {0.0, index, CLAP_EVENT_PARAM_GESTURE_END, generation, revision};
    if (values_[index].exchange(v, std::memory_order_relaxed) != v)
        screenEdited_ = true;
    queueWrite_.store(w, std::memory_order_release);

    // A flush alone does not wake a sleeping processor to apply this value to the sound (SPEC 11.6).
    if (hostParams_ && hostParams_->request_flush)
        hostParams_->request_flush(host_);
    if (active_ && host_->request_process)
        host_->request_process(host_);
    markScreenEdits();
}

void PluginBase::endScreenGesture(uint32_t index)
{
    if (! screenGestureOpen_[index])
        return;
    screenGestureOpen_[index] = false;
    reservedSlots_ -= 2;

    const uint32_t w = queueWrite_.load(std::memory_order_relaxed);
    const uint32_t generation = loadGeneration_.load(std::memory_order_relaxed);
    queue_[w % kQueueSize] = {0.0, index, CLAP_EVENT_PARAM_GESTURE_END, generation, 0};
    queueWrite_.store(w + 1, std::memory_order_release);
    requestScreenFlush();
    markScreenEdits();
}

bool PluginBase::sendScreenEdits(const clap_input_events_t* in, const clap_output_events_t* out)
{
    uint32_t r = queueRead_.load(std::memory_order_relaxed);
    const uint32_t w = queueWrite_.load(std::memory_order_acquire);
    if (r == w || ! out || ! out->try_push)
        return r == w;

    // The host may already have applied the values it sends us. Skip older reports for those parameters even if
    // the host's event occurs later in this block. DSP still applies the host event at its own frame.
    bool hostEdits[kMaxParams]{};
    const uint32_t count = in ? in->size(in) : 0;
    for (uint32_t i = 0; i < count; ++i)
    {
        const auto* e = in->get(in, i);
        if (e->space_id != CLAP_CORE_EVENT_SPACE_ID || e->type != CLAP_EVENT_PARAM_VALUE)
            continue;
        const int index = indexOf(reinterpret_cast<const clap_event_param_value_t*>(e)->param_id);
        if (index >= 0)
            hostEdits[index] = true;
    }

    while (r != w)
    {
        const ScreenEdit& edit = queue_[r % kQueueSize];
        const uint32_t index = edit.index;
        const bool fromOldLoad = edit.loadGeneration != loadGeneration_.load(std::memory_order_acquire);
        const clap_id id = def_.params[index].id;
        if (edit.type == CLAP_EVENT_PARAM_VALUE)
        {
            const bool superseded =
                hostEdits[index] || edit.hostRevision != hostRevision_[index].load(std::memory_order_relaxed);
            if (! fromOldLoad && ! superseded)
            {
                clap_event_param_value_t v{};
                v.header = {sizeof v, 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0};
                v.param_id = id;
                v.note_id = -1;
                v.port_index = -1;
                v.channel = -1;
                v.key = -1;
                v.value = edit.value;
                if (! out->try_push(out, &v.header))
                    break;
            }
        }
        else
        {
            const bool begin = edit.type == CLAP_EVENT_PARAM_GESTURE_BEGIN;
            if (begin ? ! fromOldLoad : sentBegin_[index])
            {
                clap_event_param_gesture_t g{};
                g.header = {sizeof g, 0, CLAP_CORE_EVENT_SPACE_ID, edit.type, 0};
                g.param_id = id;
                if (! out->try_push(out, &g.header))
                    break;
                sentBegin_[index] = begin;
            }
        }
        ++r;
    }
    queueRead_.store(r, std::memory_order_release);
    return r == w;
}

// The flag and the values it is about are different atomics. The two fences make sure that either render reads the
// new value, or the change finds the flag cleared and asks again; without them, an ARM processor may let both miss,
// and the page keeps showing the old value.
void PluginBase::screenChanged()
{
    std::atomic_thread_fence(std::memory_order_seq_cst);
    if (hostScreen_ && ! redrawAsked_.exchange(true, std::memory_order_relaxed))
        hostScreen_->request_redraw(host_);
}

void PluginBase::screenRendered()
{
    redrawAsked_.store(false, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_seq_cst);
}

// ---- The saved state (clap.state) ------------------------------------------------------------------------------
//
// [version: 1 byte] [count: 2 bytes] then count records of [parameter id: 4 bytes] [value: 8 bytes, IEEE double],
// little-endian. Each value is stored with its id, so a later version that adds parameters still reads old states:
// the new parameters keep their defaults and unknown ids are skipped.

namespace
{
void put(uint8_t*& p, uint64_t v, int bytes)
{
    for (int i = 0; i < bytes; ++i)
        *p++ = static_cast<uint8_t>(v >> (8 * i));
}
uint64_t get(const uint8_t*& p, int bytes)
{
    uint64_t v = 0;
    for (int i = 0; i < bytes; ++i)
        v |= static_cast<uint64_t>(*p++) << (8 * i);
    return v;
}
constexpr uint32_t kMaxRecords = 256;
} // namespace

bool PluginBase::saveState(const clap_ostream_t* stream) const
{
    uint8_t bytes[3 + kMaxParams * 12];
    uint8_t* p = bytes;
    put(p, def_.stateVersion, 1);
    put(p, def_.paramCount, 2);
    for (uint32_t i = 0; i < def_.paramCount; ++i)
    {
        const double v = value(i);
        uint64_t bits;
        std::memcpy(&bits, &v, sizeof bits);
        put(p, def_.params[i].id, 4);
        put(p, bits, 8);
    }
    // A stream may take fewer bytes than offered (CLAP stream.h): write until everything is taken.
    const uint8_t* at = bytes;
    while (at < p)
    {
        const int64_t n = stream->write(stream, at, static_cast<uint64_t>(p - at));
        if (n <= 0)
            return false;
        at += n;
    }
    return true;
}

bool PluginBase::loadState(const clap_istream_t* stream)
{
    uint8_t bytes[3 + kMaxRecords * 12];
    uint64_t size = 0;
    for (;;) // a stream may also return fewer bytes than asked: read until it reports the end (0)
    {
        if (size == sizeof bytes)
            return false; // larger than any state this plug-in writes
        const int64_t n = stream->read(stream, bytes + size, sizeof bytes - size);
        if (n < 0)
            return false;
        if (n == 0)
            break;
        size += static_cast<uint64_t>(n);
    }
    const uint8_t* p = bytes;
    if (size < 3)
        return false;
    const auto version = static_cast<uint8_t>(get(p, 1));
    const auto count = static_cast<uint32_t>(get(p, 2));
    if (version == 0 || version > def_.stateVersion || size != 3 + count * 12ull)
        return false; // written by a newer version of the plug-in, or damaged: refuse it rather than guess
    double values[kMaxParams];
    for (uint32_t i = 0; i < def_.paramCount; ++i)
        values[i] = def_.params[i].def;
    for (uint32_t r = 0; r < count; ++r)
    {
        const auto id = static_cast<clap_id>(get(p, 4));
        const uint64_t bits = get(p, 8);
        double v;
        std::memcpy(&v, &bits, sizeof v);
        const int i = indexOf(id);
        if (i >= 0 && std::isfinite(v))
            values[i] = v;
    }
    if (version < def_.stateVersion)
        upgradeState(version, values);
    setAllFromMain(values); // all or nothing: nothing was applied before this point
    return true;
}

// ---- The CLAP entry points: static functions that forward to the object ----------------------------------------

struct Glue
{
    static PluginBase& self(const clap_plugin_t* p) { return *PluginBase::from(p); }

    // clap_plugin_t
    static bool init(const clap_plugin_t* p)
    {
        auto& s = self(p);
        // Host extensions are asked for here, on the main thread. A plug-in may rely on clap.log and clap.params at
        // most; this one also works when any of these is missing (SPEC 14.2).
        const clap_host_t* h = s.host_;
        s.hostParams_ = static_cast<const clap_host_params_t*>(h->get_extension(h, CLAP_EXT_PARAMS));
        s.hostState_ = static_cast<const clap_host_state_t*>(h->get_extension(h, CLAP_EXT_STATE));
        s.hostPresetLoad_ = static_cast<const clap_host_preset_load_t*>(h->get_extension(h, CLAP_EXT_PRESET_LOAD));
        if (! s.hostPresetLoad_)
            s.hostPresetLoad_ =
                static_cast<const clap_host_preset_load_t*>(h->get_extension(h, CLAP_EXT_PRESET_LOAD_COMPAT));
        const auto* screen = static_cast<const sixteen_host_screen_t*>(h->get_extension(h, SIXTEEN_EXT_SCREEN_HOST));
        if (screen && screen->struct_size >= sizeof(sixteen_host_screen_t) && screen->request_redraw)
            s.hostScreen_ = screen;
        return true;
    }
    static void destroy(const clap_plugin_t* p) { delete &self(p); }
    static bool activate(const clap_plugin_t* p, double rate, uint32_t minFrames, uint32_t maxFrames)
    {
        auto& s = self(p);
        s.sampleRate_ = rate;
        for (uint32_t i = 0; i < s.def_.paramCount; ++i)
            s.applied_[i] = s.value(i);
        s.active_ = s.onActivate(rate);
        return s.active_;
    }
    static void deactivate(const clap_plugin_t* p) { self(p).active_ = false; }
    static bool startProcessing(const clap_plugin_t*) { return true; }
    static void stopProcessing(const clap_plugin_t*) {}
    static void reset(const clap_plugin_t* p) { self(p).onReset(); }
    static clap_process_status process(const clap_plugin_t* p, const clap_process_t* pr)
    {
        auto& s = self(p);
        if (! pr)
            return CLAP_PROCESS_ERROR;
        const bool sent = s.sendScreenEdits(pr->in_events, pr->out_events);
        s.syncParams();
        const clap_process_status status = s.onProcess(pr);
        // Keep processing until the plug-in delivers its pending reports.
        return ! sent && status == CLAP_PROCESS_SLEEP ? CLAP_PROCESS_CONTINUE : status;
    }
    static const void* getExtension(const clap_plugin_t* p, const char* id);
    static void onMainThread(const clap_plugin_t* p)
    {
        auto& s = self(p);
        if (s.queueRead_.load(std::memory_order_acquire) != s.queueWrite_.load(std::memory_order_acquire))
            s.requestScreenFlush();
    }

    // clap.params
    static uint32_t paramCount(const clap_plugin_t* p) { return self(p).def_.paramCount; }
    static bool paramInfo(const clap_plugin_t* p, uint32_t index, clap_param_info_t* info)
    {
        const auto& s = self(p);
        if (index >= s.def_.paramCount || ! info)
            return false;
        const ParamInfo& d = s.def_.params[index];
        *info = {};
        info->id = d.id;
        info->flags = d.flags;
        std::snprintf(info->name, sizeof info->name, "%s", d.name);
        info->min_value = d.min;
        info->max_value = d.max;
        info->default_value = d.def;
        return true;
    }
    static bool paramValue(const clap_plugin_t* p, clap_id id, double* out)
    {
        const int i = self(p).indexOf(id);
        if (i < 0 || ! out)
            return false;
        *out = self(p).value(static_cast<uint32_t>(i));
        return true;
    }
    static bool valueToText(const clap_plugin_t* p, clap_id id, double v, char* out, uint32_t size)
    {
        const int i = self(p).indexOf(id);
        if (i < 0 || size == 0 || ! out)
            return false;
        const ParamInfo& d = self(p).def_.params[i];
        if (d.toText)
            d.toText(v, out, size);
        else
            std::snprintf(out, size, "%g", v);
        return true;
    }
    static bool textToValue(const clap_plugin_t* p, clap_id id, const char* text, double* out)
    {
        const int i = self(p).indexOf(id);
        if (i < 0 || ! text || ! out)
            return false;
        const ParamInfo& d = self(p).def_.params[i];
        double v = 0;
        if (d.fromText)
        {
            if (! d.fromText(text, &v))
                return false;
        }
        else
        {
            char* end = nullptr;
            v = std::strtod(text, &end);
            if (end == text)
                return false;
        }
        *out = self(p).clamp(static_cast<uint32_t>(i), v);
        return true;
    }
    // [audio] while active, [main] while not (SPEC 10, Threads and lifecycle): parameter edits outside process.
    static void flush(const clap_plugin_t* p, const clap_input_events_t* in, const clap_output_events_t* out)
    {
        auto& s = self(p);
        const bool sent = s.sendScreenEdits(in, out);
        const uint32_t n = in ? in->size(in) : 0;
        for (uint32_t i = 0; i < n; ++i)
            s.paramEvent(in->get(in, i));
        if (! sent && s.host_->request_callback)
            s.host_->request_callback(s.host_); // request_flush must run outside the audio thread
    }

    // clap.state
    static bool stateSave(const clap_plugin_t* p, const clap_ostream_t* st) { return self(p).saveState(st); }
    static bool stateLoad(const clap_plugin_t* p, const clap_istream_t* st) { return self(p).loadState(st); }

    // clap.remote-controls
    static uint32_t pageCount(const clap_plugin_t* p) { return self(p).def_.pageCount; }
    static bool page(const clap_plugin_t* p, uint32_t index, clap_remote_controls_page_t* out)
    {
        const auto& s = self(p);
        if (index >= s.def_.pageCount || ! out)
            return false;
        const RemotePage& page = s.def_.pages[index];
        *out = {};
        out->page_id = index;
        std::snprintf(out->page_name, sizeof out->page_name, "%s", page.name);
        for (uint32_t k = 0; k < CLAP_REMOTE_CONTROLS_COUNT; ++k)
            out->param_ids[k] = page.params[k];
        return true;
    }

    // clap.audio-ports: an instrument has one main stereo output; an effect also one main stereo input, which the
    // host may give as the same buffer as the output ("in place").
    static uint32_t portCount(const clap_plugin_t* p, bool input) { return input ? (self(p).def_.effect ? 1 : 0) : 1; }
    static bool port(const clap_plugin_t* p, uint32_t index, bool input, clap_audio_port_info_t* info)
    {
        if (index != 0 || (input && ! self(p).def_.effect) || ! info)
            return false;
        *info = {};
        info->id = 0;
        std::snprintf(info->name, sizeof info->name, "%s", input ? "Input" : "Output");
        info->flags = CLAP_AUDIO_PORT_IS_MAIN;
        info->channel_count = 2;
        info->port_type = CLAP_PORT_STEREO;
        info->in_place_pair = self(p).def_.effect ? 0 : CLAP_INVALID_ID;
        return true;
    }
};

namespace
{
const clap_plugin_params_t kParams = {Glue::paramCount, Glue::paramInfo, Glue::paramValue,
                                      Glue::valueToText, Glue::textToValue, Glue::flush};
const clap_plugin_state_t kState = {Glue::stateSave, Glue::stateLoad};
const clap_plugin_remote_controls_t kRemoteControls = {Glue::pageCount, Glue::page};
const clap_plugin_audio_ports_t kAudioPorts = {Glue::portCount, Glue::port};
} // namespace

const void* Glue::getExtension(const clap_plugin_t* p, const char* id)
{
    if (! std::strcmp(id, CLAP_EXT_PARAMS))
        return &kParams;
    if (! std::strcmp(id, CLAP_EXT_STATE))
        return &kState;
    if (! std::strcmp(id, CLAP_EXT_REMOTE_CONTROLS) || ! std::strcmp(id, CLAP_EXT_REMOTE_CONTROLS_COMPAT))
        return &kRemoteControls;
    if (! std::strcmp(id, CLAP_EXT_AUDIO_PORTS))
        return &kAudioPorts;
    return self(p).onExtension(id);
}

void installGlue(clap_plugin_t& p)
{
    p.init = Glue::init;
    p.destroy = Glue::destroy;
    p.activate = Glue::activate;
    p.deactivate = Glue::deactivate;
    p.start_processing = Glue::startProcessing;
    p.stop_processing = Glue::stopProcessing;
    p.reset = Glue::reset;
    p.process = Glue::process;
    p.get_extension = Glue::getExtension;
    p.on_main_thread = Glue::onMainThread;
}

} // namespace tpl
