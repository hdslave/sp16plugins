// SPDX-License-Identifier: MIT
//
// The checker's host: sessions, instances and the block loop that renders a scenario.
#include "check.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <set>
#include <unistd.h>

namespace sixteen::check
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

void Reporter::hostViolation(const sixteen_conformance_violation_t& v)
{
    write("H\t" + clean(v.section) + "\t" + clean(v.code) + "\t" + clean(v.plugin_id) + "\t" + std::to_string(v.count) +
          "\t" + clean(v.message));
}

// ---- Session ------------------------------------------------------------------------------------------------------

Session::Session(std::string p, Reporter& r, bool v) : main(std::this_thread::get_id()), out(r), path(std::move(p)), verbose(v)
{
}

Session::~Session()
{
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
    lib.deinit();
    if (const auto fn = lib.reportFn())
    {
        const auto* r = fn(SIXTEEN_CONFORMANCE_FINAL);
        if (r && r->struct_size >= sizeof(sixteen_conformance_report_t) - sizeof(r->violations))
        {
            for (uint32_t i = 0; i < r->violation_count && i < SIXTEEN_CONFORMANCE_MAX_VIOLATIONS; ++i)
                out.hostViolation(r->violations[i]);
            if (r->violations_lost)
            {
                sixteen_conformance_violation_t lost{};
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
        s.out.result(Status::Fail, "1.1", id, "create_plugin returned null");
        return nullptr;
    }
    if (! in->p_->init(in->p_))
    {
        s.out.result(Status::Fail, "1.1", id, "plugin->init returned false");
        in->p_->destroy(in->p_);
        in->p_ = nullptr;
        return nullptr;
    }
    const auto* d = in->p_->desc;
    const bool instrumentFeature = hasFeature(d, CLAP_PLUGIN_FEATURE_INSTRUMENT);
    const bool effectFeature = hasFeature(d, CLAP_PLUGIN_FEATURE_AUDIO_EFFECT);
    // SPEC 4.1: the first input note port with the CLAP dialect gets CLAP events, whatever it prefers; else the first
    // port with MIDI gets MIDI 1.0; a plug-in without clap.note-ports gets CLAP events on port 0.
    if (const auto* np = in->ext<clap_plugin_note_ports_t>(CLAP_EXT_NOTE_PORTS))
    {
        const uint32_t n = np->count && np->get ? std::min<uint32_t>(np->count(in->p_, true), 32) : 0;
        int midiPort = -1;
        for (uint32_t i = 0; i < n && ! in->dialect; ++i)
        {
            clap_note_port_info_t info{};
            if (! np->get(in->p_, i, true, &info))
                continue;
            if (info.supported_dialects & CLAP_NOTE_DIALECT_CLAP)
            {
                in->dialect = CLAP_NOTE_DIALECT_CLAP;
                in->notePort = static_cast<int16_t>(i);
            }
            else if (midiPort < 0 && (info.supported_dialects & CLAP_NOTE_DIALECT_MIDI))
                midiPort = static_cast<int>(i);
        }
        if (! in->dialect && midiPort >= 0)
        {
            in->dialect = CLAP_NOTE_DIALECT_MIDI;
            in->notePort = static_cast<int16_t>(midiPort);
        }
    }
    else if (instrumentFeature)
    {
        in->dialect = CLAP_NOTE_DIALECT_CLAP;
        in->legacyNotes = true;
    }
    in->readPorts();
    if (instrumentFeature)
        in->role = Role::Instrument;
    else if (effectFeature)
        in->role = Role::Effect;
    else if (in->dialect)
        in->role = Role::Instrument;
    else if (in->mainIn >= 0)
        in->role = Role::Effect;
    return in;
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

void Instance::pump()
{
    host_->pump(p_);
    if (host_->restartRequests.load() > restartsHonoured)
    {
        restartsHonoured = host_->restartRequests.load();
        const bool was = active_;
        if (was)
            deactivate();
        readPorts();
        params();
        if (was)
            activate();
    }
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
}

bool Instance::activate()
{
    if (active_)
        return true;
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

bool Instance::flushParams(const std::vector<std::pair<clap_id, double>>& values)
{
    const auto* ext = this->ext<clap_plugin_params_t>(CLAP_EXT_PARAMS);
    if (! ext || ! ext->flush)
        return false;
    kit::EventList events;
    for (const auto& [id, v] : values)
        events.param(0, id, v);
    kit::OutEvents out;
    if (active_) // SPEC 10.3: on the audio thread while active
        s_.audio.run([&] { ext->flush(p_, events.clap(), out.clap()); });
    else
        ext->flush(p_, events.clap(), out.clap());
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
} // namespace

Audio render(Instance& in, const Scenario& scenario, const RenderOptions& opt)
{
    Audio a;
    a.l.assign(scenario.length, 0.0f);
    a.r.assign(scenario.length, 0.0f);
    if (! in.active() && ! in.activate())
    {
        a.error = true;
        a.errorText = "activate failed";
        return a;
    }
    std::vector<Event> events = scenario.events;
    const bool notes = in.role == Role::Instrument && in.dialect != 0;
    if (scenario.finalChoke && notes && scenario.length > 0)
        events.push_back({scenario.length - 1, Ev::Choke, -1, -1});
    std::stable_sort(events.begin(), events.end(), [](const Event& x, const Event& y) { return x.frame < y.frame; });
    std::set<uint64_t> boundaries; // the transport changes at a block start (SPEC 5: it describes frame 0)
    for (const auto& e : events)
        if (e.type == Ev::Play || e.type == Ev::Stop)
            boundaries.insert(e.frame);

    kit::Buffers buffers;
    buffers.setup(in.ports, kMaxBlock);
    const auto* plugin = in.plugin();
    auto& host = in.host();
    const bool midi = in.dialect == CLAP_NOTE_DIALECT_MIDI;

    in.session().audio.run([&] {
        if (! plugin->start_processing(plugin))
        {
            a.error = true;
            a.errorText = "start_processing returned false";
            return;
        }
        BlockSizes sizes(opt.blocks);
        kit::EventList list;
        kit::OutEvents outEvents;
        std::vector<Held> held;
        bool playing = scenario.playing, asleep = false;
        uint64_t played = 0, quietFrames = 0, sleepStart = 0;
        clap_process_status sleepWhy = CLAP_PROCESS_SLEEP;
        std::size_t next = 0;
        uint64_t pos = 0;
        while (pos < scenario.length)
        {
            uint32_t n = static_cast<uint32_t>(std::min<uint64_t>(sizes.next(), scenario.length - pos));
            const auto b = boundaries.upper_bound(pos);
            if (b != boundaries.end() && *b < pos + n)
                n = static_cast<uint32_t>(*b - pos);

            // Events of this block.
            list.clear();
            bool wake = host.processPending.exchange(false);
            const bool wasPlaying = playing;
            for (; next < events.size() && events[next].frame < pos + n; ++next)
            {
                const auto& e = events[next];
                const auto t = static_cast<uint32_t>(e.frame - pos);
                switch (e.type)
                {
                case Ev::Play:
                case Ev::Stop:
                    playing = e.type == Ev::Play;
                    break;
                case Ev::Param:
                    list.param(t, e.param, e.value);
                    wake = true;
                    break;
                case Ev::GestureBegin:
                case Ev::GestureEnd:
                    list.gesture(e.type == Ev::GestureBegin ? CLAP_EVENT_PARAM_GESTURE_BEGIN : CLAP_EVENT_PARAM_GESTURE_END,
                                 t, e.param);
                    break;
                case Ev::NoteOn:
                case Ev::NoteOff:
                case Ev::Choke:
                    if (! notes)
                        break;
                    wake = true;
                    if (e.type == Ev::NoteOn)
                        held.push_back({e.key, e.id});
                    else
                        release(held, e.key, e.id);
                    if (! midi)
                    {
                        const uint16_t type = e.type == Ev::NoteOn    ? CLAP_EVENT_NOTE_ON
                                              : e.type == Ev::NoteOff ? CLAP_EVENT_NOTE_OFF
                                                                      : CLAP_EVENT_NOTE_CHOKE;
                        const bool wildcard = e.type != Ev::NoteOn && e.key < 0 && e.id < 0; // SPEC 4.5: all -1
                        list.note(type, t, static_cast<int16_t>(e.key), e.id, e.type == Ev::NoteOn ? e.value : 0.0,
                                  wildcard ? -1 : 0, wildcard ? -1 : in.notePort);
                    }
                    else if (e.type == Ev::NoteOn)
                        list.midi(t, 0x90, static_cast<uint8_t>(e.key & 0x7f),
                                  static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(e.value * 127)), 1, 127)),
                                  static_cast<uint16_t>(in.notePort));
                    else if (e.key < 0) // SPEC 4.5: all-notes-off CC 123, choke (all-sound-off) CC 120
                        list.midi(t, 0xB0, e.type == Ev::NoteOff ? 123 : 120, 0, static_cast<uint16_t>(in.notePort));
                    else
                        list.midi(t, 0x80, static_cast<uint8_t>(e.key & 0x7f), 64, static_cast<uint16_t>(in.notePort));
                    break;
                }
            }
            if (playing && ! wasPlaying)
                wake = true; // SPEC 11.5: the transport starting

            // Audio inputs.
            bool inputSounds = false;
            for (std::size_t p = 0; p < in.ports.in.size(); ++p)
            {
                const bool signal = in.role == Role::Effect && static_cast<int>(p) == in.mainIn;
                const uint32_t channels = in.ports.in[p].channels;
                uint64_t mask = 0;
                for (uint32_t c = 0; c < channels; ++c)
                {
                    float* d = buffers.in(p, c);
                    bool zero = true;
                    for (uint32_t i = 0; i < n; ++i)
                    {
                        float v = 0;
                        const uint64_t f = pos + i;
                        if (signal && inSpan(scenario.input, f))
                            v = channels == 1 ? 0.5f * (testSignal(f, 0) + testSignal(f, 1)) // SPEC 3.5
                                              : testSignal(f, c);
                        d[i] = v;
                        zero = zero && std::fabs(v) <= kSilence; // SPEC 11: silent input is at most 1e-6
                    }
                    if (zero && c < 64 && std::all_of(d, d + n, [](float x) { return x == 0.0f; }))
                        mask |= 1ull << c; // constant_mask only for exact silence
                    inputSounds = inputSounds || ! zero;
                }
                buffers.inputs()[p].constant_mask = mask; // SPEC 3.4: silence with constant_mask set
            }
            if (inputSounds)
                wake = true; // SPEC 11.5: an effect's input that is not silent

            // The transport for frame 0 of the block (SPEC 5).
            clap_event_transport_t tr{};
            tr.header = {sizeof(clap_event_transport_t), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_TRANSPORT, 0};
            tr.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE | CLAP_TRANSPORT_HAS_TIME_SIGNATURE |
                       (playing ? static_cast<uint32_t>(CLAP_TRANSPORT_IS_PLAYING) : 0u);
            const double beats = static_cast<double>(played) * scenario.tempo / 60.0 / kRate;
            tr.tempo = scenario.tempo;
            tr.tempo_inc = 0;
            tr.song_pos_beats = static_cast<clap_beattime>(std::llround(beats * CLAP_BEATTIME_FACTOR));
            tr.bar_number = static_cast<int32_t>(std::floor(beats / 4));
            tr.bar_start = static_cast<clap_beattime>(tr.bar_number) * 4 * CLAP_BEATTIME_FACTOR;
            tr.tsig_num = 4;
            tr.tsig_denom = 4;
            if (scenario.garbageOptional) // plausible values in fields whose flags stay clear
            {
                tr.song_pos_seconds = static_cast<clap_sectime>(7.25 * CLAP_SECTIME_FACTOR);
                tr.loop_start_beats = static_cast<clap_beattime>(3.37 * CLAP_BEATTIME_FACTOR);
                tr.loop_end_beats = static_cast<clap_beattime>(11.9 * CLAP_BEATTIME_FACTOR);
                tr.loop_start_seconds = static_cast<clap_sectime>(1.7 * CLAP_SECTIME_FACTOR);
                tr.loop_end_seconds = static_cast<clap_sectime>(5.1 * CLAP_SECTIME_FACTOR);
            }

            if (asleep && wake)
            {
                if (! plugin->start_processing(plugin))
                {
                    a.error = true;
                    a.errorText = "start_processing returned false on a wake";
                    return;
                }
                asleep = false;
                a.asleep.push_back({sleepStart, pos, sleepWhy});
                ++a.wakes;
                quietFrames = 0;
            }
            if (asleep)
            {
                played += playing ? n : 0;
                pos += n;
                continue; // the host outputs silence for a sleeping plug-in
            }

            for (std::size_t p = 0; p < in.ports.out.size(); ++p)
                for (uint32_t c = 0; c < in.ports.out[p].channels; ++c)
                    std::fill_n(buffers.out(p, c), n, 0.0f);
            for (std::size_t p = 0; p < buffers.outputCount(); ++p)
                buffers.outputs()[p].constant_mask = 0;
            clap_process_t pr{};
            pr.steady_time = static_cast<int64_t>(pos);
            pr.frames_count = n;
            pr.transport = &tr;
            pr.audio_inputs = buffers.inputs();
            pr.audio_inputs_count = buffers.inputCount();
            pr.audio_outputs = buffers.outputs();
            pr.audio_outputs_count = buffers.outputCount();
            pr.in_events = list.clap();
            pr.out_events = outEvents.clap();
            const clap_process_status status = plugin->process(plugin, &pr);
            ++a.calls;
            if (status == CLAP_PROCESS_ERROR)
            {
                a.error = true;
                a.errorText = "process returned CLAP_PROCESS_ERROR at " + seconds(pos);
                plugin->stop_processing(plugin);
                return;
            }
            double blockPeak = 0;
            if (in.mainOut >= 0)
            {
                const auto& port = in.ports.out[static_cast<std::size_t>(in.mainOut)];
                const float* l = port.channels > 0 ? buffers.out(static_cast<std::size_t>(in.mainOut), 0) : nullptr;
                const float* r = port.channels > 1 ? buffers.out(static_cast<std::size_t>(in.mainOut), 1) : l;
                for (uint32_t i = 0; l && i < n; ++i)
                {
                    a.l[pos + i] = l[i];
                    a.r[pos + i] = r[i]; // SPEC 3.3: a mono output on both sides
                    if (! std::isfinite(l[i]) || ! std::isfinite(r[i]))
                    {
                        if (! a.nonFinite)
                            a.nonFiniteAt = pos + i;
                        a.nonFinite = true;
                    }
                    blockPeak = std::max<double>(blockPeak, std::max(std::fabs(l[i]), std::fabs(r[i])));
                }
            }
            played += playing ? n : 0;
            pos += n;

            if (host.tailChanges.exchange(0) > 0) // SPEC 11.3: re-read the tail after clap_host_tail.changed
                if (const auto* te = in.ext<clap_plugin_tail_t>(CLAP_EXT_TAIL))
                    in.tail = te->get ? te->get(plugin) : 0;
            // Quiet: output peak at most 1e-6, no note held and (an effect) silent input.
            const bool quiet = blockPeak <= kSilence && held.empty() && ! inputSounds;
            quietFrames = quiet ? quietFrames + n : 0;
            if (! opt.sleep)
                continue;
            bool sleep = false;
            if (status == CLAP_PROCESS_SLEEP) // SPEC 11.1: until a wake
                sleep = true;
            else if (status == CLAP_PROCESS_CONTINUE_IF_NOT_QUIET) // SPEC 11.2: after one quiet block
                sleep = quiet;
            else if (status == CLAP_PROCESS_TAIL) // SPEC 11.3: clap.tail frames of quiet; never an infinite tail
                sleep = quiet && in.tail < 0x7fffffffu && quietFrames >= std::max<uint64_t>(in.tail, n);
            else // CONTINUE: after 3450 blocks of 64 frames of quiet (SPEC 11.4, a departure from CLAP)
                sleep = quietFrames >= kContinueQuietFrames;
            if (sleep && pos < scenario.length)
            {
                plugin->stop_processing(plugin); // SPEC 10.2: before the plug-in sleeps
                asleep = true;
                sleepStart = pos;
                sleepWhy = status;
            }
        }
        if (asleep)
            a.asleep.push_back({sleepStart, scenario.length, sleepWhy});
        else
            plugin->stop_processing(plugin);
    });
    in.pump();
    if (! opt.keepActive)
        in.deactivate();
    return a;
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

} // namespace sixteen::check
