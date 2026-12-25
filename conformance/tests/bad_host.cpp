// SPDX-License-Identifier: MIT
//
// A host that breaks one SPEC rule on purpose, to show that the conformance plug-in's report catches it.
//
//   bad-host <sp16plugins-conformance.clap> <mode>      run one mode; exit 0 when the report shows what the mode broke
//   bad-host <sp16plugins-conformance.clap> --list      list the modes
//
// Mode "good" breaks nothing and expects an empty report: it shows the rest of this host is clean.
#include "kit_host.h"

#include <sixteen/track-input.h>
#include <sixteen/transpose.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace sp16plugins::kit;

namespace
{
const char* const kInstrument = SP16PLUGINS_CONFORMANCE_INSTRUMENT_ID;
const char* const kParamsOnly = SP16PLUGINS_CONFORMANCE_PARAMS_ONLY_ID;
const char* const kStereoFx = SP16PLUGINS_CONFORMANCE_STEREO_FX_ID;
const char* const kMonoFx = SP16PLUGINS_CONFORMANCE_MONO_FX_ID;

clap_event_transport_t transport(uint32_t flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE |
                                                  CLAP_TRANSPORT_HAS_TIME_SIGNATURE | CLAP_TRANSPORT_IS_PLAYING)
{
    clap_event_transport_t t{};
    t.header = {sizeof t, 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_TRANSPORT, 0};
    t.flags = flags;
    t.tempo = 120;
    t.tsig_num = 4;
    t.tsig_denom = 4;
    return t;
}

// One loaded library, a host, an audio thread and the instances of one test.
class Rig
{
  public:
    // oneThread: the host's clap.thread-check calls the main thread its audio thread.
    explicit Rig(const std::string& path, Host::Offer offer = Host::Offer::All, bool oneThread = false)
    {
        std::string error;
        if (! lib.open(path, error))
        {
            std::fprintf(stderr, "cannot load %s: %s\n", path.c_str(), error.c_str());
            std::exit(2);
        }
        if (! lib.reportFn())
        {
            std::fprintf(stderr, "%s is not the conformance plug-in (no %s)\n", path.c_str(), SP16PLUGINS_CONFORMANCE_REPORT_SYMBOL);
            std::exit(2);
        }
        lib.init();
        host = std::make_unique<Host>(offer, main, oneThread ? main : audio.id());
    }

    struct Plugin
    {
        const clap_plugin_t* p = nullptr;
        Ports ports;
        Buffers buffers;
    };

    Plugin& create(const char* id)
    {
        auto pl = std::make_unique<Plugin>();
        const auto* f = static_cast<const clap_plugin_factory_t*>(lib.entry()->get_factory(CLAP_PLUGIN_FACTORY_ID));
        pl->p = f->create_plugin(f, host->clap(), id);
        pl->p->init(pl->p);
        readPorts(pl->p, pl->ports);
        pl->buffers.setup(pl->ports, 128);
        plugins.push_back(std::move(pl));
        return *plugins.back();
    }

    // Fills the inputs with silence (constant_mask set) and calls process on the calling thread.
    clap_process_status processHere(Plugin& pl, const EventList& events, uint32_t frames,
                                    const clap_event_transport_t* t, bool silentInputs = true)
    {
        for (std::size_t i = 0; i < pl.ports.in.size(); ++i)
        {
            for (uint32_t c = 0; c < pl.ports.in[i].channels; ++c)
                for (uint32_t k = 0; k < frames; ++k)
                    pl.buffers.in(i, c)[k] = silentInputs ? 0.0f : 0.25f * std::sin(0.1f * k);
            pl.buffers.inputs()[i].constant_mask = silentInputs ? (1u << pl.ports.in[i].channels) - 1 : 0;
        }
        clap_process_t pr{};
        pr.steady_time = steady;
        steady += frames;
        pr.frames_count = frames;
        pr.transport = t;
        pr.audio_inputs = pl.buffers.inputs();
        pr.audio_inputs_count = pl.buffers.inputCount();
        pr.audio_outputs = pl.buffers.outputs();
        pr.audio_outputs_count = pl.buffers.outputCount();
        pr.in_events = events.clap();
        pr.out_events = out.clap();
        return pl.p->process(pl.p, &pr);
    }

    // The right way: start, process the blocks (the last one chokes), stop, all on the audio thread.
    void play(Plugin& pl, const std::vector<EventList>& blocks, uint32_t frames = 64)
    {
        const auto t = transport();
        audio.run([&] {
            pl.p->start_processing(pl.p);
            for (const auto& b : blocks)
                processHere(pl, b, frames, &t);
            pl.p->stop_processing(pl.p);
        });
    }

    void destroyAll()
    {
        for (auto& pl : plugins)
            if (pl->p)
                pl->p->destroy(pl->p);
        plugins.clear();
    }

    Library lib;
    AudioThread audio;
    std::thread::id main = std::this_thread::get_id();
    std::unique_ptr<Host> host;
    std::vector<std::unique_ptr<Plugin>> plugins;
    OutEvents out;
    int64_t steady = 0;
};

// SPEC 4.5: a wildcard has port, channel, key and note_id all -1.
EventList chokeAll()
{
    EventList e;
    e.note(CLAP_EVENT_NOTE_CHOKE, 0, -1, -1, 0, -1, -1);
    return e;
}

// SPEC 3.6: read the latency after each activation.
void activate(Rig::Plugin& pl)
{
    pl.p->activate(pl.p, 44100, 1, 64);
    if (const auto* lat = static_cast<const clap_plugin_latency_t*>(pl.p->get_extension(pl.p, CLAP_EXT_LATENCY)))
        lat->get(pl.p);
}

const void* screen2(Rig::Plugin& pl)
{
    return pl.p->get_extension(pl.p, SIXTEEN_EXT_SCREEN);
}

void* cookieOf(Rig::Plugin& pl, clap_id id)
{
    const auto* params = static_cast<const clap_plugin_params_t*>(pl.p->get_extension(pl.p, CLAP_EXT_PARAMS));
    if (! params || ! params->count || ! params->get_info)
        return nullptr;
    const uint32_t n = params->count(pl.p);
    for (uint32_t i = 0; i < n; ++i)
    {
        clap_param_info_t info{};
        if (params->get_info(pl.p, i, &info) && info.id == id)
            return info.cookie;
    }
    return nullptr;
}

// SPEC 4.10: only the conformance plug-in's transpose variant offers it.
void setTranspose(Rig::Plugin& pl, int32_t semitones)
{
    const auto* t = static_cast<const sixteen_plugin_transpose_t*>(pl.p->get_extension(pl.p, SIXTEEN_EXT_TRANSPOSE));
    if (t)
        t->set_transpose(pl.p, semitones);
}

// SPEC 3.10: only the conformance plug-in's track-input variant offers it.
const sixteen_plugin_track_input_t* trackInput(Rig::Plugin& pl)
{
    return static_cast<const sixteen_plugin_track_input_t*>(pl.p->get_extension(pl.p, SIXTEEN_EXT_TRACK_INPUT));
}

struct Mode
{
    const char* name;
    const char* section; // nullptr: expects no violation at all
    const char* code;
    const char* what;
    std::function<void(Rig&)> run;
    bool warning = false;             // the report shows it as a warning, not a violation
    Host::Offer offer = Host::Offer::All;
    bool oneThread = false; // clap.thread-check calls the main thread the audio thread
};

// SPEC 4.10 on a host that makes every call on one thread, as an offline renderer may.
void oneThreadTranspose(Rig& r)
{
    auto& pl = r.create(kInstrument);
    setTranspose(pl, 2);
    const auto t = transport();
    for (int i = 0; i < 2; ++i)
    {
        pl.p->activate(pl.p, 44100, 1, 64);
        setTranspose(pl, 2);
        pl.p->start_processing(pl.p);
        r.processHere(pl, EventList{}, 64, &t);
        setTranspose(pl, 3);
        r.processHere(pl, chokeAll(), 64, &t);
        pl.p->stop_processing(pl.p);
        pl.p->deactivate(pl.p);
    }
}

// A clean session with every plug-in, used by "good" and as the frame around the other modes.
void cleanSession(Rig& r)
{
    auto& inst = r.create(kInstrument);
    inst.p->activate(inst.p, 44100, 1, 64);
    EventList on;
    on.note(CLAP_EVENT_NOTE_ON, 3, 60, 1, 0.8);
    on.note(CLAP_EVENT_NOTE_ON, 10, 60, 2, 0.5);
    on.param(17, 1, 0.4, cookieOf(inst, 1)); // SPEC 6.1: at any frame, with cookie
    {
        clap_event_param_mod_t mod{};
        mod.header = {sizeof mod, 20, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_MOD, 0};
        mod.param_id = 4; // Tone is CLAP_PARAM_IS_MODULATABLE
        mod.cookie = cookieOf(inst, 4);
        mod.note_id = -1;
        mod.port_index = mod.channel = mod.key = -1;
        mod.amount = 0.2;
        on.push(mod.header);
    }
    EventList off;
    off.note(CLAP_EVENT_NOTE_OFF, 7, 60, 1, 0);
    r.play(inst, {on, EventList{}, off, chokeAll()});
    inst.p->deactivate(inst.p);

    auto& po = r.create(kParamsOnly);
    po.p->activate(po.p, 44100, 1, 64);
    EventList midiOn;
    midiOn.midi(0, 0x90, 60, 100);
    EventList cc120;
    cc120.midi(0, 0xB0, 120, 0);
    r.play(po, {midiOn, EventList{}, cc120});
    po.p->deactivate(po.p);

    for (const char* id : {kStereoFx, kMonoFx})
    {
        auto& fx = r.create(id);
        activate(fx);
        EventList longer;
        longer.param(0, 3, 1, cookieOf(fx, 3)); // the mono effect's Delay: asks for a restart
        r.play(fx, {longer, EventList{}});
        if (r.host->restartRequests.exchange(0) > 0) // honour it: deactivate, re-read, activate (SPEC 3.6)
        {
            fx.p->deactivate(fx.p);
            readPorts(fx.p, fx.ports);
            activate(fx);
            r.play(fx, {EventList{}});
        }
        fx.p->deactivate(fx.p);
    }
    // The version 2 screen, a preset, a state round trip and an edit while inactive.
    const auto* scr = static_cast<const sixteen_plugin_screen_t*>(screen2(inst));
    uint16_t w = 0, h = 0;
    scr->preferred_size(inst.p, &w, &h);
    scr->on_open(inst.p, w, h);
    std::vector<uint32_t> px(static_cast<std::size_t>(w) * h);
    sixteen_screen_surface_t sf{sizeof sf, SIXTEEN_SCREEN_VERSION, px.data(), w, h, w, 0, 0};
    sixteen_screen_rect_t dirty[SIXTEEN_SCREEN_MAX_DIRTY];
    scr->render(inst.p, &sf, true, dirty, SIXTEEN_SCREEN_MAX_DIRTY);
    if (scr->touch(inst.p, SIXTEEN_TOUCH_DOWN, 10, h - 10))
        scr->render(inst.p, &sf, false, dirty, SIXTEEN_SCREEN_MAX_DIRTY);
    scr->on_close(inst.p);
    const auto* load = static_cast<const clap_plugin_preset_load_t*>(inst.p->get_extension(inst.p, CLAP_EXT_PRESET_LOAD));
    load->from_location(inst.p, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, "bright");
    const auto* st = static_cast<const clap_plugin_state_t*>(inst.p->get_extension(inst.p, CLAP_EXT_STATE));
    OStream saved;
    st->save(inst.p, saved.clap());
    IStream in(saved.data, 3);
    st->load(inst.p, in.clap());
    const auto* params = static_cast<const clap_plugin_params_t*>(inst.p->get_extension(inst.p, CLAP_EXT_PARAMS));
    EventList edit;
    edit.param(0, 4, 0.75, cookieOf(inst, 4));
    params->flush(inst.p, edit.clap(), r.out.clap());
}

std::vector<Mode> modes()
{
    std::vector<Mode> m;
    m.push_back({"good", nullptr, nullptr, "breaks nothing", [](Rig& r) { cleanSession(r); }});
    m.push_back({"init-twice", "10.1", "init-twice", "clap_entry.init twice before deinit", [](Rig& r) {
                     r.lib.entry()->init(r.lib.path().c_str());
                     cleanSession(r);
                     r.lib.entry()->deinit(); // the extra pair; Library::deinit makes the other
                 }});
    m.push_back({"deinit-live", "10.1", "deinit-live", "clap_entry.deinit while an instance exists", [](Rig& r) {
                     r.create(kStereoFx);
                     r.lib.deinit();
                     r.lib.init();
                 }});
    m.push_back({"no-deinit", "10.1", "no-deinit", "never calls clap_entry.deinit", [](Rig& r) {
                     cleanSession(r); // and main() then forgets the library without deinit
                 }});
    m.push_back({"process-main", "10.2", "audio-call-on-main",
                 "start_processing, process and stop on the main thread (a warning: CLAP allows it)", [](Rig& r) {
                     auto& pl = r.create(kStereoFx);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     const auto t = transport();
                     pl.p->start_processing(pl.p);
                     r.processHere(pl, EventList{}, 64, &t);
                     pl.p->stop_processing(pl.p);
                     pl.p->deactivate(pl.p);
                 },
                 true});
    m.push_back({"activate-audio", "10.2", "main-call-off-main", "activate and deactivate on the audio thread", [](Rig& r) {
                     auto& pl = r.create(kStereoFx);
                     r.audio.run([&] { pl.p->activate(pl.p, 44100, 1, 64); });
                     r.play(pl, {EventList{}});
                     r.audio.run([&] { pl.p->deactivate(pl.p); });
                 }});
    m.push_back({"no-start", "10.2", "process-not-started", "process without start_processing", [](Rig& r) {
                     auto& pl = r.create(kStereoFx);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     const auto t = transport();
                     r.audio.run([&] { r.processHere(pl, EventList{}, 64, &t); });
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"deactivate-processing", "10.2", "deactivate-processing", "deactivate without stop_processing", [](Rig& r) {
                     auto& pl = r.create(kStereoFx);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     const auto t = transport();
                     r.audio.run([&] {
                         pl.p->start_processing(pl.p);
                         r.processHere(pl, EventList{}, 64, &t);
                     });
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"held-note", "4.6", "held-at-stop", "stops processing an instrument that holds a note, without a choke",
                 [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     EventList on;
                     on.note(CLAP_EVENT_NOTE_ON, 0, 60, 1, 0.8);
                     r.play(pl, {on, EventList{}});
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"activate-args", "3.2", "activate-args", "activate(44100, 64, 64)", [](Rig& r) {
                     auto& pl = r.create(kStereoFx);
                     pl.p->activate(pl.p, 44100, 64, 64);
                     r.play(pl, {EventList{}});
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"big-block", "3.2", "process-frames", "a 128-frame block after activate(44100, 1, 64)", [](Rig& r) {
                     auto& pl = r.create(kStereoFx);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     r.play(pl, {EventList{}}, 128);
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"unsorted", "4.2", "event-order", "events out of time order", [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     EventList e;
                     e.note(CLAP_EVENT_NOTE_ON, 40, 60, 1, 0.8);
                     e.note(CLAP_EVENT_NOTE_ON, 20, 64, 2, 0.8);
                     r.play(pl, {e, chokeAll()});
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"midi-to-clap", "4.1", "midi-to-clap-port", "MIDI notes to a note port that supports the CLAP dialect",
                 [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     EventList e;
                     e.midi(0, 0x90, 60, 100);
                     EventList off;
                     off.midi(0, 0x80, 60, 0);
                     r.play(pl, {e, off});
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"clap-to-midi", "4.1", "clap-note-to-midi-port", "CLAP notes to a MIDI-only note port", [](Rig& r) {
                     auto& pl = r.create(kParamsOnly);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     EventList e;
                     e.note(CLAP_EVENT_NOTE_ON, 0, 60, 1, 0.8);
                     r.play(pl, {e});
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"transport-event-only", "5", "transport-as-event",
                 "the transport as a CLAP_EVENT_TRANSPORT event, clap_process.transport null", [](Rig& r) {
                     auto& pl = r.create(kStereoFx);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     EventList e;
                     e.transport(transport());
                     r.audio.run([&] {
                         pl.p->start_processing(pl.p);
                         r.processHere(pl, e, 64, nullptr);
                         pl.p->stop_processing(pl.p);
                     });
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"wildcard-partial", "4.5", "wildcard-fields", "an all-notes choke on port 0 channel 0 (not all -1)",
                 [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     EventList e;
                     e.note(CLAP_EVENT_NOTE_ON, 0, 60, 1, 0.8);
                     EventList c;
                     c.note(CLAP_EVENT_NOTE_CHOKE, 0, -1, -1, 0, 0, 0);
                     r.play(pl, {e, c});
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"latency-not-read", "3.6", "latency-not-read", "processes an effect with latency without reading it",
                 [](Rig& r) {
                     auto& pl = r.create(kMonoFx);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     r.play(pl, {EventList{}});
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"restart-ignored", "3.6", "restart-ignored", "keeps processing for 3 s after request_restart",
                 [](Rig& r) {
                     auto& pl = r.create(kMonoFx);
                     activate(pl);
                     EventList longer;
                     longer.param(0, 3, 1, cookieOf(pl, 3));
                     std::vector<EventList> blocks(2100);
                     blocks[0] = longer;
                     r.play(pl, blocks);
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"no-transport", "5", "transport-missing", "blocks without the transport", [](Rig& r) {
                     auto& pl = r.create(kStereoFx);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     r.audio.run([&] {
                         pl.p->start_processing(pl.p);
                         r.processHere(pl, EventList{}, 64, nullptr);
                         pl.p->stop_processing(pl.p);
                     });
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"transport-flags", "5", "transport-flags", "a transport without HAS_TIME_SIGNATURE", [](Rig& r) {
                     auto& pl = r.create(kStereoFx);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     const auto t = transport(CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE);
                     r.audio.run([&] {
                         pl.p->start_processing(pl.p);
                         r.processHere(pl, EventList{}, 64, &t);
                         pl.p->stop_processing(pl.p);
                     });
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"param-cookie-missing", "6.1", "param-cookie", "sends PARAM_VALUE without clap_param_info.cookie",
                 [](Rig& r) {
                     auto& pl = r.create(kStereoFx);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     EventList e;
                     e.param(0, 1, 0.5, nullptr);
                     r.play(pl, {e});
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"param-mod-unmodulatable", "6.1", "param-mod", "a PARAM_MOD to a parameter that is not modulatable",
                 [](Rig& r) {
                     auto& pl = r.create(kStereoFx);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     clap_event_param_mod_t mod{};
                     mod.header = {sizeof mod, 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_MOD, 0};
                     mod.param_id = 1;
                     mod.note_id = -1;
                     mod.port_index = mod.channel = mod.key = -1;
                     mod.amount = 0.1;
                     EventList e;
                     e.push(mod.header);
                     r.play(pl, {e});
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"steady-time-backwards", "5", "steady-time", "a steady_time that goes back", [](Rig& r) {
                     auto& pl = r.create(kStereoFx);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     r.play(pl, {EventList{}, EventList{}});
                     r.steady -= 100; // 28 after 64: backwards, still >= -1
                     r.play(pl, {EventList{}});
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"no-host-extensions", "14.1", "host-extensions", "a host without clap.log and clap.params",
                 [](Rig& r) { r.create(kStereoFx); }, false, Host::Offer::None});
    m.push_back({"gesture", "6.4", "gesture-unmatched", "GESTURE_END without GESTURE_BEGIN", [](Rig& r) {
                     auto& pl = r.create(kStereoFx);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     EventList e;
                     e.gesture(CLAP_EVENT_PARAM_GESTURE_END, 0, 1);
                     r.play(pl, {e});
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"flush-main-active", "10.3", "flush-main-active", "params.flush on the main thread while active",
                 [](Rig& r) {
                     auto& pl = r.create(kStereoFx);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     const auto* params = static_cast<const clap_plugin_params_t*>(pl.p->get_extension(pl.p, CLAP_EXT_PARAMS));
                     EventList e;
                     e.param(0, 1, 0.5, cookieOf(pl, 1));
                     params->flush(pl.p, e.clap(), r.out.clap());
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"tracks-good", nullptr, nullptr, "set_tracks and wanted as SPEC 3.10 asks (the track-input variant)",
                 [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     for (int i = 0; i < 2; ++i)
                     {
                         trackInput(pl)->set_tracks(pl.p, 16, 3);
                         pl.p->activate(pl.p, 44100, 1, 64);
                         r.audio.run([&] { trackInput(pl)->wanted(pl.p, 1); });
                         r.play(pl, {EventList{}});
                         pl.p->deactivate(pl.p);
                     }
                 }});
    m.push_back({"tracks-not-told", "3.10", "tracks-not-told", "no set_tracks before a second activation", [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     trackInput(pl)->set_tracks(pl.p, 16, 3);
                     for (int i = 0; i < 2; ++i)
                     {
                         pl.p->activate(pl.p, 44100, 1, 64);
                         r.audio.run([&] { trackInput(pl)->wanted(pl.p, 1); });
                         pl.p->deactivate(pl.p);
                     }
                 }});
    m.push_back({"tracks-active", "3.10", "tracks-while-active", "set_tracks on an active instance", [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     trackInput(pl)->set_tracks(pl.p, 16, 3);
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"tracks-main-input", "3.10", "wanted-port", "wanted for the main input", [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     trackInput(pl)->set_tracks(pl.p, 16, 3);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     r.audio.run([&] { trackInput(pl)->wanted(pl.p, 0); });
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"tracks-wanted-main", "10", "thread-check-audio", "wanted on the main thread", [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     trackInput(pl)->set_tracks(pl.p, 16, 3);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     trackInput(pl)->wanted(pl.p, 1);
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"transpose-good", nullptr, nullptr, "set_transpose as SPEC 4.10 asks (the transpose variant)",
                 [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     setTranspose(pl, 2);
                     for (int i = 0; i < 2; ++i)
                     {
                         pl.p->activate(pl.p, 44100, 1, 64);
                         r.audio.run([&] { setTranspose(pl, 2); });
                         r.play(pl, {EventList{}});
                         pl.p->deactivate(pl.p);
                     }
                 }});
    m.push_back({"transpose-main-active", "4.10", "transpose-main-active",
                 "set_transpose on the main thread while active (the transpose variant)", [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     setTranspose(pl, 2);
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"transpose-one-thread", nullptr, nullptr,
                 "set_transpose and process on the main thread, which clap.thread-check calls the audio thread",
                 oneThreadTranspose, false, Host::Offer::All, true});
    m.push_back({"transpose-one-thread-no-check", nullptr, nullptr,
                 "the same without clap.thread-check: process on the main thread tells", oneThreadTranspose, false,
                 Host::Offer::LogAndParams, true});
    m.push_back({"transpose-main-no-check", "4.10", "transpose-main-active",
                 "set_transpose on the main thread before process on the audio thread, without clap.thread-check",
                 [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     setTranspose(pl, 2);
                     r.play(pl, {EventList{}});
                     pl.p->deactivate(pl.p);
                 },
                 false, Host::Offer::LogAndParams});
    m.push_back({"transpose-main-reset", "4.10", "transpose-main-active",
                 "the same after reset on the main thread, which does not make the main thread the audio thread",
                 [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     pl.p->reset(pl.p);
                     setTranspose(pl, 2);
                     r.play(pl, {EventList{}});
                     pl.p->deactivate(pl.p);
                 },
                 false, Host::Offer::LogAndParams});
    m.push_back({"transpose-main-later", "4.10", "transpose-main-active",
                 "set_transpose on the main thread after process on the audio thread, without clap.thread-check",
                 [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     r.audio.run([&] { setTranspose(pl, 2); });
                     r.play(pl, {EventList{}});
                     setTranspose(pl, 3);
                     pl.p->deactivate(pl.p);
                 },
                 false, Host::Offer::LogAndParams});
    m.push_back({"transpose-not-sent", "4.10", "transpose-not-sent",
                 "no set_transpose after a second activation (the transpose variant)", [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     r.audio.run([&] { setTranspose(pl, 2); });
                     r.play(pl, {EventList{}});
                     pl.p->deactivate(pl.p);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     r.play(pl, {EventList{}});
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"render-after-close", "9.7", "render-closed", "render after on_close", [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     const auto* scr = static_cast<const sixteen_plugin_screen_t*>(screen2(pl));
                     scr->on_open(pl.p, 640, 240);
                     std::vector<uint32_t> px(640 * 240);
                     sixteen_screen_surface_t sf{sizeof sf, SIXTEEN_SCREEN_VERSION, px.data(), 640, 240, 640, 0, 0};
                     sixteen_screen_rect_t dirty[SIXTEEN_SCREEN_MAX_DIRTY];
                     scr->render(pl.p, &sf, true, dirty, SIXTEEN_SCREEN_MAX_DIRTY);
                     scr->on_close(pl.p);
                     scr->render(pl.p, &sf, true, dirty, SIXTEEN_SCREEN_MAX_DIRTY);
                 }});
    m.push_back({"render-unrequested", "9.1", "render-unrequested", "renders again without a request (every frame)",
                 [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     const auto* scr = static_cast<const sixteen_plugin_screen_t*>(screen2(pl));
                     scr->on_open(pl.p, 640, 240);
                     std::vector<uint32_t> px(640 * 240);
                     sixteen_screen_surface_t sf{sizeof sf, SIXTEEN_SCREEN_VERSION, px.data(), 640, 240, 640, 0, 0};
                     sixteen_screen_rect_t dirty[SIXTEEN_SCREEN_MAX_DIRTY];
                     scr->render(pl.p, &sf, true, dirty, SIXTEEN_SCREEN_MAX_DIRTY);
                     scr->render(pl.p, &sf, false, dirty, SIXTEEN_SCREEN_MAX_DIRTY);
                     scr->on_close(pl.p);
                 }});
    m.push_back({"canvas-not-preferred", "9.1", "canvas-not-preferred", "opens 780x285 for a preferred 640x240",
                 [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     const auto* scr = static_cast<const sixteen_plugin_screen_t*>(screen2(pl));
                     scr->on_open(pl.p, 780, 285);
                     scr->on_close(pl.p);
                 }});
    m.push_back({"canvas-size", "9.1", "canvas-size", "opens a 800x300 canvas, past 780x285", [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     const auto* scr = static_cast<const sixteen_plugin_screen_t*>(screen2(pl));
                     scr->on_open(pl.p, 800, 300);
                     scr->on_close(pl.p);
                 }});
    m.push_back({"v1-with-v2", "9.3", "v1-with-v2", "asks for version 2, then uses version 1", [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     screen2(pl);
                     const auto* v1 = static_cast<const sixteen_plugin_screen_v1_t*>(
                         pl.p->get_extension(pl.p, SIXTEEN_EXT_SCREEN_V1));
                     v1->on_open(pl.p);
                     v1->on_close(pl.p);
                 }});
    m.push_back({"input-after-close", "9.7", "input-closed", "a touch after on_close", [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     const auto* scr = static_cast<const sixteen_plugin_screen_t*>(screen2(pl));
                     scr->on_open(pl.p, 640, 240);
                     scr->on_close(pl.p);
                     scr->touch(pl.p, SIXTEEN_TOUCH_DOWN, 10, 230);
                 }});
    m.push_back({"destroy-open", "9.7", "destroyed-open", "destroys an instance whose page is open", [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     const auto* scr = static_cast<const sixteen_plugin_screen_t*>(screen2(pl));
                     scr->on_open(pl.p, 640, 240);
                 }});
    m.push_back({"unnamed-preset", "8.1", "preset-unnamed", "loads a preset that names no plug-in, in a file of several",
                 [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     const auto* load =
                         static_cast<const clap_plugin_preset_load_t*>(pl.p->get_extension(pl.p, CLAP_EXT_PRESET_LOAD));
                     load->from_location(pl.p, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, "shared");
                 }});
    m.push_back({"touch-outside", "9.5", "touch-outside", "a touch outside the canvas", [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     const auto* scr = static_cast<const sixteen_plugin_screen_t*>(screen2(pl));
                     scr->on_open(pl.p, 640, 240);
                     scr->touch(pl.p, SIXTEEN_TOUCH_DOWN, 700, 260);
                     scr->on_close(pl.p);
                 }});
    m.push_back({"foreign-preset", "8.1", "preset-foreign", "loads a preset that names another plug-in", [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     const auto* load =
                         static_cast<const clap_plugin_preset_load_t*>(pl.p->get_extension(pl.p, CLAP_EXT_PRESET_LOAD));
                     load->from_location(pl.p, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, "foreign");
                 }});
    m.push_back({"input-not-silent", "3.4", "input-not-constant", "feeds an instrument's input with sound", [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     const auto t = transport();
                     r.audio.run([&] {
                         pl.p->start_processing(pl.p);
                         r.processHere(pl, EventList{}, 64, &t, false);
                         pl.p->stop_processing(pl.p);
                     });
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"velocity", "4.3", "velocity", "a note with velocity 1.5", [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     EventList e;
                     e.note(CLAP_EVENT_NOTE_ON, 0, 60, 1, 1.5);
                     r.play(pl, {e, chokeAll()});
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"note-id-reused", "4.4", "note-id-reused", "a second NOTE_ON with the id of a held note", [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     EventList e;
                     e.note(CLAP_EVENT_NOTE_ON, 0, 60, 7, 0.8);
                     e.note(CLAP_EVENT_NOTE_ON, 5, 64, 7, 0.8);
                     r.play(pl, {e, chokeAll()});
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"reset-after-stop", nullptr, nullptr, "stops with a note held, then reset ends it (SPEC 4.6 allows it)",
                 [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     EventList on;
                     on.note(CLAP_EVENT_NOTE_ON, 0, 60, 1, 0.8);
                     r.play(pl, {on, EventList{}});
                     r.audio.run([&] { pl.p->reset(pl.p); });
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"off-key-wildcard", nullptr, nullptr,
                 "an off for a key with port, channel and id -1 (CLAP's wildcard rules, SPEC 4.4 allows it)", [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     EventList on;
                     on.note(CLAP_EVENT_NOTE_ON, 0, 60, 1, 0.8);
                     EventList off;
                     off.note(CLAP_EVENT_NOTE_OFF, 0, 60, -1, 0, -1, -1);
                     r.play(pl, {on, off});
                     pl.p->deactivate(pl.p);
                 }});
    m.push_back({"transport-no-header", "5", "transport-header",
                 "clap_process.transport without its event header (a warning: SPEC 5 and CLAP do not ask for it)",
                 [](Rig& r) {
                     auto& pl = r.create(kStereoFx);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     auto t = transport();
                     t.header = {};
                     r.audio.run([&] {
                         pl.p->start_processing(pl.p);
                         r.processHere(pl, EventList{}, 64, &t);
                         pl.p->stop_processing(pl.p);
                     });
                     pl.p->deactivate(pl.p);
                 },
                 true});
    m.push_back({"off-unknown-id", "4.4", "off-unknown-id", "an off with a note id no note carried", [](Rig& r) {
                     auto& pl = r.create(kInstrument);
                     pl.p->activate(pl.p, 44100, 1, 64);
                     EventList e;
                     e.note(CLAP_EVENT_NOTE_OFF, 0, 60, 4242, 0);
                     r.play(pl, {e});
                     pl.p->deactivate(pl.p);
                 }});
    return m;
}
} // namespace

int main(int argc, char** argv)
{
    if (argc != 3)
    {
        std::fprintf(stderr, "usage: bad-host <sp16plugins-conformance.clap> <mode>|--list\n");
        return 2;
    }
    const auto all = modes();
    if (std::strcmp(argv[2], "--list") == 0)
    {
        for (const auto& m : all)
            std::printf("%-30s %-5s %s\n", m.name, m.section ? m.section : "-", m.what);
        return 0;
    }
    const Mode* mode = nullptr;
    for (const auto& m : all)
        if (std::strcmp(m.name, argv[2]) == 0)
            mode = &m;
    if (! mode)
    {
        std::fprintf(stderr, "unknown mode %s (--list)\n", argv[2]);
        return 2;
    }
    // A second handle of the same file keeps the library, and so its report, loaded after the rig closes its own.
    Library keep;
    std::string error;
    if (! keep.open(argv[1], error) || ! keep.reportFn())
    {
        std::fprintf(stderr, "cannot load %s: %s\n", argv[1], error.c_str());
        return 2;
    }
    {
        Rig r(argv[1], mode->offer, mode->oneThread);
        mode->run(r);
        r.destroyAll();
        if (std::strcmp(mode->name, "no-deinit") == 0)
            r.lib.abandon();
        else
            r.lib.deinit();
    }
    const auto* rep = keep.reportFn()(SP16PLUGINS_CONFORMANCE_FINAL);
    std::printf("mode %s: %s\n", mode->name, mode->what);
    bool found = false;
    for (uint32_t i = 0; i < rep->violation_count; ++i)
    {
        const auto& v = rep->violations[i];
        std::printf("  SPEC %-5s %-24s %s %s (%ux)\n", v.section, v.code, v.plugin_id, v.message, v.count);
        found = found || (! mode->warning && mode->section && std::strcmp(v.section, mode->section) == 0 &&
                          std::strcmp(v.code, mode->code) == 0);
    }
    for (uint32_t i = 0; i < rep->warning_count; ++i)
    {
        const auto& v = rep->warnings[i];
        std::printf("  warning SPEC %-5s %-24s %s %s (%ux)\n", v.section, v.code, v.plugin_id, v.message, v.count);
        found = found || (mode->warning && mode->section && std::strcmp(v.section, mode->section) == 0 &&
                          std::strcmp(v.code, mode->code) == 0);
    }
    if (! mode->section)
    {
        std::printf("%s\n", rep->violation_total == 0 ? "no violations, as expected" : "violations, but none were expected");
        return rep->violation_total == 0 ? 0 : 1;
    }
    std::printf("expected SPEC %s %s%s: %s\n", mode->section, mode->code, mode->warning ? " (a warning)" : "",
                found ? "reported" : "NOT reported");
    return found ? 0 : 1;
}
