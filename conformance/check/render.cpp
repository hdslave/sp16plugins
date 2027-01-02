// SPDX-License-Identifier: MIT
//
// The checker's host: sessions, instances and the block loop that renders a scenario.
#include "check.h"
#include <sixteen/audio-input.h>
#include <sixteen/sample-menu.h>
#include <sixteen/steps.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <set>
#include <unordered_map>
#include <unistd.h>

namespace sp16plugins::check
{

const char* statusName(Status s)
{
    switch (s)
    {
    case Status::Pass:
        return "PASS";
    case Status::Fail:
        return "FAIL";
    case Status::Warn:
        return "WARN";
    case Status::Skip:
        return "SKIP";
    case Status::Info:
        return "INFO";
    }
    return "?";
}

std::string fmt(const char* f, ...)
{
    char text[1024];
    va_list args;
    va_start(args, f);
    std::vsnprintf(text, sizeof text, f, args);
    va_end(args);
    return text;
}

std::string seconds(uint64_t frame)
{
    return fmt("%.3f s", static_cast<double>(frame) / kRate);
}

uint64_t frames(double s)
{
    return static_cast<uint64_t>(std::llround(s * kRate));
}

// ---- Reporter -----------------------------------------------------------------------------------------------------

namespace
{
std::string clean(std::string s)
{
    for (auto& c : s)
        if (c == '\t' || c == '\n' || c == '\r')
            c = ' ';
    return s;
}
} // namespace

void Reporter::write(const std::string& line)
{
    if (fd_ < 0)
    {
        lines.push_back(line);
        return;
    }
    const std::string text = line + "\n";
    std::size_t done = 0;
    while (done < text.size())
    {
        const ssize_t n = ::write(fd_, text.data() + done, text.size() - done);
        if (n <= 0)
            return;
        done += static_cast<std::size_t>(n);
    }
}

void Reporter::result(Status status, const std::string& section, const std::string& plugin, const std::string& message)
{
    write("R\t" + std::string(statusName(status)) + "\t" + clean(section) + "\t" + clean(plugin) + "\t" + clean(message));
}

void Reporter::plugin(const std::string& id, const std::string& name, const std::string& kind)
{
    write("P\t" + clean(id) + "\t" + clean(name) + "\t" + clean(kind));
}

void Reporter::hostViolation(const sp16plugins_conformance_violation_t& v)
{
    write("H\t" + clean(v.section) + "\t" + clean(v.code) + "\t" + clean(v.plugin_id) + "\t" + std::to_string(v.count) +
          "\t" + clean(v.message));
}

void Reporter::stage(const std::string& section)
{
    write("S\t" + clean(section));
}

void Reporter::marker(char m)
{
    write(std::string("M\t") + m);
}

// ---- Session ------------------------------------------------------------------------------------------------------

Session::Session(std::string p, Reporter& r, bool v) : main(std::this_thread::get_id()), out(r), path(std::move(p)), verbose(v)
{
}

Session::~Session()
{
    audio.stop(); // before dlclose: thread_local destructors in the library run at the thread's exit
    lib.close();
}

bool Session::open()
{
    std::string error;
    if (! lib.open(path, error))
    {
        out.result(Status::Fail, "1.1", "", "cannot load the file: " + error);
        return false;
    }
    if (! lib.init())
    {
        out.result(Status::Fail, "1.1", "", "clap_entry.init returned false");
        return false;
    }
    return true;
}

void Session::finish()
{
    audio.stop();
    lib.deinit();
    if (const auto fn = lib.reportFn())
    {
        const auto* r = fn(SP16PLUGINS_CONFORMANCE_FINAL);
        // The report's own size must cover the violations it lists.
        if (r && r->violation_count <= SP16PLUGINS_CONFORMANCE_MAX_VIOLATIONS &&
            r->struct_size >= offsetof(sp16plugins_conformance_report_t, violations) +
                                  r->violation_count * sizeof(sp16plugins_conformance_violation_t))
        {
            for (uint32_t i = 0; i < r->violation_count; ++i)
                out.hostViolation(r->violations[i]);
            if (r->violations_lost)
            {
                sp16plugins_conformance_violation_t lost{};
                std::snprintf(lost.section, sizeof lost.section, "-");
                std::snprintf(lost.code, sizeof lost.code, "lost");
                std::snprintf(lost.message, sizeof lost.message, "%u violation(s) not listed",
                              static_cast<unsigned>(r->violations_lost));
                lost.count = r->violations_lost;
                out.hostViolation(lost);
            }
        }
    }
    lib.close();
}

// ---- Instance -----------------------------------------------------------------------------------------------------

namespace
{
bool hasFeature(const clap_plugin_descriptor_t* d, const char* feature)
{
    for (auto f = d && d->features ? d->features : nullptr; f && *f; ++f)
        if (std::strcmp(*f, feature) == 0)
            return true;
    return false;
}
} // namespace

std::unique_ptr<Instance> Instance::create(Session& s, const std::string& id, kit::Host::Offer offer)
{
    // A plug-in that cannot start with the minimal host or other host strings breaks 14.2 or 14.3, not 1.1.
    const char* section = offer == kit::Host::Offer::LogAndParams   ? "14.2"
                          : offer == kit::Host::Offer::OtherStrings ? "14.3"
                                                                    : "1.1";
    std::unique_ptr<Instance> in(new Instance(s));
    in->id = id;
    in->host_ = std::make_unique<kit::Host>(offer, s.main, s.audio.id());
    in->host_->printLog = s.verbose;
    const auto* factory = s.lib.pluginFactory();
    if (! factory || ! factory->create_plugin)
    {
        s.out.result(Status::Fail, "1.1", id, "no plug-in factory");
        return nullptr;
    }
    in->p_ = factory->create_plugin(factory, in->host_->clap(), id.c_str());
    if (! in->p_)
    {
        s.out.result(Status::Fail, section, id, "create_plugin returned null");
        return nullptr;
    }
    if (! in->p_->init(in->p_))
    {
        s.out.result(Status::Fail, section, id, "plugin->init returned false");
        in->p_->destroy(in->p_);
        in->p_ = nullptr;
        return nullptr;
    }
    const auto* d = in->p_->desc;
    const bool instrumentFeature = hasFeature(d, CLAP_PLUGIN_FEATURE_INSTRUMENT);
    const bool effectFeature = hasFeature(d, CLAP_PLUGIN_FEATURE_AUDIO_EFFECT);
    in->readNotePorts();
    in->readPorts();
    in->readInfos();
    if (instrumentFeature)
        in->role = Role::Instrument;
    else if (effectFeature)
        in->role = Role::Effect;
    else if (in->dialect)
        in->role = Role::Instrument;
    else if (in->mainIn >= 0)
        in->role = Role::Effect;
    in->configureInput();
    in->configureTranspose();
    in->configureTracks();
    in->checkSampleMenu();
    in->checkSteps();
    return in;
}

void Instance::configureInput()
{
    liveInput = false;
    const auto* extIn = ext<sixteen_plugin_audio_input_t>(SIXTEEN_EXT_AUDIO_INPUT);
    if (!extIn)
        return;
    if (extIn->struct_size < sizeof(*extIn) || extIn->version != SIXTEEN_AUDIO_INPUT_VERSION || !extIn->set_source)
    {
        s_.out.result(Status::Fail, "3.9", id, "invalid audio-input extension size, version or callback");
        return;
    }
    const auto channels = mainIn < 0 ? 0u : ports.in[static_cast<std::size_t>(mainIn)].channels;
    const bool canConnect = hasPorts && (channels == 1 || channels == 2);
    liveInput = role == Role::Instrument && canConnect && dialect && ! legacyNotes;
    if (role == Role::Instrument && ! liveInput)
        s_.out.result(Status::Fail, "3.9", id, "live input needs a main mono/stereo input and an explicit note port");
    const auto route = liveInput ? SIXTEEN_INPUT_EXTERNAL
                               : role == Role::Effect && canConnect ? SIXTEEN_INPUT_TRACK : SIXTEEN_INPUT_NONE;
    extIn->set_source(p_, route);
}

void Instance::configureTranspose()
{
    transpose = nullptr;
    const auto* t = ext<sixteen_plugin_transpose_t>(SIXTEEN_EXT_TRANSPOSE);
    if (! t)
        return;
    if (t->struct_size < sizeof(*t) || t->version != SIXTEEN_TRANSPOSE_VERSION || ! t->set_transpose)
        s_.out.result(Status::Fail, "4.10", id, "invalid transpose extension size, version or callback");
    else if (role == Role::Instrument)
        transpose = t;
}

void Instance::configureTracks()
{
    tracks_ = nullptr;
    const auto* t = ext<sixteen_plugin_track_input_t>(SIXTEEN_EXT_TRACK_INPUT);
    if (! t)
        return;
    if (t->struct_size < sizeof(*t) || t->version != SIXTEEN_TRACK_INPUT_VERSION || ! t->set_tracks || ! t->wanted)
        s_.out.result(Status::Fail, "3.10", id, "invalid track-input extension size, version or callback");
    else
        tracks_ = t;
}

uint32_t Instance::wantedTrack(std::size_t port)
{
    if (! tracks_ || static_cast<int>(port) == mainIn || ports.in[port].channels < 1 || ports.in[port].channels > 2)
        return 0;
    const auto track = tracks_->wanted(p_, static_cast<uint32_t>(port));
    if (track <= kTracks)
        return track;
    if (! badTrack_)
    {
        badTrack_ = track;
        badTrackPort_ = static_cast<uint32_t>(port);
    }
    return 0;
}

// SPEC 9.10. The checker's host has no sample menu, so load() is never called.
void Instance::checkSampleMenu()
{
    const auto* m = ext<sixteen_plugin_sample_menu_t>(SIXTEEN_EXT_SAMPLE_MENU);
    if (m && (m->struct_size < sizeof(*m) || m->version != SIXTEEN_SAMPLE_MENU_VERSION || ! m->load))
        s_.out.result(Status::Fail, "9.10", id, "invalid sample-menu extension size, version or load callback");
}

// SPEC 9.11. The checker's host has no steps, so changed() is never called.
void Instance::checkSteps()
{
    const auto* m = ext<sixteen_plugin_steps_t>(SIXTEEN_EXT_STEPS);
    if (! m || ! s_.stepsChecked.insert(id).second)
        return;
    if (m->struct_size < sizeof(*m) || m->version != SIXTEEN_STEPS_VERSION || ! m->changed)
    {
        s_.out.result(Status::Fail, "9.11", id, "invalid steps extension size, version or changed callback");
        return;
    }
    if (! m->keeps)
        return;
    // Any two keys can meet on a step. The keys and the parameters decide, so asking again gives the same answer.
    bool first[128][128];
    for (const bool again : {false, true})
        for (int32_t played = 0; played < 128; ++played)
            for (int32_t held = 0; held < 128; ++held)
            {
                bool& answer = first[played][held];
                const bool now = m->keeps(p_, played, held);
                if (! again)
                    answer = now;
                else if (now != answer)
                {
                    s_.out.result(Status::Fail, "9.11", id,
                                  "keeps() changes its answer for key " + std::to_string(held) + " under key " +
                                      std::to_string(played));
                    return;
                }
            }
}

// SPEC 4.1: the first input note port with the CLAP dialect gets CLAP events, whatever it prefers; else the first port
// with MIDI gets MIDI 1.0; an instrument without clap.note-ports gets CLAP events on port 0.
void Instance::readNotePorts()
{
    dialect = 0;
    notePort = 0;
    legacyNotes = false;
    if (const auto* np = ext<clap_plugin_note_ports_t>(CLAP_EXT_NOTE_PORTS))
    {
        const uint32_t n = np->count && np->get ? std::min<uint32_t>(np->count(p_, true), 32) : 0;
        int midiPort = -1;
        for (uint32_t i = 0; i < n && ! dialect; ++i)
        {
            clap_note_port_info_t info{};
            if (! np->get(p_, i, true, &info))
                continue;
            if (info.supported_dialects & CLAP_NOTE_DIALECT_CLAP)
            {
                dialect = CLAP_NOTE_DIALECT_CLAP;
                notePort = static_cast<int16_t>(i);
            }
            else if (midiPort < 0 && (info.supported_dialects & CLAP_NOTE_DIALECT_MIDI))
                midiPort = static_cast<int>(i);
        }
        if (! dialect && midiPort >= 0)
        {
            dialect = CLAP_NOTE_DIALECT_MIDI;
            notePort = static_cast<int16_t>(midiPort);
        }
    }
    else if (hasFeature(p_->desc, CLAP_PLUGIN_FEATURE_INSTRUMENT))
    {
        dialect = CLAP_NOTE_DIALECT_CLAP;
        legacyNotes = true;
    }
}

void Instance::readPorts()
{
    hasPorts = kit::readPorts(p_, ports);
    if (! hasPorts) // SPEC 3.3: a plug-in MUST have clap.audio-ports; a host may keep a legacy stereo fallback
    {
        ports = {};
        ports.out.push_back({0, 2, CLAP_AUDIO_PORT_IS_MAIN, "legacy out"});
        if (hasFeature(p_->desc, CLAP_PLUGIN_FEATURE_AUDIO_EFFECT))
            ports.in.push_back({0, 2, CLAP_AUDIO_PORT_IS_MAIN, "legacy in"});
    }
    mainIn = mainOut = -1;
    for (std::size_t i = 0; i < ports.in.size(); ++i)
        if (mainIn < 0 && (ports.in[i].flags & CLAP_AUDIO_PORT_IS_MAIN))
            mainIn = static_cast<int>(i);
    for (std::size_t i = 0; i < ports.out.size(); ++i)
        if (mainOut < 0 && (ports.out[i].flags & CLAP_AUDIO_PORT_IS_MAIN))
            mainOut = static_cast<int>(i);
    if (mainIn < 0 && ! ports.in.empty())
        mainIn = 0;
    if (mainOut < 0 && ! ports.out.empty())
        mainOut = 0;
}

void Instance::readInfos()
{
    infos_.clear();
    for (const auto& p : params())
        infos_[p.info.id] = p.info;
}

void Instance::pump()
{
    host_->pump(p_);
    if (host_->paramRescans.load() != paramRescansSeen_)
    {
        paramRescansSeen_ = host_->paramRescans.load();
        readInfos();
    }
    if (! active_ && host_->noteRescans.load() != noteRescansSeen_) // CLAP: a full note-ports rescan comes inactive
    {
        noteRescansSeen_ = host_->noteRescans.load();
        readNotePorts();
    }
    // SPEC 6.7: after request_flush the host calls flush or process soon after; while it processes, process does it.
    if (! processing && host_->flushPending.exchange(false))
        if (const auto* pe = ext<clap_plugin_params_t>(CLAP_EXT_PARAMS); pe && pe->flush)
        {
            const kit::EventList none;
            if (active_) // SPEC 10.3: on the audio thread while active
                s_.audio.run([&] { pe->flush(p_, none.clap(), flushOut_.clap()); });
            else
                pe->flush(p_, none.clap(), flushOut_.clap());
            checkOutput(flushOut_);
        }
    if (restartPending() && ! processing)
    {
        restartsHonoured = host_->restartRequests.load();
        const bool was = active_;
        if (was)
            deactivate();
        readPorts();
        readNotePorts();
        configureInput();
        configureTranspose();
        configureTracks();
        readInfos();
        if (was)
            activate();
    }
}

void Instance::settle()
{
    using namespace std::chrono_literals;
    for (int i = 0; i < 20 && host_->callbackPending.load(); ++i)
        pump();
    std::this_thread::sleep_for(100ms);
    for (int i = 0; i < 20 && host_->callbackPending.load(); ++i)
        pump();
    pump();
}

void Instance::checkOutput(kit::OutEvents& events)
{
    const auto note = [](std::vector<std::string>& list, const std::string& text) {
        if (list.size() < 4 && std::find(list.begin(), list.end(), text) == list.end())
            list.push_back(text);
    };
    for (const auto& e : events.items)
    {
        const auto it = infos_.find(e.param);
        const char* kind = e.type == CLAP_EVENT_PARAM_VALUE           ? "PARAM_VALUE"
                           : e.type == CLAP_EVENT_PARAM_GESTURE_BEGIN ? "PARAM_GESTURE_BEGIN"
                                                                      : "PARAM_GESTURE_END";
        if (it == infos_.end())
        {
            note(outFails_, fmt("an output %s for parameter id %u, which the plug-in does not have", kind, e.param));
            continue;
        }
        const auto& info = it->second;
        if (e.type == CLAP_EVENT_PARAM_VALUE)
        {
            ++valuesReported;
            if (! std::isfinite(e.value) || e.value < info.min_value || e.value > info.max_value)
                note(outFails_, fmt("an output PARAM_VALUE %g for parameter %u (%s) outside its range %g..%g", e.value,
                                    e.param, info.name, info.min_value, info.max_value));
        }
        else if (e.type == CLAP_EVENT_PARAM_GESTURE_BEGIN)
        {
            if (! openGestures_.insert(e.param).second)
                note(outWarns_, fmt("an output GESTURE_BEGIN for parameter %u while its gesture is open", e.param));
        }
        else if (! openGestures_.erase(e.param))
            note(outWarns_, fmt("an output GESTURE_END for parameter %u without a GESTURE_BEGIN", e.param));
    }
    events.items.clear();
}

Instance::~Instance()
{
    if (! p_)
        return;
    if (active_)
        deactivate();
    p_->destroy(p_);
    std::set<std::string> seen;
    for (const auto& e : host_->takeThreadErrors())
        if (seen.insert(e).second)
            s_.out.result(Status::Fail, "10", id, "the plug-in broke a host thread rule: " + e);
    // SPEC 6.7: edits from the plug-in name its parameters, in range; CLAP pairs the gestures around them.
    if (badTrack_)
        s_.out.result(Status::Fail, "3.10", id,
                      fmt("wanted returned track %u for input port %u; this host has %u tracks", badTrack_, badTrackPort_,
                          kTracks));
    for (const auto& e : outFails_)
        s_.out.result(Status::Fail, "6.7", id, e);
    for (const auto& e : outWarns_)
        s_.out.result(Status::Warn, "6.7", id, e + " (CLAP pairs gestures)");
    for (const auto g : openGestures_)
        s_.out.result(Status::Warn, "6.7", id, fmt("an output GESTURE_BEGIN for parameter %u that never ended", g));
}

bool Instance::activate()
{
    if (active_)
        return true;
    if (tracks_) // SPEC 3.10: before every activation
        tracks_->set_tracks(p_, kTracks, kOwnTrack);
    if (! p_->activate(p_, kRate, 1, kMaxBlock))
    {
        s_.out.result(Status::Fail, "3.2", id, "activate(44100, 1, 64) returned false");
        return false;
    }
    active_ = true;
    // SPEC 3.6: the latency reported after each activation; SPEC 11.3: the tail.
    const auto* lat = ext<clap_plugin_latency_t>(CLAP_EXT_LATENCY);
    latency = lat && lat->get ? lat->get(p_) : 0;
    const auto* t = ext<clap_plugin_tail_t>(CLAP_EXT_TAIL);
    tail = t && t->get ? t->get(p_) : 0;
    return true;
}

void Instance::deactivate()
{
    if (active_)
        p_->deactivate(p_);
    active_ = false;
    processing = false;
    host_->pump(p_);
}

std::vector<Instance::Param> Instance::params() const
{
    std::vector<Param> out;
    const auto* ext = this->ext<clap_plugin_params_t>(CLAP_EXT_PARAMS);
    if (! ext || ! ext->count || ! ext->get_info)
        return out;
    const uint32_t n = ext->count(p_);
    for (uint32_t i = 0; i < n && i < 100000; ++i)
    {
        Param p{};
        if (! ext->get_info(p_, i, &p.info))
            continue;
        p.info.name[sizeof p.info.name - 1] = '\0';
        p.value = p.info.default_value;
        if (ext->get_value)
            ext->get_value(p_, p.info.id, &p.value);
        out.push_back(p);
    }
    return out;
}

double Instance::value(clap_id id) const
{
    const auto* ext = this->ext<clap_plugin_params_t>(CLAP_EXT_PARAMS);
    double v = std::nan("");
    if (ext && ext->get_value && ! ext->get_value(p_, id, &v))
        v = std::nan("");
    return v;
}

std::vector<int> Instance::namedKeys() const
{
    std::vector<int> keys;
    const auto* ext = this->ext<clap_plugin_note_name_t>(CLAP_EXT_NOTE_NAME);
    const uint32_t n = ext && ext->count && ext->get ? std::min(ext->count(p_), 1024u) : 0;
    for (uint32_t i = 0; i < n; ++i)
    {
        clap_note_name_t name{};
        if (ext->get(p_, i, &name) && name.key >= 0 && name.key <= 127) // key -1 names no pad
            keys.push_back(name.key);
    }
    return keys;
}

bool Instance::flushParams(const std::vector<std::pair<clap_id, double>>& values)
{
    const auto* ext = this->ext<clap_plugin_params_t>(CLAP_EXT_PARAMS);
    if (! ext || ! ext->flush)
        return false;
    kit::EventList events;
    const auto cached = params();
    for (const auto& [id, v] : values)
    {
        void* cookie = nullptr;
        for (const auto& p : cached)
            if (p.info.id == id)
            {
                cookie = p.info.cookie;
                break;
            }
        events.param(0, id, v, cookie);
    }
    if (active_) // SPEC 10.3: on the audio thread while active
        s_.audio.run([&] { ext->flush(p_, events.clap(), flushOut_.clap()); });
    else
        ext->flush(p_, events.clap(), flushOut_.clap());
    checkOutput(flushOut_);
    return true;
}

// ---- Scenario -----------------------------------------------------------------------------------------------------

Scenario& Scenario::on(double t, int key, int32_t id, double velocity)
{
    events.push_back({frames(t), Ev::NoteOn, key, id, velocity});
    return *this;
}
Scenario& Scenario::off(double t, int key, int32_t id)
{
    events.push_back({frames(t), Ev::NoteOff, key, id});
    return *this;
}
Scenario& Scenario::choke(double t, int key, int32_t id)
{
    events.push_back({frames(t), Ev::Choke, key, id});
    return *this;
}
Scenario& Scenario::param(double t, clap_id id, double v)
{
    events.push_back({frames(t), Ev::Param, -1, -1, v, id});
    return *this;
}
Scenario& Scenario::play(double t, bool p)
{
    events.push_back({frames(t), p ? Ev::Play : Ev::Stop});
    return *this;
}
Scenario& Scenario::transpose(double t, int semitones)
{
    events.push_back({frames(t), Ev::Transpose, -1, -1, static_cast<double>(semitones)});
    return *this;
}
Scenario& Scenario::split(double t)
{
    events.push_back({frames(t), Ev::Split});
    return *this;
}
Scenario& Scenario::signal(double from, double to)
{
    input.emplace_back(frames(from), frames(to));
    return *this;
}

std::string Blocks::name() const
{
    switch (kind)
    {
    case Fixed:
        return fmt("%u-frame", size);
    case Ones:
        return "1-frame";
    case Random:
        return fmt("random 1..64-frame (seed %u)", seed);
    case Cycle:
        return "1, 2, ... 64-frame";
    }
    return "?";
}

namespace
{
// The main thread looks at the plug-in's requests every 4096 frames (93 ms; SPEC 3.6: a restart within about a
// second). Blocks never cross these chunk boundaries, so what a host does there happens at the same frame whatever
// the block sizes.
constexpr uint64_t kChunk = 4096;

// The effect test signal: two tones and a little noise, the same at a given frame however the blocks fall.
float testSignal(uint64_t f, uint32_t channel)
{
    uint64_t x = f * 0x9E3779B97F4A7C15ull + channel * 0xBF58476D1CE4E5B9ull;
    x ^= x >> 31;
    x *= 0x94D049BB133111EBull;
    x ^= x >> 29;
    const double noise = static_cast<double>(x >> 11) / 9007199254740992.0 * 2 - 1;
    const double t = static_cast<double>(f) / kRate;
    return static_cast<float>(0.25 * std::sin(6.283185307179586 * 220.5 * t + channel * 0.7) +
                              0.15 * std::sin(6.283185307179586 * 1375.0 * t) + 0.08 * noise);
}

bool inSpan(const std::vector<std::pair<uint64_t, uint64_t>>& spans, uint64_t f)
{
    for (const auto& [a, b] : spans)
        if (f >= a && f < b)
            return true;
    return false;
}

struct BlockSizes
{
    Blocks b;
    uint32_t state, cycle = 0;
    explicit BlockSizes(Blocks blocks) : b(blocks), state(blocks.seed * 2654435761u + 1u) {}
    uint32_t next()
    {
        switch (b.kind)
        {
        case Blocks::Fixed:
            return std::max<uint32_t>(1, std::min(b.size, kMaxBlock));
        case Blocks::Ones:
            return 1;
        case Blocks::Random:
            state = state * 1664525u + 1013904223u;
            return 1 + (state >> 8) % kMaxBlock;
        case Blocks::Cycle:
            return 1 + (cycle++ % kMaxBlock);
        }
        return kMaxBlock;
    }
};

struct Held
{
    int key;
    int32_t id;
};

void release(std::vector<Held>& held, int key, int32_t id)
{
    held.erase(std::remove_if(held.begin(), held.end(),
                              [&](const Held& h) { return id >= 0 ? h.id == id : (key < 0 || h.key == key); }),
               held.end());
}

// One instance's render of a scenario: blocks on the audio thread, the host's main-thread work between chunks.
class Renderer
{
  public:
    Renderer(Instance& in, const Scenario& sc, const RenderOptions& opt) : in_(in), sc_(sc), opt_(opt), sizes_(opt.blocks)
    {
        a.l.assign(sc.length, 0.0f);
        a.r.assign(sc.length, 0.0f);
        if (! in.active() && ! in.activate())
        {
            a.error = true;
            a.errorText = "activate failed";
            a.errorSection = "3.2";
            return;
        }
        events_ = sc.events;
        setup();
        if (notes_ && sc.length > 0) // a wildcard choke in the last block, as a host does when it stops (SPEC 4.6)
            events_.push_back({sc.length - 1, Ev::Choke, -1, -1});
        std::stable_sort(events_.begin(), events_.end(), [](const Event& x, const Event& y) { return x.frame < y.frame; });
        // The transport changes at a block start (SPEC 5: it describes frame 0), and so does the track transpose (4.10).
        for (const auto& e : events_)
        {
            const bool change = e.type == Ev::Play || e.type == Ev::Stop || e.type == Ev::Transpose;
            if (change || e.type == Ev::Split)
                boundaries_.insert(e.frame);
        }
        playing_ = sc.playing;
    }

    Audio a;
    bool done() const { return a.error || pos_ >= sc_.length; }
    uint64_t pos() const { return pos_; }

    void block(uint64_t until); // audio thread: one block that ends at or before `until`
    void endChunk();            // audio thread: stop processing when a restart waits (SPEC 3.6)
    void stop();                // audio thread, at the end
    void service()              // main thread, between chunks
    {
        in_.checkOutput(out_);
        const int before = in_.restartsHonoured;
        in_.pump();
        if (in_.restartsHonoured != before) // the ports and the note dialect may have changed
        {
            setup();
            transposeDue_ = true; // SPEC 4.10: after each activation
            if (asleep_)
                a.asleep.push_back({sleepStart_, pos_, sleepWhy_});
            asleep_ = false;
            if (! in_.active())
            {
                a.error = true;
                a.errorText = "activate failed after request_restart";
                a.errorSection = "3.6";
            }
        }
    }
    void finish() // main thread
    {
        in_.checkOutput(out_);
        in_.pump();
        in_.steadyBase = opt_.keepActive ? in_.steadyBase + static_cast<int64_t>(pos_) : 0;
        if (! opt_.keepActive)
            in_.deactivate();
    }

  private:
    void setup()
    {
        buffers_.setup(in_.ports, kMaxBlock);
        notes_ = in_.role == Role::Instrument && in_.dialect != 0;
        midi_ = in_.dialect == CLAP_NOTE_DIALECT_MIDI;
        cookies_.clear();
        for (const auto& p : in_.params())
            cookies_[p.info.id] = p.info.cookie;
    }
    // A note event in the instance's dialect (SPEC 4.1); key and id -1 with a NOTE_OFF or choke: a wildcard (4.5).
    void note(Ev type, uint32_t t, int key, int32_t id, double velocity)
    {
        if (type == Ev::NoteOn)
            held_.push_back({key, id});
        else
            release(held_, key, id);
        const auto port = in_.notePort;
        if (! midi_)
        {
            const uint16_t clapType = type == Ev::NoteOn    ? CLAP_EVENT_NOTE_ON
                                      : type == Ev::NoteOff ? CLAP_EVENT_NOTE_OFF
                                                            : CLAP_EVENT_NOTE_CHOKE;
            const bool wildcard = type != Ev::NoteOn && key < 0 && id < 0; // SPEC 4.5: all -1
            list_.note(clapType, t, static_cast<int16_t>(key), id, type == Ev::NoteOn ? velocity : 0.0,
                       wildcard ? -1 : 0, wildcard ? -1 : port);
        }
        else if (type == Ev::NoteOn) // MIDI velocity 0 is a note-off: velocities map to 1..127
            list_.midi(t, 0x90, static_cast<uint8_t>(key & 0x7f),
                       static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(velocity * 127)), 1, 127)),
                       static_cast<uint16_t>(port));
        else if (key < 0) // SPEC 4.5: all-notes-off CC 123, choke (all-sound-off) CC 120
            list_.midi(t, 0xB0, type == Ev::NoteOff ? 123 : 120, 0, static_cast<uint16_t>(port));
        else // MIDI has no choke of one key: the checker's MIDI scenarios choke only with the wildcard (CC 120)
            list_.midi(t, 0x80, static_cast<uint8_t>(key & 0x7f), 64, static_cast<uint16_t>(port));
    }

    Instance& in_;
    const Scenario& sc_;
    RenderOptions opt_;
    BlockSizes sizes_;
    std::vector<Event> events_;
    std::set<uint64_t> boundaries_;
    kit::Buffers buffers_;
    kit::EventList list_;
    kit::OutEvents out_;
    std::vector<Held> held_;
    std::unordered_map<clap_id, void*> cookies_;
    bool notes_ = false, midi_ = false, playing_ = true, asleep_ = false, transposeDue_ = true;
    int32_t transpose_ = 0;
    uint64_t played_ = 0, quietFrames_ = 0, sleepStart_ = 0, pos_ = 0;
    clap_process_status sleepWhy_ = CLAP_PROCESS_SLEEP;
    std::size_t next_ = 0;
};

void Renderer::block(uint64_t until)
{
    if (done())
        return;
    const auto* plugin = in_.plugin();
    auto& host = in_.host();
    uint32_t n = static_cast<uint32_t>(std::min<uint64_t>({sizes_.next(), sc_.length - pos_, until - pos_}));
    const auto b = boundaries_.upper_bound(pos_);
    if (b != boundaries_.end() && *b < pos_ + n)
        n = static_cast<uint32_t>(*b - pos_);

    // Events of this block.
    list_.clear();
    bool wake = host.processPending.exchange(false);
    const bool wasPlaying = playing_;
    for (; next_ < events_.size() && events_[next_].frame < pos_ + n; ++next_)
    {
        const auto& e = events_[next_];
        const auto t = static_cast<uint32_t>(e.frame - pos_);
        switch (e.type)
        {
        case Ev::Play:
        case Ev::Stop:
            if (e.type == Ev::Stop && playing_ && notes_) // SPEC 4.5: a release when the sequencer stops
            {
                note(Ev::NoteOff, t, -1, -1, 0);
                wake = true;
            }
            playing_ = e.type == Ev::Play;
            break;
        case Ev::Param:
        {
            const auto it = cookies_.find(e.param);
            list_.param(t, e.param, e.value, it != cookies_.end() ? it->second : nullptr);
            wake = true;
            break;
        }
        case Ev::Transpose:
            transpose_ = static_cast<int32_t>(e.value);
            transposeDue_ = true;
            break;
        case Ev::Split:
            break;
        case Ev::GestureBegin:
        case Ev::GestureEnd:
            list_.gesture(e.type == Ev::GestureBegin ? CLAP_EVENT_PARAM_GESTURE_BEGIN : CLAP_EVENT_PARAM_GESTURE_END, t,
                          e.param);
            break;
        case Ev::NoteOn:
        case Ev::NoteOff:
        case Ev::Choke:
            if (! notes_)
                break;
            wake = true;
            note(e.type, t, e.key, e.id, e.value);
            break;
        }
    }
    if (playing_ && ! wasPlaying)
        wake = true; // SPEC 11.5: the transport starting
    // A restart waits: the last block before the host stops the plug-in chokes what it holds (SPEC 3.6, 4.6).
    if (notes_ && pos_ + n == until && in_.restartPending() && ! held_.empty())
    {
        note(Ev::Choke, n - 1, -1, -1, 0);
        wake = true;
    }

    // Audio inputs.
    bool inputSounds = false;
    for (std::size_t p = 0; p < in_.ports.in.size(); ++p)
    {
        const auto track = in_.wantedTrack(p); // SPEC 3.10: asked while it sleeps too; its own track is silent
        const bool heard = track != 0 && track != Instance::kOwnTrack;
        const bool signal = heard || ((in_.role == Role::Effect || in_.liveInput) && static_cast<int>(p) == in_.mainIn);
        const bool always = sc_.input.empty() && (in_.liveInput || (heard && in_.role == Role::Instrument));
        const uint32_t channels = in_.ports.in[p].channels;
        uint64_t mask = 0;
        for (uint32_t c = 0; c < channels; ++c)
        {
            float* d = buffers_.in(p, c);
            bool zero = true;
            for (uint32_t i = 0; i < n; ++i)
            {
                float v = 0;
                const uint64_t f = pos_ + i;
                if (signal && (always ? ! heard || f >= kMaxBlock : inSpan(sc_.input, f))) // a track comes a block late
                    v = channels == 1 ? 0.5f * (testSignal(f, 0) + testSignal(f, 1)) // SPEC 3.5
                                      : testSignal(f, c);
                d[i] = v;
                zero = zero && std::fabs(v) <= kSilence; // SPEC 11: silent input is at most 1e-6
            }
            if (zero && c < 64 && std::all_of(d, d + n, [](float x) { return x == 0.0f; }))
                mask |= 1ull << c; // constant_mask only for exact silence
            inputSounds = inputSounds || ! zero;
        }
        buffers_.inputs()[p].constant_mask = mask; // SPEC 3.4: silence with constant_mask set
    }
    if (inputSounds)
        wake = true; // SPEC 11.5: non-silent effect or instrument input

    // The transport for frame 0 of the block (SPEC 5).
    clap_event_transport_t tr{};
    tr.header = {sizeof(clap_event_transport_t), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_TRANSPORT, 0};
    tr.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE | CLAP_TRANSPORT_HAS_TIME_SIGNATURE |
               (playing_ ? static_cast<uint32_t>(CLAP_TRANSPORT_IS_PLAYING) : 0u);
    const double beats = static_cast<double>(played_) * sc_.tempo / 60.0 / kRate;
    tr.tempo = sc_.tempo;
    tr.tempo_inc = 0;
    tr.song_pos_beats = static_cast<clap_beattime>(std::llround(beats * CLAP_BEATTIME_FACTOR));
    tr.bar_number = static_cast<int32_t>(std::floor(beats / 4));
    tr.bar_start = static_cast<clap_beattime>(tr.bar_number) * 4 * CLAP_BEATTIME_FACTOR;
    tr.tsig_num = 4;
    tr.tsig_denom = 4;
    if (sc_.garbageOptional) // plausible values in fields whose flags stay clear
    {
        tr.song_pos_seconds = static_cast<clap_sectime>(7.25 * CLAP_SECTIME_FACTOR);
        tr.loop_start_beats = static_cast<clap_beattime>(3.37 * CLAP_BEATTIME_FACTOR);
        tr.loop_end_beats = static_cast<clap_beattime>(11.9 * CLAP_BEATTIME_FACTOR);
        tr.loop_start_seconds = static_cast<clap_sectime>(1.7 * CLAP_SECTIME_FACTOR);
        tr.loop_end_seconds = static_cast<clap_sectime>(5.1 * CLAP_SECTIME_FACTOR);
    }

    if (asleep_ && wake)
    {
        a.asleep.push_back({sleepStart_, pos_, sleepWhy_});
        ++a.wakes;
        asleep_ = false;
        quietFrames_ = 0;
    }
    if (asleep_)
    {
        played_ += playing_ ? n : 0;
        pos_ += n;
        return; // the host outputs silence for a sleeping plug-in
    }
    if (! in_.processing) // the first block, after a wake (SPEC 11.5) or after a restart
    {
        if (! plugin->start_processing(plugin))
        {
            a.error = true;
            a.errorText = "start_processing returned false at " + seconds(pos_);
            a.errorSection = "10.4";
            return;
        }
        in_.processing = true;
    }
    if (transposeDue_ && opt_.transpose && in_.transpose) // SPEC 4.10: before the first process it applies to
        in_.transpose->set_transpose(plugin, transpose_);
    transposeDue_ = false;

    for (std::size_t p = 0; p < in_.ports.out.size(); ++p)
        for (uint32_t c = 0; c < in_.ports.out[p].channels; ++c)
            std::fill_n(buffers_.out(p, c), n, 0.0f);
    for (std::size_t p = 0; p < buffers_.outputCount(); ++p)
        buffers_.outputs()[p].constant_mask = 0;
    clap_process_t pr{};
    pr.steady_time = in_.steadyBase + static_cast<int64_t>(pos_);
    pr.frames_count = n;
    pr.transport = &tr;
    pr.audio_inputs = buffers_.inputs();
    pr.audio_inputs_count = buffers_.inputCount();
    pr.audio_outputs = buffers_.outputs();
    pr.audio_outputs_count = buffers_.outputCount();
    pr.in_events = list_.clap();
    pr.out_events = out_.clap();
    host.flushPending = false; // SPEC 6.7: this process answers a request_flush (the plug-in sends its edits here)
    const clap_process_status status = plugin->process(plugin, &pr);
    ++a.calls;
    if (status == CLAP_PROCESS_ERROR)
    {
        a.error = true;
        a.errorText = "process returned CLAP_PROCESS_ERROR at " + seconds(pos_);
        a.errorSection = "10.5";
        plugin->stop_processing(plugin);
        in_.processing = false;
        return;
    }
    double blockPeak = 0;
    if (in_.mainOut >= 0 && in_.ports.out[static_cast<std::size_t>(in_.mainOut)].channels > 0)
    {
        const auto port = static_cast<std::size_t>(in_.mainOut);
        const bool stereo = in_.ports.out[port].channels > 1;
        const float* l = buffers_.out(port, 0);
        const float* r = stereo ? buffers_.out(port, 1) : l; // SPEC 3.4: a mono output on both sides
        // CLAP audio-buffer.h: a channel whose constant_mask bit is set holds its first sample throughout.
        const uint64_t mask = buffers_.outputs()[port].constant_mask;
        const bool lConst = mask & 1u, rConst = stereo ? (mask & 2u) != 0 : lConst;
        for (uint32_t i = 0; i < n; ++i)
        {
            const float lv = l[lConst ? 0 : i], rv = r[rConst ? 0 : i];
            a.l[pos_ + i] = lv;
            a.r[pos_ + i] = rv;
            if (! std::isfinite(lv) || ! std::isfinite(rv))
            {
                if (! a.nonFinite)
                    a.nonFiniteAt = pos_ + i;
                a.nonFinite = true;
            }
            blockPeak = std::max<double>(blockPeak, std::max(std::fabs(lv), std::fabs(rv)));
        }
    }
    played_ += playing_ ? n : 0;
    pos_ += n;

    if (host.tailChanges.exchange(0) > 0) // SPEC 11.3: re-read the tail after clap_host_tail.changed
        if (const auto* te = in_.ext<clap_plugin_tail_t>(CLAP_EXT_TAIL))
            in_.tail = te->get ? te->get(plugin) : 0;
    // Quiet: output peak at most 1e-6, no note held and silent input.
    const bool quiet = blockPeak <= kSilence && held_.empty() && ! inputSounds;
    quietFrames_ = quiet ? quietFrames_ + n : 0;
    if (! opt_.sleep)
        return;
    bool sleep = false;
    if (status == CLAP_PROCESS_SLEEP) // SPEC 11.1: until a wake
        sleep = true;
    else if (status == CLAP_PROCESS_CONTINUE_IF_NOT_QUIET) // SPEC 11.2: after one quiet block
        sleep = quiet;
    else if (status == CLAP_PROCESS_TAIL) // SPEC 11.3: clap.tail frames of quiet; never an infinite tail
        sleep = quiet && in_.tail < 0x7fffffffu && quietFrames_ >= std::max<uint64_t>(in_.tail, n);
    else // CONTINUE: after 3450 blocks of 64 frames of quiet (SPEC 11.4, a departure from CLAP)
        sleep = quietFrames_ >= kContinueQuietFrames;
    if (sleep && pos_ < sc_.length)
    {
        plugin->stop_processing(plugin); // SPEC 10.2: before the plug-in sleeps
        in_.processing = false;
        asleep_ = true;
        sleepStart_ = pos_;
        sleepWhy_ = status;
    }
}

void Renderer::endChunk()
{
    if (! a.error && in_.processing && in_.restartPending())
    {
        in_.plugin()->stop_processing(in_.plugin());
        in_.processing = false;
    }
}

void Renderer::stop()
{
    if (asleep_)
        a.asleep.push_back({sleepStart_, sc_.length, sleepWhy_});
    asleep_ = false;
    if (in_.processing)
        in_.plugin()->stop_processing(in_.plugin());
    in_.processing = false;
}
} // namespace

std::vector<Audio> renderTogether(const std::vector<Instance*>& ins, const Scenario& sc, const RenderOptions& opt)
{
    std::vector<std::unique_ptr<Renderer>> rs;
    for (auto* in : ins)
        rs.push_back(std::make_unique<Renderer>(*in, sc, opt));
    auto& audio = ins.front()->session().audio;
    const auto allDone = [&] { return std::all_of(rs.begin(), rs.end(), [](const auto& r) { return r->done(); }); };
    for (uint64_t until = kChunk; ! allDone(); until += kChunk)
    {
        audio.run([&] {
            for (bool more = true; more;)
            {
                more = false;
                for (auto& r : rs)
                    if (! r->done() && r->pos() < until)
                    {
                        r->block(until);
                        more = more || (! r->done() && r->pos() < until);
                    }
            }
            for (auto& r : rs)
                r->endChunk();
        });
        for (auto& r : rs)
            r->service();
    }
    audio.run([&] {
        for (auto& r : rs)
            r->stop();
    });
    std::vector<Audio> out;
    for (auto& r : rs)
    {
        r->finish();
        out.push_back(std::move(r->a));
    }
    return out;
}

Audio render(Instance& in, const Scenario& sc, const RenderOptions& opt)
{
    return std::move(renderTogether({&in}, sc, opt).front());
}

Diff compare(const Audio& a, const Audio& b, uint64_t from, uint64_t to)
{
    Diff d;
    const uint64_t end = std::min<uint64_t>({to, a.l.size(), b.l.size()});
    if (a.l.size() != b.l.size())
        d.identical = false;
    for (uint64_t i = from; i < end; ++i)
    {
        const double x = std::max(std::fabs(static_cast<double>(a.l[i]) - b.l[i]),
                                  std::fabs(static_cast<double>(a.r[i]) - b.r[i]));
        const bool differ = ! (x == 0.0); // NaN counts as a difference
        if (differ)
            d.identical = false;
        const double v = std::isnan(x) ? 1e30 : x;
        if (v > d.maxAbs)
        {
            d.maxAbs = v;
            d.at = i;
        }
    }
    return d;
}

Diff compareLevels(const Audio& a, const Audio& b)
{
    constexpr uint64_t window = 1024;
    Diff d;
    const uint64_t end = std::min(a.l.size(), b.l.size());
    const auto rms = [&](const std::vector<float>& x, uint64_t from) {
        double sum = 0;
        for (uint64_t i = from; i < from + window; ++i)
            sum += static_cast<double>(x[i]) * x[i];
        return std::sqrt(sum / window);
    };
    for (uint64_t from = 0; from + window <= end; from += window)
    {
        const double x = std::max(std::fabs(rms(a.l, from) - rms(b.l, from)), std::fabs(rms(a.r, from) - rms(b.r, from)));
        const double v = std::isnan(x) ? 1e30 : x;
        if (v > d.maxAbs)
        {
            d.maxAbs = v;
            d.at = from;
        }
    }
    d.identical = d.maxAbs == 0;
    return d;
}

double peak(const Audio& a, uint64_t from, uint64_t to)
{
    double p = 0;
    for (uint64_t i = from; i < std::min<uint64_t>(to, a.l.size()); ++i)
        p = std::max(p, std::max(std::fabs(static_cast<double>(a.l[i])), std::fabs(static_cast<double>(a.r[i]))));
    return p;
}

uint64_t quietFrom(const Audio& a, double thr, uint64_t from)
{
    uint64_t q = a.l.size();
    for (uint64_t i = a.l.size(); i > from; --i)
    {
        if (std::fabs(a.l[i - 1]) > thr || std::fabs(a.r[i - 1]) > thr || ! std::isfinite(a.l[i - 1]))
            break;
        q = i - 1;
    }
    return std::max(q, from);
}

} // namespace sp16plugins::check
