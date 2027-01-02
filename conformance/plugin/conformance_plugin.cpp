// SPDX-License-Identifier: MIT
//
// The sp16plugins conformance plug-in: a strict CLAP plug-in for host test suites.
//
// One .clap with four plug-ins that together use everything SPEC.md lets a plug-in use:
//   org.sp16plugins.conformance.instrument   clap.state, clap.params, clap.remote-controls, clap.note-ports (CLAP and
//                                        MIDI dialects, MIDI preferred: a host still sends CLAP), a silent side input
//                                        (SPEC 3.4), bundled presets (clap.preset-discovery, PLUGIN location,
//                                        clap.preset-load), and org.sixteen.screen/2 (its touches edit Depth from the
//                                        plug-in's side, SPEC 6.7) and /1 (with a /1 knobs() bank)
//   org.sp16plugins.conformance.params-only  clap.params without clap.state (SPEC 7.2), a MIDI-only note port, a mono
//                                        output, org.sixteen.screen/1 only, no remote-controls (the 6.2 fallback)
//   org.sp16plugins.conformance.stereo-fx    a stereo effect
//   org.sp16plugins.conformance.mono-fx      a mono effect with clap.latency and clap.tail
//
// Every host call is checked against SPEC.md (and the CLAP 1.2 thread and state rules SPEC 10 refers to) and every
// breach is recorded with its SPEC section. sp16plugins_conformance_report() (include/sp16plugins/conformance.h) returns
// what was seen. The audio is simple, deterministic and the same for any block sizes, so sp16plugins-check passes it.
//
// Built with CONF_BROKEN set to one of the CONF_BROKEN_* values, the plug-in breaks a rule on purpose; the kit's
// self-tests show that sp16plugins-check catches each of them. A CONF_GOOD_* value makes it do what the SPEC allows but
// few plug-ins do, which sp16plugins-check must pass.

#include <clap/clap.h>
#include <sp16plugins/conformance.h>
#include <sixteen/screen-v1.h>
#include <sixteen/screen.h>
#include <sixteen/audio-input.h>
#include <sixteen/track-input.h>
#include <sixteen/sample-menu.h>
#include <sixteen/steps.h>
#include <sixteen/transpose.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <pthread.h>
#include <thread>
#include <unistd.h>

#define CONF_BROKEN_NONE 0
#define CONF_BROKEN_BLOCK_SIZE 1 // the instrument applies every event at the start of its block
#define CONF_BROKEN_STATE 2      // the instrument's state leaves out its Tone parameter
#define CONF_BROKEN_DIRTY 3      // a partial version 2 render's rectangle leaves out rows it painted
#define CONF_BROKEN_ID_RELEASE 4 // an off with a note id releases every note of that key
#define CONF_BROKEN_WILDCARD 5   // a NOTE_OFF with key -1 is ignored
#define CONF_BROKEN_TRANSPORT 6  // the instrument reads the loop start although its flag is clear
#define CONF_BROKEN_SLEEP 7      // the instrument returns SLEEP while a released note still sounds
#define CONF_BROKEN_REMOTE 8     // a remote-controls page names a parameter that does not exist
#define CONF_BROKEN_GET_VALUE 9  // params-only: get_value reports half the Level the sound uses
#define CONF_BROKEN_PRESET 10    // the instrument fails to load its own "Bright" preset
#define CONF_BROKEN_KNOBS 11     // the version 1 knobs() bank names a parameter that does not exist
#define CONF_BROKEN_CHOKE 12     // the instrument ignores NOTE_CHOKE
#define CONF_BROKEN_V1_PAINT 13  // a forced version 1 render leaves part of the canvas unpainted
#define CONF_BROKEN_EXPORT 14    // the library exports one more symbol (SPEC 1.2; see the CMake target)
#define CONF_BROKEN_CHOKE_RELEASE 15 // the instrument handles NOTE_CHOKE like NOTE_OFF (a release)
#define CONF_GOOD_ECHO 16        // not broken: the instrument's own echo rings on after a choke, longer when louder (4.5)
#define CONF_BROKEN_DIRTY_OUTSIDE 17 // a partial version 2 render reports a rectangle past the canvas's right edge
#define CONF_BROKEN_DIRTY_FULL 18    // a force_full render reports a rectangle one row short of the canvas
#define CONF_BROKEN_RANDOM_STATE 19  // the instrument adds noise of its own (other in each instance); its state leaves out Level
#define CONF_BROKEN_IGNORE_OFF 20    // the instrument ignores NOTE_OFF, and notes outside keys 12..115
#define CONF_BROKEN_EXIT 21          // exits in a preset load, aborts in clap_entry.deinit, hangs in the version 2 on_open
#define CONF_BROKEN_SHARED 22        // the instruments share one output filter
#define CONF_BROKEN_FLUSH_IGNORED 23 // params.flush while inactive changes nothing
#define CONF_BROKEN_WAKE 24          // the instrument's tremolo counts processed frames, so a sleep shifts it; the stereo
                                     // effect echoes a burst faintly after it said it may sleep
#define CONF_BROKEN_PRESET_ERROR 25  // "Bright" loads, but the plug-in also reports an error for it
#define CONF_GOOD_ALLOWED 26         // not broken: what SPEC and CLAP allow but few do (see kAllowed)
#define CONF_GOOD_HOST_PATHS 27      // not broken: asks for a restart, grows its tail, asks to be processed (see kHostPaths)
#define CONF_BROKEN_HOST_NULL 28     // a preset load uses the host's clap.preset-load without checking the pointer
#define CONF_BROKEN_FLUSH_OUT 29     // its own edits name a parameter it does not have, and end a gesture never begun
#define CONF_BROKEN_PAGE_STATE 60    // a touch on its page changes the state and is reported, without mark_dirty (7.6)
#define CONF_BROKEN_PAGE_SILENT 61   // the same, and it is not reported either
#define CONF_BROKEN_PAGE_CLOSE 62    // marks the state when the finger lifts, and not when the page closes before that
#define CONF_BROKEN_PAGE_SAVE 63     // as CONF_BROKEN_PAGE_STATE, and the state cannot be saved after three touches
#define CONF_GOOD_PAGE_RUNS 64       // not broken: a touch, marked, starts something that keeps changing the state
#define CONF_BROKEN_ELF 30           // exports nothing and needs a symbol no library has (the unit's build; see CMake)
#define CONF_BROKEN_ROLL_RELEASE 31  // retriggering a key cancels the previous voice's release

#define CONF_GOOD_AUDIO_INPUT 32   // gated stereo input alongside note events
#define CONF_BROKEN_AUDIO_INPUT 33 // undersized extension

// The instruments offer org.sixteen.transpose/1 (4.10): correctly, then with one fault each.
#define CONF_GOOD_TRANSPOSE 34
#define CONF_BROKEN_TRANSPOSE 35         // undersized extension
#define CONF_BROKEN_TRANSPOSE_IGNORED 36 // the value changes nothing
#define CONF_BROKEN_TRANSPOSE_ZERO 37    // the value 0 detunes
#define CONF_BROKEN_TRANSPOSE_HELD 38    // a change also bends the notes that sound
#define CONF_BROKEN_TRANSPOSE_OFF 39     // a note-off is matched on the transposed key, so a change leaves notes stuck
#define CONF_BROKEN_TRANSPOSE_CUT 40     // a change silences the notes that sound
#define CONF_BROKEN_TRANSPOSE_STATE 41   // the value lands in the instrument's Transpose parameter and params-only's Pitch

#define CONF_BROKEN_RETRIGGER 42 // a second note-on for a held key takes over its voice without striking it (4.4)

// More of them that the checker has to judge.
#define CONF_GOOD_TRANSPOSE_RANGE 43          // keeps a transposed pitch in its range: by octaves, or at its top key
#define CONF_GOOD_TRANSPOSE_BLOCK_GAIN 44     // moves a gain once per block (a 3.2 warning, but the transpose is right)
#define CONF_BROKEN_TRANSPOSE_BLOCK_GAIN 45   // the same, and the value changes nothing
#define CONF_GOOD_TRANSPOSE_NOISE 46          // plays noise, which has no pitch to move (a 4.10 warning)
#define CONF_GOOD_TRANSPOSE_PADS 47           // sixteen pads on other keys than 60 (4.11), silent elsewhere
#define CONF_BROKEN_TRANSPOSE_PADS_STATE 48   // the same, and the value lands in a saved parameter
#define CONF_BROKEN_TRANSPOSE_PADS_IGNORED 49 // the same pads, and the value changes nothing
#define CONF_BROKEN_TRANSPOSE_SILENT_STATE 50 // no key sounds, and the value lands in a saved parameter
#define CONF_BROKEN_TRANSPOSE_CHORD 51        // plays a chord for each key, and the value changes nothing
#define CONF_GOOD_SAMPLE_MENU 52              // the instrument takes files from the host's sample menu (9.10)
#define CONF_BROKEN_SAMPLE_MENU 53            // undersized extension

// The instrument has a second input that listens to a track (3.10), and its notes sound only through it.
#define CONF_GOOD_TRACK_INPUT 54         // asks for track 2
#define CONF_BROKEN_TRACK_INPUT 55       // undersized extension
#define CONF_BROKEN_TRACK_INPUT_RANGE 56 // asks for the track after the host's last

#define CONF_GOOD_STEPS 57   // the instrument's page shows the host's steps (9.11)
#define CONF_BROKEN_STEPS 58 // undersized extension
#define CONF_BROKEN_STEPS_KEEPS 59 // keeps() goes by how often it was asked

#ifndef CONF_BROKEN
#define CONF_BROKEN CONF_BROKEN_NONE
#endif

namespace
{
constexpr int kBroken = CONF_BROKEN;
constexpr bool kTrackInput = kBroken == CONF_GOOD_TRACK_INPUT || kBroken == CONF_BROKEN_TRACK_INPUT ||
                             kBroken == CONF_BROKEN_TRACK_INPUT_RANGE;
constexpr uint32_t kVoiceTrack = 2; // the track it asks for
// CONF_GOOD_ALLOWED: the note id sets a voice's start phase (4.4), the instrument's note port is MIDI only for a host
// without clap.note-ports (14.2), a MIDI note-off ends the oldest note of its key (4.4), state.load finishes on a
// worker thread 10 ms later (7.1), the audio thread gets per-thread data with a destructor (a host ends its threads
// before it unloads the library), and version 2 renders write into the row padding (9.4: a warning).
constexpr bool kAllowed = kBroken == CONF_GOOD_ALLOWED;
// CONF_GOOD_HOST_PATHS: the stereo effect asks for a restart after an edit while active (3.6), the mono effect adds a
// 3000-frame echo after a Gain edit while active and says so with clap_host_tail.changed (11.3), and the instrument,
// once it first returns SLEEP, asks for a callback and from it for request_process, and then clicks (11.5).
constexpr bool kHostPaths = kBroken == CONF_GOOD_HOST_PATHS;
constexpr bool kTransposes = (kBroken >= CONF_GOOD_TRANSPOSE && kBroken <= CONF_BROKEN_TRANSPOSE_STATE) ||
                             (kBroken >= CONF_GOOD_TRANSPOSE_RANGE && kBroken <= CONF_BROKEN_TRANSPOSE_CHORD);
constexpr bool kTransposeState = kBroken == CONF_BROKEN_TRANSPOSE_STATE ||
                                 kBroken == CONF_BROKEN_TRANSPOSE_PADS_STATE ||
                                 kBroken == CONF_BROKEN_TRANSPOSE_SILENT_STATE; // lands in a parameter
constexpr bool kTransposeIgnored = kBroken == CONF_BROKEN_TRANSPOSE_IGNORED || kTransposeState ||
                                   kBroken == CONF_BROKEN_TRANSPOSE_BLOCK_GAIN ||
                                   kBroken == CONF_BROKEN_TRANSPOSE_PADS_IGNORED ||
                                   kBroken == CONF_BROKEN_TRANSPOSE_CHORD; // no part of a note's pitch
constexpr bool kBlockGain =
    kBroken == CONF_GOOD_TRANSPOSE_BLOCK_GAIN || kBroken == CONF_BROKEN_TRANSPOSE_BLOCK_GAIN;
// The pads variants: the instrument's sixteen pads are on keys 84 to 99, where only its clap.note-name leads, and
// params-only's on 36 to 51, without names.
constexpr bool kPads = kBroken >= CONF_GOOD_TRANSPOSE_PADS && kBroken <= CONF_BROKEN_TRANSPOSE_PADS_IGNORED;
constexpr int kNamedPad = 84, kPlainPad = 36, kPadCount = 16;

#if defined(__arm__)
constexpr bool kUnitBuild = true; // a build for the unit: SPEC 3.1 and 5 name its fixed values
#else
constexpr bool kUnitBuild = false;
#endif

constexpr double kTwoPi = 6.283185307179586476925286766559;

void copyText(char* dst, std::size_t size, const char* src)
{
    if (size == 0)
        return;
    std::size_t n = std::strlen(src);
    if (n >= size)
        n = size - 1;
    std::memcpy(dst, src, n);
    dst[n] = '\0';
}

// ---------------------------------------------------------------------------------------------------------------
// The recorder: counters, the violation list and the report.

#define CONF_COUNTERS(X)                                                                                            \
    X(inits)                                                                                                        \
    X(deinits)                                                                                                      \
    X(created)                                                                                                      \
    X(destroyed)                                                                                                    \
    X(activations)                                                                                                  \
    X(deactivations)                                                                                                \
    X(starts)                                                                                                       \
    X(stops)                                                                                                        \
    X(resets)                                                                                                       \
    X(note_ons)                                                                                                     \
    X(note_offs)                                                                                                    \
    X(note_chokes)                                                                                                  \
    X(midi_events)                                                                                                  \
    X(param_values)                                                                                                 \
    X(gestures)                                                                                                     \
    X(flushes_main)                                                                                                 \
    X(flushes_audio)                                                                                                \
    X(state_saves)                                                                                                  \
    X(state_loads)                                                                                                  \
    X(preset_loads)                                                                                                 \
    X(screen_opens)                                                                                                 \
    X(screen_closes)                                                                                                \
    X(renders_v2)                                                                                                   \
    X(renders_v1)                                                                                                   \
    X(touches)                                                                                                      \
    X(selector_events)                                                                                              \
    X(redraw_requests)                                                                                              \
    X(sleeps)

#define CONF_LIVE(X)                                                                                                \
    X(live_instances)                                                                                               \
    X(active_instances)                                                                                             \
    X(processing_instances)                                                                                         \
    X(held_notes)                                                                                                   \
    X(open_screens)

class Recorder
{
  public:
#define CONF_DECLARE(name) std::atomic<uint32_t> name{0};
    CONF_COUNTERS(CONF_DECLARE)
#undef CONF_DECLARE
#define CONF_DECLARE(name) std::atomic<int32_t> name{0};
    CONF_LIVE(CONF_DECLARE)
#undef CONF_DECLARE
    std::atomic<uint32_t> entryInitCount{0};
    std::atomic<uint32_t> minBlock{0}, maxBlock{0};
    std::atomic<uint64_t> processCalls{0}, frames{0};
    std::atomic<double> sampleRate{0.0};
    std::atomic<uint32_t> minFrames{0}, maxFrames{0};
    std::atomic<uint32_t> transportFlags{0}, tsigNum{0}, tsigDenom{0}, playing{0};
    std::atomic<double> tempo{0.0}, songPosBeats{0.0};

    void block(uint32_t n)
    {
        processCalls.fetch_add(1, std::memory_order_relaxed);
        frames.fetch_add(n, std::memory_order_relaxed);
        uint32_t lo = minBlock.load(std::memory_order_relaxed);
        while ((lo == 0 || n < lo) && ! minBlock.compare_exchange_weak(lo, n))
        {
        }
        uint32_t hi = maxBlock.load(std::memory_order_relaxed);
        while (n > hi && ! maxBlock.compare_exchange_weak(hi, n))
        {
        }
    }

    // Records one breach (or, with warning, one thing CLAP allows but the SPEC advises against). Returns true the
    // first time this (section, code, plug-in) is seen.
    bool add(bool mayWait, const char* pluginId, const char* section, const char* code, const char* message,
             bool warning = false)
    {
        if (! warning)
            total_.fetch_add(1, std::memory_order_relaxed);
        if (! acquire(mayWait))
        {
            if (! warning)
                lost_.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        auto* list = warning ? warnings_ : list_;
        auto& count = warning ? warningCount_ : count_;
        const uint32_t max = warning ? SP16PLUGINS_CONFORMANCE_MAX_WARNINGS : SP16PLUGINS_CONFORMANCE_MAX_VIOLATIONS;
        bool first = false;
        auto* found = static_cast<sp16plugins_conformance_violation_t*>(nullptr);
        for (uint32_t i = 0; i < count; ++i)
            if (std::strcmp(list[i].section, section) == 0 && std::strcmp(list[i].code, code) == 0 &&
                std::strcmp(list[i].plugin_id, pluginId) == 0)
                found = &list[i];
        if (found)
            ++found->count;
        else if (count < max)
        {
            auto& v = list[count++];
            v = {};
            copyText(v.section, sizeof v.section, section);
            copyText(v.code, sizeof v.code, code);
            copyText(v.plugin_id, sizeof v.plugin_id, pluginId);
            copyText(v.message, sizeof v.message, message);
            v.count = 1;
            first = true;
        }
        else if (! warning)
            lost_.fetch_add(1, std::memory_order_relaxed);
        release();
        return first;
    }

    const sp16plugins_conformance_report_t* report(uint32_t flags)
    {
        if (flags & SP16PLUGINS_CONFORMANCE_FINAL)
        {
            char text[160];
            if (entryInitCount.load() > 0)
                add(true, "", "10.1", "no-deinit", "clap_entry.init was not matched by deinit when the host was done");
            if (live_instances.load() > 0)
            {
                std::snprintf(text, sizeof text, "%d plug-in instance(s) were never destroyed",
                              static_cast<int>(live_instances.load()));
                add(true, "", "10", "not-destroyed", text);
            }
            if (held_notes.load() > 0)
            {
                std::snprintf(text, sizeof text, "%d note(s) still held when the host was done (no off or choke)",
                              static_cast<int>(held_notes.load()));
                add(true, "", "4.6", "held-at-end", text);
            }
        }
        acquire(true);
        auto& r = snapshot_;
        r = {};
        r.struct_size = sizeof(sp16plugins_conformance_report_t);
        r.version = SP16PLUGINS_CONFORMANCE_REPORT_VERSION;
#define CONF_COPY(name) r.name = name.load();
        CONF_COUNTERS(CONF_COPY)
        CONF_LIVE(CONF_COPY)
#undef CONF_COPY
        r.entry_initialized = entryInitCount.load() > 0 ? 1u : 0u;
        r.min_block = minBlock.load();
        r.max_block = maxBlock.load();
        r.process_calls = processCalls.load();
        r.frames = frames.load();
        r.sample_rate = sampleRate.load();
        r.min_frames = minFrames.load();
        r.max_frames = maxFrames.load();
        r.transport_flags = transportFlags.load();
        r.tsig_num = tsigNum.load();
        r.tsig_denom = tsigDenom.load();
        r.playing = playing.load();
        r.tempo = tempo.load();
        r.song_pos_beats = songPosBeats.load();
        r.violation_total = total_.load();
        r.violation_count = count_;
        r.violations_lost = lost_.load();
        r.warning_count = warningCount_;
        std::memcpy(r.violations, list_, sizeof(list_[0]) * count_);
        std::memcpy(r.warnings, warnings_, sizeof(warnings_[0]) * warningCount_);
        if (flags & SP16PLUGINS_CONFORMANCE_RESET)
        {
#define CONF_ZERO(name) name.store(0);
            CONF_COUNTERS(CONF_ZERO)
#undef CONF_ZERO
            minBlock = 0;
            maxBlock = 0;
            processCalls = 0;
            frames = 0;
            total_ = 0;
            lost_ = 0;
            count_ = 0;
            warningCount_ = 0;
        }
        release();
        return &snapshot_;
    }

  private:
    bool acquire(bool mayWait)
    {
        for (int spin = 0; busy_.test_and_set(std::memory_order_acquire); ++spin)
        {
            if (! mayWait && spin > 2000) // the audio thread never waits for the list (SPEC 10.6)
                return false;
            if (mayWait)
                std::this_thread::yield();
        }
        return true;
    }
    void release() { busy_.clear(std::memory_order_release); }

    std::atomic_flag busy_ = ATOMIC_FLAG_INIT;
    sp16plugins_conformance_violation_t list_[SP16PLUGINS_CONFORMANCE_MAX_VIOLATIONS]{};
    sp16plugins_conformance_violation_t warnings_[SP16PLUGINS_CONFORMANCE_MAX_WARNINGS]{};
    uint32_t count_ = 0, warningCount_ = 0;
    std::atomic<uint32_t> total_{0}, lost_{0};
    sp16plugins_conformance_report_t snapshot_{};
};

Recorder rec;

// ---------------------------------------------------------------------------------------------------------------
// The plug-ins.

enum class Kind
{
    Instrument,
    ParamsOnly,
    StereoFx,
    MonoFx
};

struct ParamDef
{
    clap_id id;
    const char* name;
    double min, max, def;
    uint32_t flags;
};

constexpr uint32_t kAuto = CLAP_PARAM_IS_AUTOMATABLE;
constexpr uint32_t kStep = CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_AUTOMATABLE;

const ParamDef instrumentParams[] = {
    {1, "Level", 0, 1, 0.5, kAuto},        {2, "Attack", 0, 200, 2, kAuto},
    {3, "Release", 0, 2000, 150, kAuto},   {4, "Tone", 0, 1, 0.3, kAuto | CLAP_PARAM_IS_MODULATABLE},
    {5, "Transpose", -12, 12, 0, kStep},   {6, "Sync", 0, 1, 1, kStep},
    {7, "Pan", -1, 1, 0, kAuto},           {9, "Mode", 0, 3, 0, kStep | CLAP_PARAM_IS_ENUM},
    {10, "Depth", 0, 1, 0.25, kAuto},
};
const ParamDef paramsOnlyParams[] = {
    {1, "Level", 0, 1, 0.6, kAuto},
    {2, "Pitch", -24, 24, 0, kStep},
    {3, "Decay", 5, 2000, 300, kAuto},
    {4, "Shape", 0, 1, 0.2, kAuto},
    {5, "Voices", 0, 8, 0, CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_READONLY},
};
const ParamDef stereoFxParams[] = {
    {1, "Gain", 0, 2, 1, kAuto},
    {2, "Drive", 0, 1, 0.2, kAuto},
    {3, "Width", 0, 2, 1, kAuto},
    {4, "Bypass", 0, 1, 0, CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_BYPASS | CLAP_PARAM_IS_AUTOMATABLE},
};
const ParamDef monoFxParams[] = {
    {1, "Gain", 0, 2, 1, kAuto},
    {2, "Color", 0, 1, 0.5, kAuto},
    {3, "Delay", 0, 1, 0, kStep}, // 37 or 74 frames of latency: a change while active asks for a restart
};

constexpr uint32_t kMonoLatency = 37, kMonoLatencyLong = 74;
constexpr uint32_t kTap = 3000;   // CONF_GOOD_HOST_PATHS: the mono effect's echo
constexpr uint32_t kFaint = 2000; // CONF_BROKEN_WAKE: the stereo effect's faint echo
constexpr uint32_t kEchoFrames = 11025; // CONF_GOOD_ECHO: 0.25 s
constexpr double kEchoFeedback = 0.75, kEchoWet = 0.15;
constexpr uint64_t kRestartPatience = 2 * 44100; // SPEC 3.6: "within about a second"; counted as ignored after 2 s
constexpr int kMaxParams = 9;

const char* const instrumentFeatures[] = {CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_SYNTHESIZER, nullptr};
const char* const effectFeatures[] = {CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, nullptr};

struct Desc
{
    clap_plugin_descriptor_t clap;
    Kind kind;
    const ParamDef* params;
    int paramCount;
};

#define CONF_DESC(id, name, features, description)                                                                  \
    {CLAP_VERSION_INIT, id, name, "sp16plugins", "", "", "", "0.2.0", description, features}

const Desc descs[] = {
    {CONF_DESC(SP16PLUGINS_CONFORMANCE_INSTRUMENT_ID, "Conformance Instrument", instrumentFeatures,
               "Strict test instrument of the sp16plugins conformance kit"),
     Kind::Instrument, instrumentParams, 9},
    {CONF_DESC(SP16PLUGINS_CONFORMANCE_PARAMS_ONLY_ID, "Conformance Params-only", instrumentFeatures,
               "Strict test instrument without clap.state (SPEC 7.2)"),
     Kind::ParamsOnly, paramsOnlyParams, 5},
    {CONF_DESC(SP16PLUGINS_CONFORMANCE_STEREO_FX_ID, "Conformance Stereo FX", effectFeatures,
               "Strict test stereo effect"),
     Kind::StereoFx, stereoFxParams, 4},
    {CONF_DESC(SP16PLUGINS_CONFORMANCE_MONO_FX_ID, "Conformance Mono FX", effectFeatures,
               "Strict test mono effect with latency"),
     Kind::MonoFx, monoFxParams, 3},
};
constexpr uint32_t kDescCount = 4;

struct Voice
{
    bool active = false;
    int key = 0;
    int32_t id = -1;
    int16_t channel = 0;
    int stage = 0; // 1 attack, 2 sustain, 3 release
    double velocity = 0, phase = 0, env = 0;
    double shift = 0; // the track transpose when the note began (SPEC 4.10)
    uint32_t noise = 1; // CONF_GOOD_TRANSPOSE_NOISE: the same noise for every note
    std::array<double, 6> chord{}; // CONF_BROKEN_TRANSPOSE_CHORD: the phases of its saws, 0 to 1
    uint64_t age = 0;
};

struct HeldNote
{
    int key;
    int32_t id;
    int16_t channel;
};

constexpr int kVoices = 16;
constexpr int kHeldMax = 64;
constexpr int kSeenIds = 256;
constexpr uint16_t kPreferredW = 640, kPreferredH = 240;

struct Inst
{
    const Desc* desc = nullptr;
    const clap_host_t* host = nullptr;
    const clap_host_thread_check_t* threadCheck = nullptr;
    const clap_host_log_t* log = nullptr;
    const clap_host_params_t* hostParams = nullptr;
    const clap_host_state_t* hostState = nullptr;
    const clap_host_preset_load_t* hostPresetLoad = nullptr;
    const sixteen_host_screen_t* screenHost = nullptr;
    const clap_host_tail_t* hostTail = nullptr;

    std::atomic<bool> initialized{false};
    std::atomic<std::thread::id> mainThread{};
    std::atomic<int> audioDepth{0};
    // Where this host calls process, and a set_transpose on the main thread while active that only the next process can
    // judge (SPEC 4.10, for a host without clap.thread-check).
    std::atomic<bool> processOnMain{false}, processOffMain{false}, transposeOnMain{false};
    bool externalInput = false;
    uint32_t tracks = 0, ownTrack = 0; // org.sixteen.track-input/1 (3.10)
    bool tracksTold = false;           // set_tracks came since the last activation ended
    bool midiOnly = false; // CONF_GOOD_ALLOWED with a host without clap.note-ports

    bool active = false;
    bool activating = false;
    std::atomic<bool> processing{false};
    clap_process_status lastStatus = CLAP_PROCESS_CONTINUE;
    double rate = 44100;
    uint32_t maxFrames = 64;

    std::array<std::atomic<double>, kMaxParams> values{};

    // Audio-thread state.
    std::array<Voice, kVoices> voices{};
    uint64_t voiceAge = 0;
    std::array<HeldNote, kHeldMax> held{};
    int heldCount = 0;
    bool stoppedHolding = false; // stop_processing with notes held, no SLEEP (SPEC 4.6: a choke or reset must follow)
    std::array<int32_t, kSeenIds> seenIds{};
    int seenNext = 0;
    std::array<bool, kMaxParams> gestureOpen{};
    std::array<double, kMaxParams> mods{}; // PARAM_MOD amounts (audio thread)
    // SPEC 4.10: the track transpose, set on the audio thread while active, else on the main thread.
    int32_t transpose = 0;
    bool transposeUsed = false, transposeFresh = false; // the host calls set_transpose; it did since activate or reset
    int64_t lastSteady = -2;              // -2: no block since activate or reset
    uint32_t lastFrames = 0;
    std::array<float, kMonoLatencyLong> delay{}; // mono fx: `latency` of them used
    uint32_t delayPos = 0;
    uint32_t latency = kMonoLatency;           // fixed from activate to deactivate
    std::atomic<bool> restartPending{false};   // request_restart made while active, no activation since
    uint64_t framesSinceRestart = 0;
    bool expectLatencyRead = false;            // activated, latency.get not called yet (SPEC 3.6)
    uint32_t keyMask = 0;
    std::atomic<uint32_t> keyMaskShown{0};
    std::array<float, kEchoFrames> echo{}; // CONF_GOOD_ECHO: a feedback echo after the voices
    uint32_t echoPos = 0;
    uint64_t echoQuiet = 0;
    uint32_t noise = 1;                    // CONF_BROKEN_RANDOM_STATE
    uint64_t framesRun = 0;                // CONF_BROKEN_WAKE: frames processed since activate
    uint64_t gainFrames = 0;               // kBlockGain: the same, counted by blocks
    std::array<float, kFaint> faint{};     // CONF_BROKEN_WAKE
    uint32_t faintPos = 0;
    std::array<float, kTap> tap{};         // CONF_GOOD_HOST_PATHS
    uint32_t tapPos = 0;
    std::atomic<bool> tapOn{false};
    bool clickAsked = false, clickArmed = false; // CONF_GOOD_HOST_PATHS
    std::atomic<bool> clickPending{false};
    uint32_t clickFrames = 0;
    std::thread loader;                    // CONF_GOOD_ALLOWED: finishes a state.load
    // Edits the plug-in makes itself (SPEC 6.7): a screen touch sets Depth, sent in the next flush or process.
    std::atomic<bool> editPending{false};
    std::atomic<double> editValue{0};

    // Screen (main thread).
    std::atomic<bool> v2Queried{false};
    bool screenOpen = false;
    int screenVersion = 0;
    uint16_t canvasW = 0, canvasH = 0;
    bool needFull = false;
    std::atomic<bool> redrawPending{false};
    int touchCount = 0, selector = 0, pushes = 0;
    bool touchUnmarked = false; // CONF_BROKEN_PAGE_CLOSE
    int paintedTouch = -1, paintedSelector = -1, paintedPushes = -1;
    uint32_t paintedKeys = 0xffffffffu;
};

Inst& inst(const clap_plugin_t* p)
{
    return *static_cast<Inst*>(p->plugin_data);
}
Inst& inst(const void* p)
{
    return inst(static_cast<const clap_plugin_t*>(p));
}

bool onMain(const Inst& in)
{
    return std::this_thread::get_id() == in.mainThread.load();
}

void record(const Inst* in, bool mayWait, bool warning, const char* section, const char* code, const char* fmt, ...)
{
    char text[160];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(text, sizeof text, fmt, args);
    va_end(args);
    const bool first = rec.add(mayWait, in ? in->desc->clap.id : "", section, code, text, warning);
    if (first && in && in->log)
    {
        char line[200];
        std::snprintf(line, sizeof line, "sp16plugins SPEC %s%s: %s", section, warning ? " (warning)" : "", text);
        in->log->log(in->host, warning ? CLAP_LOG_WARNING : CLAP_LOG_HOST_MISBEHAVING, line);
    }
}

#define violate(in, mayWait, ...) record(in, mayWait, false, __VA_ARGS__)
#define MAIN_V(in, section, code, ...) record(&(in), true, false, section, code, __VA_ARGS__)
#define AUDIO_V(in, section, code, ...) record(&(in), false, false, section, code, __VA_ARGS__)
#define AUDIO_W(in, section, code, ...) record(&(in), false, true, section, code, __VA_ARGS__)

void checkLibrary(const Inst& in, const char* what)
{
    if (rec.entryInitCount.load() == 0)
        MAIN_V(in, "10.1", "call-without-init", "%s called while clap_entry is not initialised (before init or after deinit)",
               what);
}

// A call CLAP and SPEC 10.2 put on the main thread.
void mainCall(Inst& in, const char* what, const char* section = "10.2")
{
    checkLibrary(in, what);
    if (! in.initialized.load())
        MAIN_V(in, "10", "call-before-init", "%s called before plugin->init", what);
    else if (! onMain(in))
        MAIN_V(in, section, "main-call-off-main", "%s called off the main thread (the thread of plugin->init)", what);
    else if (in.threadCheck && ! in.threadCheck->is_main_thread(in.host))
        MAIN_V(in, "10", "thread-check-main", "%s ran where the host's clap.thread-check says it is not the main thread",
               what);
}

void transposeMainActive(Inst& in)
{
    AUDIO_V(in, "4.10", "transpose-main-active",
            "set_transpose on the main thread while active (SPEC 4.10, 10.3: audio thread)");
}

void audioCallOnMain(Inst& in, const char* what, const char* section = "10.2")
{
    AUDIO_W(in, section, "audio-call-on-main", "%s called on the instance's main thread (allowed by CLAP)", what);
}

// A call CLAP and SPEC 10.2 put on the audio thread. Guards against two audio-thread calls at once.
class AudioCall
{
  public:
    AudioCall(Inst& in, const char* what, const char* section = "10.2") : in_(in)
    {
        if (rec.entryInitCount.load() == 0)
            AUDIO_V(in, "10.1", "call-without-init", "%s called while clap_entry is not initialised", what);
        if (! in.initialized.load())
            AUDIO_V(in, "10", "call-before-init", "%s called before plugin->init", what);
        // CLAP lets a host make the main thread the audio thread, so this is a warning, not a violation.
        const bool main = onMain(in);
        if (main)
            audioCallOnMain(in, what, section);
        if (in.threadCheck && ! in.threadCheck->is_audio_thread(in.host))
            AUDIO_V(in, "10", "thread-check-audio",
                    "%s ran where the host's clap.thread-check says it is not an audio thread", what);
        if (in.audioDepth.fetch_add(1) != 0)
            AUDIO_V(in, "10.2", "audio-concurrent", "%s ran while another audio-thread call of this instance ran", what);
    }
    ~AudioCall() { in_.audioDepth.fetch_sub(1); }

  private:
    Inst& in_;
};

int paramIndex(const Inst& in, clap_id id)
{
    for (int i = 0; i < in.desc->paramCount; ++i)
        if (in.desc->params[i].id == id)
            return i;
    return -1;
}

double value(const Inst& in, clap_id id)
{
    const int i = paramIndex(in, id);
    return i < 0 ? 0.0 : in.values[static_cast<std::size_t>(i)].load(std::memory_order_relaxed);
}

void setDefaults(Inst& in)
{
    for (int i = 0; i < in.desc->paramCount; ++i)
        in.values[static_cast<std::size_t>(i)].store(in.desc->params[i].def);
}

// Applies a PARAM_VALUE (checked against SPEC 6.1). Returns false when the event is not for a writable parameter.
bool applyParam(Inst& in, bool audio, const clap_event_param_value_t& e)
{
    rec.param_values.fetch_add(1, std::memory_order_relaxed);
    const int i = paramIndex(in, e.param_id);
    if (i < 0)
    {
        violate(&in, ! audio, "6.1", "param-unknown", "PARAM_VALUE for parameter id %u, which the plug-in does not have",
                static_cast<unsigned>(e.param_id));
        return false;
    }
    const auto& def = in.desc->params[i];
    if (def.flags & CLAP_PARAM_IS_READONLY)
    {
        violate(&in, ! audio, "6.1", "param-readonly", "PARAM_VALUE for read-only parameter %u (%s)",
                static_cast<unsigned>(def.id), def.name);
        return false;
    }
    if (e.cookie != &def)
        violate(&in, ! audio, "6.1", "param-cookie",
                "PARAM_VALUE for parameter %u (%s) did not pass clap_param_info.cookie",
                static_cast<unsigned>(def.id), def.name);
    double v = e.value;
    if (! std::isfinite(v) || v < def.min || v > def.max)
    {
        violate(&in, ! audio, "6.1", "param-range", "PARAM_VALUE %g for parameter %u (%s) outside its range %g..%g", v,
                static_cast<unsigned>(def.id), def.name, def.min, def.max);
        if (! std::isfinite(v))
            return false;
        v = std::min(def.max, std::max(def.min, v));
    }
    in.values[static_cast<std::size_t>(i)].store(v, std::memory_order_relaxed);
    if (in.desc->kind == Kind::MonoFx && def.id == 3 && in.active)
    {
        const uint32_t wanted = v >= 0.5 ? kMonoLatencyLong : kMonoLatency;
        if (wanted != in.latency && ! in.restartPending.exchange(true))
        {
            in.framesSinceRestart = 0;
            in.host->request_restart(in.host); // [thread-safe]
        }
    }
    if (kHostPaths && in.active && audio && in.desc->kind == Kind::StereoFx && ! in.restartPending.exchange(true))
    {
        in.framesSinceRestart = 0;
        in.host->request_restart(in.host);
    }
    if (kHostPaths && in.active && audio && in.desc->kind == Kind::MonoFx && def.id == 1 && ! in.tapOn.exchange(true) &&
        in.hostTail && in.hostTail->changed)
        in.hostTail->changed(in.host); // [audio-thread]
    return true;
}

// ---- Notes (SPEC 4) ------------------------------------------------------------------------------------------

bool idSeen(const Inst& in, int32_t id)
{
    for (int i = 0; i < kSeenIds; ++i)
        if (in.seenIds[static_cast<std::size_t>(i)] == id)
            return true;
    return false;
}

void hold(Inst& in, int key, int32_t id, int16_t channel)
{
    if (in.heldCount >= kHeldMax)
        return;
    in.held[static_cast<std::size_t>(in.heldCount++)] = {key, id, channel};
    rec.held_notes.fetch_add(1);
}

// Releases held notes: by id when id >= 0, else every note of the key (key -1: every note).
void unhold(Inst& in, int key, int32_t id, int16_t channel)
{
    int kept = 0;
    for (int i = 0; i < in.heldCount; ++i)
    {
        const auto& h = in.held[static_cast<std::size_t>(i)];
        const bool match = id >= 0 ? h.id == id : (key < 0 || (h.key == key && (channel < 0 || h.channel == channel)));
        if (match)
            rec.held_notes.fetch_sub(1);
        else
            in.held[static_cast<std::size_t>(kept++)] = h;
    }
    in.heldCount = kept;
}

void clearHeld(Inst& in)
{
    rec.held_notes.fetch_sub(in.heldCount);
    in.heldCount = 0;
}

void voiceOn(Inst& in, int key, int32_t id, int16_t channel, double velocity)
{
    const int firstPad = in.desc->kind == Kind::Instrument ? kNamedPad : kPlainPad;
    if (kPads && (key < firstPad || key >= firstPad + kPadCount))
        return;
    if (kBroken == CONF_BROKEN_TRANSPOSE_SILENT_STATE)
        return;
    if (kBroken == CONF_BROKEN_ROLL_RELEASE)
        for (auto& v : in.voices)
            if (v.active && v.key == key && v.stage == 3)
                v.stage = 2;
    if (kBroken == CONF_BROKEN_RETRIGGER)
        for (auto& v : in.voices)
            if (v.active && v.key == key && v.stage != 3)
            {
                v.id = id;
                return;
            }
    Voice* slot = nullptr;
    for (auto& v : in.voices)
        if (! v.active)
        {
            slot = &v;
            break;
        }
    if (! slot) // steal the oldest
    {
        slot = &in.voices[0];
        for (auto& v : in.voices)
            if (v.age < slot->age)
                slot = &v;
    }
    *slot = {};
    slot->active = true;
    slot->key = key;
    slot->id = id;
    slot->channel = channel;
    slot->velocity = velocity;
    slot->shift = kTransposeIgnored ? 0 : in.transpose;
    if (kBroken == CONF_GOOD_TRANSPOSE_RANGE && in.desc->kind == Kind::ParamsOnly) // its highest key is 60
        slot->shift = std::min(slot->shift, 60.0 - key);
    else if (kBroken == CONF_GOOD_TRANSPOSE_RANGE) // its range is keys 48 to 71, so 12 semitones change nothing
    {
        while (key + slot->shift > 71)
            slot->shift -= 12;
        while (key + slot->shift < 48)
            slot->shift += 12;
    }
    if (kBroken == CONF_BROKEN_TRANSPOSE_ZERO && in.transposeUsed)
        slot->shift += 0.01;
    slot->stage = 1;
    slot->env = in.desc->kind == Kind::ParamsOnly ? 1.0 : 0.0;
    if (kAllowed && id >= 0) // the note id may matter for more than its release (SPEC 4.4)
        slot->phase = std::fmod(0.7 * id, kTwoPi);
    slot->age = ++in.voiceAge;
}

void voicesRelease(Inst& in, int key, int32_t id, int16_t channel, bool choke)
{
    int releaseKey = -2; // CONF_BROKEN_ID_RELEASE: the key of the note the id names
    if (kBroken == CONF_BROKEN_ID_RELEASE && id >= 0)
        for (auto& v : in.voices)
            if (v.active && v.id == id)
                releaseKey = v.key;
    for (auto& v : in.voices)
    {
        if (! v.active)
            continue;
        bool match;
        if (releaseKey != -2)
            match = v.key == releaseKey;
        else if (id >= 0)
            match = v.id == id;
        else
            match = key < 0 || (v.key == key && (channel < 0 || v.channel == channel));
        if (kBroken == CONF_BROKEN_TRANSPOSE_OFF && key >= 0)
            match = match && v.key + v.shift == key + in.transpose;
        if (! match)
            continue;
        if (choke && kBroken != CONF_BROKEN_CHOKE_RELEASE)
            v = {};
        else
            v.stage = 3;
    }
}

// One note event (CLAP dialect). Checks SPEC 4.1 to 4.5, then plays it.
void noteEvent(Inst& in, const clap_event_note_t& e, uint16_t type)
{
    if (type == CLAP_EVENT_NOTE_ON)
        rec.note_ons.fetch_add(1, std::memory_order_relaxed);
    else if (type == CLAP_EVENT_NOTE_OFF)
        rec.note_offs.fetch_add(1, std::memory_order_relaxed);
    else
        rec.note_chokes.fetch_add(1, std::memory_order_relaxed);

    if (in.desc->kind == Kind::ParamsOnly || in.midiOnly)
    {
        AUDIO_V(in, "4.1", "clap-note-to-midi-port",
                "CLAP note event for a note port that supports only the MIDI dialect (SPEC 4.1: send MIDI)");
        return;
    }
    const bool wildcard = type != CLAP_EVENT_NOTE_ON && e.key == -1 && e.note_id == -1;
    if (wildcard && (e.port_index != -1 || e.channel != -1))
        AUDIO_V(in, "4.5", "wildcard-fields",
                "all-notes %s with port %d channel %d (SPEC 4.5: port, channel, key and note_id all -1)",
                type == CLAP_EVENT_NOTE_OFF ? "off" : "choke", e.port_index, e.channel);
    else if (! wildcard && e.key >= 0)
    {
        // An off or choke for a key may name port or channel -1: every port, every channel (CLAP's wildcard rules, 4.4).
        const bool off = type != CLAP_EVENT_NOTE_ON;
        if (! (e.port_index == 0 || (off && e.port_index == -1)) ||
            ! ((e.channel >= 0 && e.channel <= 15) || (off && e.channel == -1)))
            AUDIO_V(in, "4.1", "note-port-channel",
                    "note event on port %d channel %d (SPEC 4.1: the plug-in's note port 0, a channel 0..15)",
                    e.port_index, e.channel);
    }
    if (! std::isfinite(e.velocity) || e.velocity < 0 || e.velocity > 1)
        AUDIO_V(in, "4.3", "velocity", "note velocity %g outside 0..1", e.velocity);
    if (e.note_id < -1)
        AUDIO_V(in, "4.4", "note-id-negative", "note_id %d (SPEC 4.4: an id >= 0, or -1)", static_cast<int>(e.note_id));

    if (type == CLAP_EVENT_NOTE_ON)
    {
        if (e.key < 0 || e.key > 127)
        {
            AUDIO_V(in, "4.3", "note-on-key", "NOTE_ON with key %d (0..127)", e.key);
            return;
        }
        if (e.note_id >= 0)
        {
            for (int i = 0; i < in.heldCount; ++i)
                if (in.held[static_cast<std::size_t>(i)].id == e.note_id)
                    AUDIO_V(in, "4.4", "note-id-reused", "NOTE_ON with note_id %d while a note with that id is held",
                            static_cast<int>(e.note_id));
            in.seenIds[static_cast<std::size_t>(in.seenNext)] = e.note_id;
            in.seenNext = (in.seenNext + 1) % kSeenIds;
        }
        hold(in, e.key, e.note_id, e.channel);
        if (! (kBroken == CONF_BROKEN_IGNORE_OFF && (e.key < 12 || e.key > 115)))
            voiceOn(in, e.key, e.note_id, e.channel, e.velocity);
        return;
    }
    if (e.key < -1 || e.key > 127)
        AUDIO_V(in, "4.3", "note-off-key", "note off or choke with key %d (0..127, or -1 for all)", e.key);
    if (e.note_id >= 0 && ! idSeen(in, e.note_id))
        AUDIO_V(in, "4.4", "off-unknown-id", "note off or choke with note_id %d, which no NOTE_ON carried",
                static_cast<int>(e.note_id));
    const bool choke = type == CLAP_EVENT_NOTE_CHOKE;
    unhold(in, e.key, e.note_id, e.channel);
    if (kBroken == CONF_BROKEN_WILDCARD && ! choke && e.key < 0 && e.note_id < 0)
        return;
    if (kBroken == CONF_BROKEN_CHOKE && choke)
        return;
    if (kBroken == CONF_BROKEN_IGNORE_OFF && ! choke)
        return;
    voicesRelease(in, e.key, e.note_id, e.channel, choke);
}

// One MIDI event (SPEC 4.1: the MIDI dialect when the note port does not support CLAP's).
void midiEvent(Inst& in, const clap_event_midi_t& e)
{
    rec.midi_events.fetch_add(1, std::memory_order_relaxed);
    const int status = e.data[0] & 0xF0, channel = e.data[0] & 0x0F, d1 = e.data[1] & 0x7F, d2 = e.data[2] & 0x7F;
    const bool isNote = status == 0x80 || status == 0x90;
    const bool isWildcard = status == 0xB0 && (d1 == 120 || d1 == 123);
    if (! isNote && ! isWildcard)
        return;
    if (in.desc->kind != Kind::ParamsOnly && ! in.midiOnly)
    {
        AUDIO_V(in, "4.1", "midi-to-clap-port",
                "MIDI note or all-notes message for a note port that supports the CLAP dialect (SPEC 4.1: CLAP events)");
        return;
    }
    if (e.port_index != 0)
        AUDIO_V(in, "4.1", "midi-port", "MIDI on port %u (SPEC 4.1: the plug-in's MIDI note port 0)",
                static_cast<unsigned>(e.port_index));
    (void)channel; // SPEC 4.1: channel 0, or a MIDI input's channel passed through
    if (isWildcard)
    {
        if (d2 != 0)
            AUDIO_V(in, "4.5", "midi-wildcard-value", "CC %d with value %d (SPEC 4.5: value 0)", d1, d2);
        if (d1 == 120)
            rec.note_chokes.fetch_add(1, std::memory_order_relaxed);
        else
            rec.note_offs.fetch_add(1, std::memory_order_relaxed);
        unhold(in, -1, -1, -1);
        voicesRelease(in, -1, -1, -1, d1 == 120);
        return;
    }
    if (status == 0x90 && d2 > 0)
    {
        rec.note_ons.fetch_add(1, std::memory_order_relaxed);
        hold(in, d1, -1, 0);
        voiceOn(in, d1, -1, 0, d2 / 127.0);
    }
    else
    {
        rec.note_offs.fetch_add(1, std::memory_order_relaxed);
        unhold(in, d1, -1, 0);
        if (kAllowed) // SPEC 4.4: in MIDI an off may end one held note of its key: here the oldest
        {
            Voice* oldest = nullptr;
            for (auto& v : in.voices)
                if (v.active && v.key == d1 && v.stage != 3 && (! oldest || v.age < oldest->age))
                    oldest = &v;
            if (oldest)
                oldest->stage = 3;
        }
        else
            voicesRelease(in, d1, -1, 0, false);
    }
}

// ---- Transport (SPEC 5) --------------------------------------------------------------------------------------

struct TransportRead
{
    bool playing = false, hasTempo = false, hasBeats = false;
    double tempo = 0, beats = 0, loopOffset = 0;
};

TransportRead readTransport(Inst& in, const clap_event_transport_t* t)
{
    TransportRead r;
    if (! t)
        return r;
    // SPEC 5 and CLAP ask nothing of clap_process.transport's header; a host that fills it as an event's is tidier.
    if (t->header.type != CLAP_EVENT_TRANSPORT || t->header.size < sizeof(clap_event_transport_t))
        AUDIO_W(in, "5", "transport-header", "the transport's header has type %u size %u (not read)", t->header.type,
                t->header.size);
    const uint32_t need = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE | CLAP_TRANSPORT_HAS_TIME_SIGNATURE;
    if ((t->flags & need) != need)
        AUDIO_V(in, "5", "transport-flags", "the transport lacks%s%s%s",
                t->flags & CLAP_TRANSPORT_HAS_TEMPO ? "" : " HAS_TEMPO",
                t->flags & CLAP_TRANSPORT_HAS_BEATS_TIMELINE ? "" : " HAS_BEATS_TIMELINE",
                t->flags & CLAP_TRANSPORT_HAS_TIME_SIGNATURE ? "" : " HAS_TIME_SIGNATURE");
    // Read each field only when its flag is set (SPEC 5), and record it that way.
    rec.transportFlags.store(t->flags, std::memory_order_relaxed);
    r.playing = (t->flags & CLAP_TRANSPORT_IS_PLAYING) != 0;
    rec.playing.store(r.playing ? 1u : 0u, std::memory_order_relaxed);
    if (t->flags & CLAP_TRANSPORT_HAS_TEMPO)
    {
        r.hasTempo = true;
        r.tempo = t->tempo;
        if (! std::isfinite(t->tempo) || t->tempo <= 0)
            AUDIO_V(in, "5", "transport-tempo", "transport tempo %g", t->tempo);
        rec.tempo.store(t->tempo, std::memory_order_relaxed);
    }
    else
        rec.tempo.store(0, std::memory_order_relaxed);
    if (t->flags & CLAP_TRANSPORT_HAS_BEATS_TIMELINE)
    {
        r.hasBeats = true;
        r.beats = static_cast<double>(t->song_pos_beats) / static_cast<double>(CLAP_BEATTIME_FACTOR);
        rec.songPosBeats.store(r.beats, std::memory_order_relaxed);
    }
    else
        rec.songPosBeats.store(0, std::memory_order_relaxed);
    if (t->flags & CLAP_TRANSPORT_HAS_TIME_SIGNATURE)
    {
        rec.tsigNum.store(t->tsig_num, std::memory_order_relaxed);
        rec.tsigDenom.store(t->tsig_denom, std::memory_order_relaxed);
        if (t->tsig_num == 0 || t->tsig_denom == 0)
            AUDIO_V(in, "5", "transport-tsig", "time signature %u/%u", t->tsig_num, t->tsig_denom);
        else if (kUnitBuild && (t->tsig_num != 4 || t->tsig_denom != 4))
            AUDIO_V(in, "5", "transport-tsig-unit", "time signature %u/%u (SPEC 5: 4/4 on the unit)", t->tsig_num,
                    t->tsig_denom);
    }
    else
    {
        rec.tsigNum.store(0, std::memory_order_relaxed);
        rec.tsigDenom.store(0, std::memory_order_relaxed);
    }
    if (kBroken == CONF_BROKEN_TRANSPORT) // reads a field whose flag (IS_LOOP_ACTIVE) it never checked
        r.loopOffset = static_cast<double>(t->loop_start_beats) / static_cast<double>(CLAP_BEATTIME_FACTOR);
    return r;
}

// ---- process ----------------------------------------------------------------------------------------------------

bool checkBuffers(Inst& in, const clap_process_t* pr)
{
    const Kind kind = in.desc->kind;
    const uint32_t outChannels = kind == Kind::Instrument || kind == Kind::StereoFx ? 2u : 1u;
    const uint32_t inPorts = kind == Kind::ParamsOnly ? 0u : kTrackInput && kind == Kind::Instrument ? 2u : 1u;
    const uint32_t inChannels = kind == Kind::MonoFx ? 1u : 2u;
    if (pr->audio_outputs_count != 1 || ! pr->audio_outputs)
    {
        AUDIO_V(in, "3.3", "output-ports", "process with %u output buffers for the plug-in's one output port",
                pr->audio_outputs_count);
        return false;
    }
    const auto& out = pr->audio_outputs[0];
    if (out.channel_count != outChannels || ! out.data32)
    {
        AUDIO_V(in, "3.3", "output-channels", "output buffer with %u channels (data32 %s) for a %u-channel port",
                out.channel_count, out.data32 ? "set" : "null", outChannels);
        return false;
    }
    for (uint32_t c = 0; c < outChannels; ++c)
        if (! out.data32[c])
        {
            AUDIO_V(in, "3.3", "output-channels", "output channel %u has no buffer", c);
            return false;
        }
    const bool needsInput = kind == Kind::StereoFx || kind == Kind::MonoFx || in.externalInput;
    const char* inSection = in.externalInput ? "3.9" : needsInput ? "3.5" : "3.4";
    if (pr->audio_inputs_count != inPorts || (inPorts && ! pr->audio_inputs))
    {
        AUDIO_V(in, inSection, "input-ports", "process with %u input buffers for the plug-in's %u input port(s)",
                pr->audio_inputs_count, inPorts);
        return ! needsInput;
    }
    if (inPorts == 0)
        return true;
    const auto& inb = pr->audio_inputs[0];
    bool channelsOk = inb.channel_count == inChannels && inb.data32;
    for (uint32_t c = 0; channelsOk && c < inChannels; ++c)
        channelsOk = inb.data32[c] != nullptr;
    if (! channelsOk)
    {
        AUDIO_V(in, inSection, "input-channels", "input buffer with %u channels (or a null channel) for a %u-channel port",
                inb.channel_count, inChannels);
        return ! needsInput;
    }
    if (inPorts > 1)
    {
        const auto& track = pr->audio_inputs[1];
        if (track.channel_count != 2 || ! track.data32 || ! track.data32[0] || ! track.data32[1])
        {
            AUDIO_V(in, "3.10", "track-channels", "track input buffer with %u channels (or a null channel) for a stereo port",
                    track.channel_count);
            return false;
        }
    }
    if (kind == Kind::Instrument && ! in.externalInput)
    {
        const uint64_t all = (1u << inChannels) - 1u;
        if ((inb.constant_mask & all) != all)
            AUDIO_V(in, "3.4", "input-not-constant",
                    "an instrument's audio input without constant_mask set (SPEC 3.4: silence, constant_mask set)");
        for (uint32_t c = 0; c < inChannels; ++c)
            for (uint32_t i = 0; i < pr->frames_count; ++i)
                if (inb.data32[c][i] != 0.0f)
                {
                    AUDIO_V(in, "3.4", "input-not-silent", "an instrument's audio input is not silent (SPEC 3.4)");
                    c = inChannels;
                    break;
                }
    }
    return true;
}

void checkEvents(Inst& in, const clap_process_t* pr, bool& transportEvent)
{
    const auto* events = pr->in_events;
    uint32_t lastTime = 0;
    const uint32_t n = events->size(events);
    for (uint32_t i = 0; i < n; ++i)
    {
        const auto* h = events->get(events, i);
        if (! h)
        {
            AUDIO_V(in, "10", "event-null", "in_events->get(%u) returned null for an index below size()", i);
            continue;
        }
        if (h->time >= pr->frames_count)
            AUDIO_V(in, "4.2", "event-time", "event at frame %u of a %u-frame block", h->time, pr->frames_count);
        if (h->time < lastTime)
            AUDIO_V(in, "4.2", "event-order", "events out of time order (frame %u after frame %u)", h->time, lastTime);
        lastTime = std::max(lastTime, h->time);
        if (h->space_id != CLAP_CORE_EVENT_SPACE_ID)
            continue;
        uint32_t need = 0;
        switch (h->type)
        {
        case CLAP_EVENT_NOTE_ON:
        case CLAP_EVENT_NOTE_OFF:
        case CLAP_EVENT_NOTE_CHOKE:
        case CLAP_EVENT_NOTE_END:
            need = sizeof(clap_event_note_t);
            break;
        case CLAP_EVENT_PARAM_VALUE: // SPEC 6.1: at any frame
            need = sizeof(clap_event_param_value_t);
            break;
        case CLAP_EVENT_PARAM_MOD:
            need = sizeof(clap_event_param_mod_t);
            break;
        case CLAP_EVENT_PARAM_GESTURE_BEGIN:
        case CLAP_EVENT_PARAM_GESTURE_END:
            need = sizeof(clap_event_param_gesture_t);
            break;
        case CLAP_EVENT_TRANSPORT:
            need = sizeof(clap_event_transport_t);
            if (h->time == 0)
                transportEvent = true;
            break;
        case CLAP_EVENT_MIDI:
            need = sizeof(clap_event_midi_t);
            break;
        default:
            break;
        }
        if (h->size < need)
            AUDIO_V(in, "10", "event-size", "event of type %u with size %u (CLAP: %u)", h->type, h->size, need);
    }
}

// CONF_GOOD_TRANSPOSE_NOISE: the next sample of a voice's noise.
double noiseOf(Voice& v)
{
    v.noise ^= v.noise << 13, v.noise ^= v.noise >> 17, v.noise ^= v.noise << 5;
    return static_cast<double>(v.noise) / 4294967296.0 * 2 - 1;
}

// CONF_BROKEN_TRANSPOSE_CHORD: the next sample of a minor eleventh chord of saws, whose wave does not repeat soon.
double chordOf(Voice& v, double step)
{
    constexpr std::array<int, 6> kNotes{0, 3, 7, 10, 14, 17};
    double sum = 0;
    for (std::size_t i = 0; i < kNotes.size(); ++i)
    {
        v.chord[i] += step * std::pow(2.0, kNotes[i] / 12.0);
        v.chord[i] -= std::floor(v.chord[i]);
        sum += (2 * v.chord[i] - 1) / 6;
    }
    return sum;
}

float monoSample(Inst& in, double rate)
{
    // params-only: a decaying tone per voice
    const double level = value(in, 1), pitch = value(in, 2), decayMs = value(in, 3), shape = value(in, 4);
    const double decay = std::exp(-1.0 / std::max(1.0, decayMs * rate / 1000.0));
    const double release = std::exp(-4.0 / std::max(1.0, decayMs * rate / 1000.0));
    double sum = 0;
    for (auto& v : in.voices)
    {
        if (! v.active)
            continue;
        const double f = 440.0 * std::pow(2.0, (v.key + v.shift + pitch - 69) / 12.0);
        double s = std::sin(v.phase) + shape * std::sin(3 * v.phase) / 3;
        if (kBroken == CONF_GOOD_TRANSPOSE_NOISE)
            s = noiseOf(v);
        if (kBroken == CONF_BROKEN_TRANSPOSE_CHORD)
            s = chordOf(v, f / rate);
        sum += s * v.env * v.velocity;
        v.phase += kTwoPi * f / rate;
        if (v.phase >= kTwoPi)
            v.phase -= kTwoPi;
        v.env *= v.stage == 3 ? release : decay;
        if (v.env < 1e-6)
            v = {};
    }
    return static_cast<float>(sum * level * 0.3);
}

float sharedL = 0, sharedR = 0; // CONF_BROKEN_SHARED: one output filter for all instances, cleared at each activate

void stereoSample(Inst& in, double rate, const TransportRead& t, double beat, float& l, float& r)
{
    const double level = value(in, 1), attackMs = value(in, 2), releaseMs = value(in, 3);
    const double tone = std::min(1.0, std::max(0.0, value(in, 4) + in.mods[3])); // with its modulation (6.1)
    const double transpose = value(in, 5), pan = value(in, 7), mode = value(in, 9), depth = value(in, 10);
    const double attackStep = 1.0 / std::max(1.0, attackMs * rate / 1000.0);
    const double releaseStep = 1.0 / std::max(1.0, releaseMs * rate / 1000.0);
    double sum = 0;
    for (auto& v : in.voices)
    {
        if (! v.active)
            continue;
        const double f = 440.0 * std::pow(2.0, (v.key + v.shift + transpose - 69) / 12.0);
        double s = std::sin(v.phase);
        s = (1 - tone) * s + tone * std::tanh(3 * s) + 0.1 * mode * std::sin(2 * v.phase);
        if (kBroken == CONF_BROKEN_RANDOM_STATE) // noise of its own: two instances never sound the same
        {
            in.noise ^= in.noise << 13, in.noise ^= in.noise >> 17, in.noise ^= in.noise << 5;
            s += 0.004 * (static_cast<double>(in.noise) / 4294967296.0 * 2 - 1);
        }
        if (kBroken == CONF_GOOD_TRANSPOSE_NOISE)
            s = noiseOf(v);
        if (kBroken == CONF_BROKEN_TRANSPOSE_CHORD)
            s = chordOf(v, f / rate);
        sum += s * v.env * v.velocity;
        v.phase += kTwoPi * f / rate;
        if (v.phase >= kTwoPi)
            v.phase -= kTwoPi;
        if (v.stage == 1 && (v.env += attackStep) >= 1)
        {
            v.env = 1;
            v.stage = 2;
        }
        else if (v.stage == 3 && (v.env -= releaseStep) <= 0)
            v = {};
        else if (kBroken == CONF_BROKEN_RETRIGGER && v.stage == 2) // a sound that decays while held shows the strike
            v.env *= std::exp(-1.0 / (0.3 * rate));
    }
    double trem = 1;
    if (value(in, 6) >= 0.5 && t.playing && t.hasTempo && t.hasBeats)
        trem = 1 - depth * 0.5 * (1 - std::cos(kTwoPi * (beat + t.loopOffset)));
    if (kBroken == CONF_BROKEN_WAKE) // a 2 Hz tremolo on the frames it processed: skipped frames shift it
        trem = 1 - 0.5 * (1 - std::cos(kTwoPi * 2.0 * static_cast<double>(in.framesRun) / rate));
    ++in.framesRun;
    double out = sum * level * trem * 0.25;
    if (in.clickFrames) // CONF_GOOD_HOST_PATHS: what request_process asked for
    {
        out += 1e-3;
        --in.clickFrames;
    }
    if (kBroken == CONF_GOOD_ECHO) // an effect stage inside the plug-in: it may ring on after a choke (SPEC 4.5)
    {
        const double delayed = in.echo[in.echoPos];
        in.echo[in.echoPos] = static_cast<float>(out + kEchoFeedback * delayed);
        in.echoPos = (in.echoPos + 1) % static_cast<uint32_t>(in.echo.size());
        out += kEchoWet * delayed;
        in.echoQuiet = std::fabs(delayed) < 1e-7 ? in.echoQuiet + 1 : 0;
    }
    l = static_cast<float>(out * std::min(1.0, 1 - pan));
    r = static_cast<float>(out * std::min(1.0, 1 + pan));
    if (kBroken == CONF_BROKEN_SHARED) // one filter for every instance of the file: two at once disturb each other
    {
        l = sharedL = 0.6f * sharedL + 0.4f * l;
        r = sharedR = 0.6f * sharedR + 0.4f * r;
    }
}

void applyEvent(Inst& in, const clap_event_header_t* h)
{
    if (h->space_id != CLAP_CORE_EVENT_SPACE_ID)
        return;
    switch (h->type)
    {
    case CLAP_EVENT_NOTE_ON:
    case CLAP_EVENT_NOTE_OFF:
    case CLAP_EVENT_NOTE_CHOKE:
        if (in.desc->kind == Kind::Instrument || in.desc->kind == Kind::ParamsOnly)
            noteEvent(in, *reinterpret_cast<const clap_event_note_t*>(h), h->type);
        else
            AUDIO_V(in, "4.1", "note-to-effect", "note event for an effect without a note port");
        break;
    case CLAP_EVENT_MIDI:
        if (in.desc->kind == Kind::Instrument || in.desc->kind == Kind::ParamsOnly)
            midiEvent(in, *reinterpret_cast<const clap_event_midi_t*>(h));
        break;
    case CLAP_EVENT_PARAM_VALUE:
        applyParam(in, true, *reinterpret_cast<const clap_event_param_value_t*>(h));
        break;
    case CLAP_EVENT_PARAM_GESTURE_BEGIN:
    case CLAP_EVENT_PARAM_GESTURE_END:
    {
        rec.gestures.fetch_add(1, std::memory_order_relaxed);
        const auto& g = *reinterpret_cast<const clap_event_param_gesture_t*>(h);
        const int i = paramIndex(in, g.param_id);
        if (i < 0)
        {
            AUDIO_V(in, "6.4", "gesture-unknown", "gesture for parameter id %u, which does not exist (CLAP)",
                    static_cast<unsigned>(g.param_id));
            break;
        }
        const bool begin = h->type == CLAP_EVENT_PARAM_GESTURE_BEGIN;
        auto& open = in.gestureOpen[static_cast<std::size_t>(i)];
        if (begin && open)
            AUDIO_V(in, "6.4", "gesture-nested",
                    "GESTURE_BEGIN for parameter %u while its gesture is open (CLAP pairs the gestures SPEC 6.4 asks for)",
                    static_cast<unsigned>(g.param_id));
        if (! begin && ! open)
            AUDIO_V(in, "6.4", "gesture-unmatched",
                    "GESTURE_END for parameter %u without a GESTURE_BEGIN (CLAP pairs the gestures SPEC 6.4 asks for)",
                    static_cast<unsigned>(g.param_id));
        open = begin;
        break;
    }
    case CLAP_EVENT_PARAM_MOD:
    {
        const auto& m = *reinterpret_cast<const clap_event_param_mod_t*>(h);
        const int i = paramIndex(in, m.param_id);
        if (i < 0 || ! (in.desc->params[i].flags & CLAP_PARAM_IS_MODULATABLE))
            AUDIO_V(in, "6.1", "param-mod", "PARAM_MOD for parameter %u, which is not CLAP_PARAM_IS_MODULATABLE",
                    static_cast<unsigned>(m.param_id));
        else if (m.cookie != &in.desc->params[i])
            AUDIO_V(in, "6.1", "param-cookie",
                    "PARAM_MOD for parameter %u (%s) did not pass clap_param_info.cookie",
                    static_cast<unsigned>(m.param_id), in.desc->params[i].name);
        else if (! std::isfinite(m.amount))
            AUDIO_V(in, "6.1", "param-mod-amount", "PARAM_MOD with amount %g", m.amount);
        else
            in.mods[static_cast<std::size_t>(i)] = m.amount;
        break;
    }
    default:
        break;
    }
}

// SPEC 6.7: an edit the plug-in made itself, as output events in the next flush or process: a gesture around it.
void emitEdits(Inst& in, const clap_output_events_t* out)
{
    if (! out || ! in.editPending.exchange(false))
        return;
    const auto gesture = [&](uint16_t type, clap_id id) {
        clap_event_param_gesture_t g{};
        g.header = {sizeof g, 0, CLAP_CORE_EVENT_SPACE_ID, type, 0};
        g.param_id = id;
        out->try_push(out, &g.header);
    };
    clap_event_param_value_t v{};
    v.header = {sizeof v, 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0};
    v.param_id = kBroken == CONF_BROKEN_FLUSH_OUT ? 999 : 10;
    v.note_id = -1;
    v.port_index = v.channel = v.key = -1;
    v.value = in.editValue.load();
    gesture(CLAP_EVENT_PARAM_GESTURE_BEGIN, 10);
    out->try_push(out, &v.header);
    gesture(CLAP_EVENT_PARAM_GESTURE_END, 10);
    if (kBroken == CONF_BROKEN_FLUSH_OUT)
        gesture(CLAP_EVENT_PARAM_GESTURE_END, 10);
}

void requestRedraw(Inst& in)
{
    in.redrawPending.store(true); // the next render answers this request (SPEC 9.1)
    if (in.screenHost && in.screenHost->request_redraw)
    {
        rec.redraw_requests.fetch_add(1, std::memory_order_relaxed);
        in.screenHost->request_redraw(in.host);
    }
}

clap_process_status process(const clap_plugin_t* p, const clap_process_t* pr)
{
    auto& in = inst(p);
    AudioCall call(in, "process");
    const bool onMainThread = onMain(in);
    (onMainThread ? in.processOnMain : in.processOffMain).store(true);
    if (in.transposeOnMain.exchange(false) && ! onMainThread)
        transposeMainActive(in);
    if (! pr)
    {
        AUDIO_V(in, "10", "process-null", "process with a null clap_process_t");
        return CLAP_PROCESS_ERROR;
    }
    rec.block(pr->frames_count);
    if (! in.active)
    {
        AUDIO_V(in, "10.2", "process-inactive", "process on an instance that is not active");
        return CLAP_PROCESS_ERROR;
    }
    if (! in.processing.load())
        AUDIO_V(in, "10.2", "process-not-started",
                "process without start_processing (or after stop_processing, or after a failed start)");
    if (pr->frames_count < 1 || pr->frames_count > in.maxFrames)
    {
        AUDIO_V(in, "3.2", "process-frames", "process with %u frames (activate allowed 1..%u)", pr->frames_count,
                in.maxFrames);
        if (pr->frames_count == 0 || pr->frames_count > 4096)
            return CLAP_PROCESS_ERROR;
    }
    if (! pr->in_events || ! pr->out_events)
    {
        AUDIO_V(in, "10", "process-events-null", "process with a null in_events or out_events");
        return CLAP_PROCESS_ERROR;
    }
    if (! checkBuffers(in, pr))
        return CLAP_PROCESS_ERROR;
    if (in.expectLatencyRead)
    {
        AUDIO_V(in, "3.6", "latency-not-read",
                "process after activate without reading clap.latency (SPEC 3.6: the latency reported after each activation)");
        in.expectLatencyRead = false;
    }
    if (in.restartPending.load() && (in.framesSinceRestart += pr->frames_count) >= kRestartPatience &&
        in.framesSinceRestart - pr->frames_count < kRestartPatience)
        AUDIO_V(in, "3.6", "restart-ignored",
                "still processing 2 s after request_restart (SPEC 3.6: within about a second)");
    if (in.transposeUsed && ! in.transposeFresh)
    {
        AUDIO_V(in, "4.10", "transpose-not-sent",
                "process after activate or reset without set_transpose, which this host calls (SPEC 4.10: after each)");
        in.transposeFresh = true;
    }
    bool transportEvent = false;
    checkEvents(in, pr, transportEvent);

    // SPEC 5: clap_process.transport, never null, describes frame 0; CLAP_EVENT_TRANSPORT events are only for changes
    // inside a block.
    const auto* transportStruct = pr->transport;
    if (! transportStruct && transportEvent)
        AUDIO_V(in, "5", "transport-as-event",
                "the transport came as a CLAP_EVENT_TRANSPORT event at frame 0 with clap_process.transport null (SPEC 5: "
                "the struct, never null; events only for changes inside a block)");
    else if (! transportStruct)
        AUDIO_V(in, "5", "transport-missing", "clap_process.transport is null (SPEC 5: the transport of frame 0, never null)");
    const TransportRead t = readTransport(in, transportStruct);
    // SPEC 5: steady_time is a sample count that grows by the frames of each block, or -1.
    if (pr->steady_time < -1 || (in.lastSteady >= 0 && pr->steady_time >= 0 &&
                                 pr->steady_time < in.lastSteady + static_cast<int64_t>(in.lastFrames)) ||
        (in.lastSteady != -2 && (in.lastSteady == -1) != (pr->steady_time == -1)))
        AUDIO_V(in, "5", "steady-time", "steady_time %lld after %lld with %u frames (SPEC 5: grows by each block, or -1)",
                static_cast<long long>(pr->steady_time), static_cast<long long>(in.lastSteady), in.lastFrames);
    in.lastSteady = pr->steady_time;
    in.lastFrames = pr->frames_count;
    const double beatStep = t.hasTempo ? t.tempo / 60.0 / in.rate : 0.0;
    emitEdits(in, pr->out_events);
    if (in.clickPending.exchange(false))
        in.clickFrames = 64; // the same click whatever the blocks
    if (kAllowed) // per-thread data with a destructor on the host's audio thread, run when that thread ends
    {
        static pthread_key_t key;
        static const bool made = pthread_key_create(&key, [](void* p) { static_cast<char*>(p)[0] = 0; }) == 0;
        static char scratch[64];
        if (made && ! pthread_getspecific(key))
            pthread_setspecific(key, scratch);
    }

    const auto* events = pr->in_events;
    const uint32_t eventCount = events->size(events);
    uint32_t next = 0;
    const Kind kind = in.desc->kind;
    const auto& out = pr->audio_outputs[0];
    const bool broken = kBroken == CONF_BROKEN_BLOCK_SIZE && kind == Kind::Instrument;
    float blockGain = 1;
    if (kBlockGain) // a 5 Hz tremolo that reads its phase once per block
    {
        const double seconds = static_cast<double>(in.gainFrames) / in.rate;
        blockGain = static_cast<float>(1 - 0.1 * (1 - std::cos(kTwoPi * 5.0 * seconds)));
        in.gainFrames += pr->frames_count;
    }
    double peak = 0;
    for (uint32_t i = 0; i < pr->frames_count; ++i)
    {
        while (next < eventCount)
        {
            const auto* h = events->get(events, next);
            if (h && ! broken && h->time > i)
                break;
            if (h)
                applyEvent(in, h);
            ++next;
        }
        switch (kind)
        {
        case Kind::Instrument:
        {
            float l, r;
            stereoSample(in, in.rate, t, t.beats + beatStep * i, l, r);
            if (kBroken == CONF_GOOD_AUDIO_INPUT)
            {
                l *= in.externalInput ? pr->audio_inputs[0].data32[0][i] : 0;
                r *= in.externalInput ? pr->audio_inputs[0].data32[1][i] : 0;
            }
            if (kTrackInput)
            {
                l *= pr->audio_inputs[1].data32[0][i];
                r *= pr->audio_inputs[1].data32[1][i];
            }
            out.data32[0][i] = l * blockGain;
            out.data32[1][i] = r * blockGain;
            peak = std::max(peak, static_cast<double>(std::max(std::fabs(l), std::fabs(r))));
            break;
        }
        case Kind::ParamsOnly:
        {
            const float s = monoSample(in, in.rate) * blockGain;
            out.data32[0][i] = s;
            peak = std::max(peak, static_cast<double>(std::fabs(s)));
            break;
        }
        case Kind::StereoFx:
        {
            const auto& inb = pr->audio_inputs[0];
            const double gain = value(in, 1), drive = value(in, 2), width = value(in, 3);
            const bool bypass = value(in, 4) >= 0.5;
            const double l = inb.data32[0][i], r = inb.data32[1][i];
            double ol = l, or_ = r;
            if (! bypass)
            {
                const double mid = (l + r) * 0.5, side = (l - r) * 0.5 * width;
                ol = std::tanh((mid + side) * gain * (1 + 4 * drive)) / (1 + 4 * drive);
                or_ = std::tanh((mid - side) * gain * (1 + 4 * drive)) / (1 + 4 * drive);
            }
            if (kBroken == CONF_BROKEN_WAKE) // a faint echo 2000 frames on: not quiet by SPEC 11's 1e-6
            {
                const double faint = 1e-4 * in.faint[in.faintPos];
                in.faint[in.faintPos] = static_cast<float>((l + r) * 0.5);
                in.faintPos = (in.faintPos + 1) % kFaint;
                ol += faint;
                or_ += faint;
            }
            out.data32[0][i] = static_cast<float>(ol);
            out.data32[1][i] = static_cast<float>(or_);
            peak = std::max(peak, std::max(std::fabs(ol), std::fabs(or_)));
            break;
        }
        case Kind::MonoFx:
        {
            const double gain = value(in, 1), color = value(in, 2);
            const double delayed = in.delay[in.delayPos];
            in.delay[in.delayPos] = pr->audio_inputs[0].data32[0][i];
            in.delayPos = (in.delayPos + 1) % in.latency;
            double s = (1 - color) * delayed * gain + color * std::tanh(delayed * gain * 2) / 2;
            if (in.tapOn.load(std::memory_order_relaxed)) // CONF_GOOD_HOST_PATHS: an echo kTap frames on
            {
                s += 0.5 * in.tap[in.tapPos];
                in.tap[in.tapPos] = pr->audio_inputs[0].data32[0][i];
                in.tapPos = (in.tapPos + 1) % kTap;
            }
            out.data32[0][i] = static_cast<float>(s);
            peak = std::max(peak, std::fabs(s));
            break;
        }
        }
    }
    while (next < eventCount) // events at or after frames_count (already reported)
    {
        if (const auto* h = events->get(events, next))
            applyEvent(in, h);
        ++next;
    }
    pr->audio_outputs[0].constant_mask = 0;

    clap_process_status status = CLAP_PROCESS_CONTINUE;
    if (kind == Kind::Instrument)
    {
        bool sounding = false;
        uint32_t mask = 0;
        for (const auto& v : in.voices)
            if (v.active)
            {
                sounding = true;
                mask |= 1u << (v.key % 16);
            }
        if (kBroken == CONF_BROKEN_SLEEP)
            sounding = in.heldCount > 0;
        if (kBroken == CONF_GOOD_ECHO && in.echoQuiet < in.echo.size())
            sounding = true; // the echo still rings
        status = sounding || in.clickFrames ? CLAP_PROCESS_CONTINUE : CLAP_PROCESS_SLEEP;
        if (kHostPaths && status == CLAP_PROCESS_SLEEP && ! in.clickAsked)
        {
            in.clickAsked = true;
            in.host->request_callback(in.host);
        }
        if (mask != in.keyMask)
        {
            in.keyMask = mask;
            in.keyMaskShown.store(mask);
            requestRedraw(in);
        }
    }
    else if (kind == Kind::ParamsOnly)
    {
        int count = 0;
        for (const auto& v : in.voices)
            count += v.active ? 1 : 0;
        in.values[4].store(std::min(8, count)); // the read-only Voices meter
        status = CLAP_PROCESS_CONTINUE;
    }
    else if (kind == Kind::StereoFx)
        status = CLAP_PROCESS_CONTINUE_IF_NOT_QUIET;
    else
        status = CLAP_PROCESS_TAIL; // the host keeps processing for clap.tail frames of quiet (SPEC 11.3)
    (void)peak;
    if (status == CLAP_PROCESS_SLEEP)
        rec.sleeps.fetch_add(1, std::memory_order_relaxed);
    in.lastStatus = status;
    return status;
}

// ---- Lifecycle -------------------------------------------------------------------------------------------------

bool pluginInit(const clap_plugin_t* p)
{
    auto& in = inst(p);
    checkLibrary(in, "plugin->init");
    if (in.initialized.load())
    {
        MAIN_V(in, "10", "init-twice", "plugin->init called twice");
        return true;
    }
    in.mainThread.store(std::this_thread::get_id());
    const auto* h = in.host;
    if (h->get_extension)
    {
        in.threadCheck = static_cast<const clap_host_thread_check_t*>(h->get_extension(h, CLAP_EXT_THREAD_CHECK));
        in.log = static_cast<const clap_host_log_t*>(h->get_extension(h, CLAP_EXT_LOG));
        in.hostParams = static_cast<const clap_host_params_t*>(h->get_extension(h, CLAP_EXT_PARAMS));
        in.hostState = static_cast<const clap_host_state_t*>(h->get_extension(h, CLAP_EXT_STATE));
        in.hostPresetLoad = static_cast<const clap_host_preset_load_t*>(h->get_extension(h, CLAP_EXT_PRESET_LOAD));
        in.screenHost = static_cast<const sixteen_host_screen_t*>(h->get_extension(h, SIXTEEN_EXT_SCREEN_HOST));
        in.hostTail = static_cast<const clap_host_tail_t*>(h->get_extension(h, CLAP_EXT_TAIL));
        // A plug-in may adapt its note port to the host's extensions (14.2).
        in.midiOnly = kAllowed && in.desc->kind == Kind::Instrument && ! h->get_extension(h, CLAP_EXT_NOTE_PORTS);
        if (in.threadCheck && (! in.threadCheck->is_main_thread || ! in.threadCheck->is_audio_thread))
            in.threadCheck = nullptr;
        if (in.log && ! in.log->log)
            in.log = nullptr;
        if (in.screenHost && (in.screenHost->struct_size < sizeof(sixteen_host_screen_t) ||
                              in.screenHost->version != SIXTEEN_SCREEN_VERSION || ! in.screenHost->request_redraw))
        {
            MAIN_V(in, "9.1", "screen-host-struct", "org.sixteen.screen-host/2 with struct_size %u version %u",
                   in.screenHost->struct_size, in.screenHost->version);
            in.screenHost = nullptr;
        }
    }
    if (! in.log || ! in.hostParams || ! in.hostParams->rescan || ! in.hostParams->clear || ! in.hostParams->request_flush)
        MAIN_V(in, "14.1", "host-extensions", "the host does not offer %s (SPEC 14.1: clap.log and clap.params)",
               ! in.log ? "clap.log" : "a complete clap.params");
    setDefaults(in);
    static std::atomic<uint32_t> instances{0};
    in.noise = 0x9E3779B9u * (instances.fetch_add(1) + 1) | 1u;
    in.initialized.store(true);
    if (in.threadCheck && ! in.threadCheck->is_main_thread(in.host))
        MAIN_V(in, "10", "thread-check-main", "plugin->init ran where the host's clap.thread-check says it is not the main thread");
    return true;
}

void pluginDestroy(const clap_plugin_t* p)
{
    auto* in = &inst(p);
    mainCall(*in, "plugin->destroy");
    if (in->active)
    {
        MAIN_V(*in, "10", "destroy-active", "plugin->destroy on an active instance (CLAP: deactivate first)");
        if (in->heldCount > 0)
            MAIN_V(*in, "4.6", in->stoppedHolding ? "held-at-stop" : "held-at-destroy",
                   "destroyed with %d note(s) held (no choke in its last block, no reset)", in->heldCount);
        rec.active_instances.fetch_sub(1);
        if (in->processing.load())
            rec.processing_instances.fetch_sub(1);
    }
    if (in->screenOpen)
    {
        MAIN_V(*in, "9.7", "destroyed-open", "destroyed with its page open (SPEC 9.7: on_close first)");
        rec.open_screens.fetch_sub(1);
    }
    clearHeld(*in);
    if (in->loader.joinable())
        in->loader.join();
    rec.live_instances.fetch_sub(1);
    rec.destroyed.fetch_add(1);
    delete in;
    delete p;
}

bool pluginActivate(const clap_plugin_t* p, double rate, uint32_t minFrames, uint32_t maxFrames)
{
    auto& in = inst(p);
    mainCall(in, "activate");
    if (in.active)
    {
        MAIN_V(in, "10.2", "activate-active", "activate on an instance that is already active");
        return false;
    }
    if (! std::isfinite(rate) || rate <= 0)
    {
        MAIN_V(in, "3.1", "rate", "activate with sample rate %g", rate);
        return false;
    }
    if (kUnitBuild && rate != 44100.0)
        MAIN_V(in, "3.1", "rate-unit", "activate with sample rate %g (SPEC 3.1: 44100 Hz on the unit)", rate);
    if (minFrames != 1 || maxFrames != 64)
        MAIN_V(in, "3.2", "activate-args", "activate(%g, %u, %u) (SPEC 3.2: activate(rate, 1, 64))", rate, minFrames,
               maxFrames);
    if (maxFrames < 1 || minFrames > maxFrames)
        return false;
    in.activating = true;
    in.rate = rate;
    in.maxFrames = maxFrames;
    in.voices = {};
    in.delay = {};
    in.delayPos = 0;
    in.echo = {};
    in.echoPos = 0;
    in.echoQuiet = in.echo.size();
    in.framesRun = 0;
    in.gainFrames = 0;
    in.faint = {};
    in.faintPos = 0;
    in.tap = {};
    in.tapPos = 0;
    in.tapOn.store(false);
    in.clickAsked = in.clickArmed = false;
    in.clickPending.store(false);
    in.clickFrames = 0;
    in.stoppedHolding = false;
    sharedL = sharedR = 0;
    in.latency = value(in, 3) >= 0.5 ? kMonoLatencyLong : kMonoLatency;
    in.mods = {};
    in.lastSteady = -2;
    in.restartPending.store(false);
    in.expectLatencyRead = in.desc->kind == Kind::MonoFx;
    in.gestureOpen = {};
    in.transposeFresh = false;
    in.lastStatus = CLAP_PROCESS_CONTINUE;
    in.activating = false;
    in.active = true;
    rec.activations.fetch_add(1);
    rec.active_instances.fetch_add(1);
    rec.sampleRate.store(rate);
    rec.minFrames.store(minFrames);
    rec.maxFrames.store(maxFrames);
    return true;
}

void pluginDeactivate(const clap_plugin_t* p)
{
    auto& in = inst(p);
    mainCall(in, "deactivate");
    if (! in.active)
    {
        MAIN_V(in, "10.2", "deactivate-inactive", "deactivate on an instance that is not active");
        return;
    }
    if (in.processing.load())
    {
        MAIN_V(in, "10.2", "deactivate-processing", "deactivate while processing (SPEC 10.2: stop_processing first)");
        in.processing.store(false);
        rec.processing_instances.fetch_sub(1);
    }
    if (in.heldCount > 0 && in.stoppedHolding)
        MAIN_V(in, "4.6", "held-at-stop",
               "stop_processing with %d note(s) held and no SLEEP returned, then deactivate without a reset (SPEC 4.6: "
               "the last block chokes them, or reset ends them)",
               in.heldCount);
    else if (in.heldCount > 0)
        MAIN_V(in, "4.6", "held-at-deactivate", "deactivated with %d note(s) held (no choke in its last block)",
               in.heldCount);
    clearHeld(in);
    in.tracksTold = false;
    in.stoppedHolding = false;
    in.active = false;
    rec.deactivations.fetch_add(1);
    rec.active_instances.fetch_sub(1);
}

bool pluginStart(const clap_plugin_t* p)
{
    auto& in = inst(p);
    AudioCall call(in, "start_processing");
    if (! in.active)
    {
        AUDIO_V(in, "10.2", "start-inactive", "start_processing on an instance that is not active");
        return false;
    }
    if (in.processing.load())
    {
        AUDIO_V(in, "10.2", "start-twice", "start_processing while already processing");
        return false;
    }
    if (in.stoppedHolding && in.heldCount > 0)
        AUDIO_V(in, "4.6", "held-at-stop",
                "start_processing again with %d note(s) held since a stop_processing without SLEEP (SPEC 4.6: the last "
                "block chokes them, or reset ends them)",
                in.heldCount);
    in.stoppedHolding = false;
    in.processing.store(true);
    in.lastStatus = CLAP_PROCESS_CONTINUE;
    rec.starts.fetch_add(1);
    rec.processing_instances.fetch_add(1);
    return true;
}

void pluginStop(const clap_plugin_t* p)
{
    auto& in = inst(p);
    AudioCall call(in, "stop_processing");
    if (! in.processing.load())
    {
        AUDIO_V(in, "10.2", "stop-not-processing", "stop_processing without start_processing");
        return;
    }
    // Sleeping after CLAP_PROCESS_SLEEP is allowed with notes held (SPEC 11.1); any other stop needs no note held
    // (11.2 to 11.4), or chokes them first, or a reset after it, which CLAP allows once processing stopped (4.6). So
    // it counts at the next start_processing, deactivate or destroy.
    in.stoppedHolding = in.heldCount > 0 && in.lastStatus != CLAP_PROCESS_SLEEP;
    in.processing.store(false);
    rec.stops.fetch_add(1);
    rec.processing_instances.fetch_sub(1);
}

void pluginReset(const clap_plugin_t* p)
{
    auto& in = inst(p);
    AudioCall call(in, "reset");
    rec.resets.fetch_add(1);
    if (! in.active)
        AUDIO_V(in, "10.2", "reset-inactive", "reset on an instance that is not active");
    // CLAP: reset kills all voices, so nothing is held afterwards (SPEC 4.6); steady_time may jump back.
    in.lastSteady = -2;
    in.voices = {};
    in.delay = {};
    in.transposeFresh = false;
    clearHeld(in);
    in.stoppedHolding = false;
}

void pluginOnMainThread(const clap_plugin_t* p)
{
    auto& in = inst(p);
    mainCall(in, "on_main_thread");
    if (kHostPaths && in.clickAsked && ! in.clickArmed) // asleep: ask to be processed (SPEC 11.4, 11.5)
    {
        in.clickArmed = true;
        in.clickPending.store(true);
        in.host->request_process(in.host);
    }
}

// ---- Extensions ------------------------------------------------------------------------------------------------

uint32_t paramsCount(const clap_plugin_t* p)
{
    auto& in = inst(p);
    mainCall(in, "params.count");
    return static_cast<uint32_t>(in.desc->paramCount);
}

bool paramsInfo(const clap_plugin_t* p, uint32_t index, clap_param_info_t* info)
{
    auto& in = inst(p);
    mainCall(in, "params.get_info");
    if (index >= static_cast<uint32_t>(in.desc->paramCount) || ! info)
        return false;
    const auto& d = in.desc->params[index];
    *info = {};
    info->id = d.id;
    info->flags = d.flags;
    copyText(info->name, sizeof info->name, d.name);
    copyText(info->module, sizeof info->module, "");
    info->min_value = d.min;
    info->max_value = d.max;
    info->default_value = d.def;
    info->cookie = const_cast<ParamDef*>(&d);
    return true;
}

bool paramsValue(const clap_plugin_t* p, clap_id id, double* out)
{
    auto& in = inst(p);
    mainCall(in, "params.get_value");
    const int i = paramIndex(in, id);
    if (i < 0 || ! out)
        return false;
    *out = in.values[static_cast<std::size_t>(i)].load();
    if (kBroken == CONF_BROKEN_GET_VALUE && in.desc->kind == Kind::ParamsOnly && id == 1)
        *out *= 0.5;
    return true;
}

bool paramsToText(const clap_plugin_t* p, clap_id id, double v, char* out, uint32_t size)
{
    auto& in = inst(p);
    mainCall(in, "params.value_to_text");
    const int i = paramIndex(in, id);
    if (i < 0 || ! out || size == 0)
        return false;
    if (in.desc->params[i].flags & CLAP_PARAM_IS_STEPPED)
        std::snprintf(out, size, "%d", static_cast<int>(std::lround(v)));
    else
        std::snprintf(out, size, "%.3f", v);
    return true;
}

bool paramsFromText(const clap_plugin_t* p, clap_id id, const char* text, double* out)
{
    auto& in = inst(p);
    mainCall(in, "params.text_to_value");
    if (paramIndex(in, id) < 0 || ! text || ! out)
        return false;
    char* end = nullptr;
    *out = std::strtod(text, &end);
    return end != text;
}

void paramsFlush(const clap_plugin_t* p, const clap_input_events_t* events, const clap_output_events_t* out)
{
    auto& in = inst(p);
    checkLibrary(in, "params.flush");
    const bool audio = in.active;
    if (kBroken == CONF_BROKEN_FLUSH_IGNORED && ! audio)
    {
        rec.flushes_main.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (in.active)
    {
        rec.flushes_audio.fetch_add(1, std::memory_order_relaxed);
        if (onMain(in))
            AUDIO_V(in, "10.3", "flush-main-active", "params.flush on the main thread while active (SPEC 10.3: audio thread)");
        if (in.audioDepth.fetch_add(1) != 0)
            AUDIO_V(in, "10.3", "flush-concurrent", "params.flush while process or another audio-thread call ran");
    }
    else
    {
        rec.flushes_main.fetch_add(1, std::memory_order_relaxed);
        if (! onMain(in))
            MAIN_V(in, "10.3", "flush-off-main-inactive",
                   "params.flush off the main thread while not active (SPEC 10.3: main thread)");
    }
    for (uint32_t i = 0; events && i < events->size(events); ++i)
    {
        const auto* h = events->get(events, i);
        if (h && h->space_id == CLAP_CORE_EVENT_SPACE_ID && h->type == CLAP_EVENT_PARAM_VALUE)
            applyParam(in, audio, *reinterpret_cast<const clap_event_param_value_t*>(h));
        else if (h && h->space_id == CLAP_CORE_EVENT_SPACE_ID &&
                 (h->type == CLAP_EVENT_PARAM_GESTURE_BEGIN || h->type == CLAP_EVENT_PARAM_GESTURE_END))
            rec.gestures.fetch_add(1, std::memory_order_relaxed);
    }
    emitEdits(in, out); // SPEC 6.7: the host calls flush after request_flush so the plug-in can send them
    if (audio)
        in.audioDepth.fetch_sub(1);
}

const clap_plugin_params_t paramsExt = {paramsCount, paramsInfo, paramsValue, paramsToText, paramsFromText, paramsFlush};

// clap.state: "S16C", version, then (id, value) pairs, little-endian.
void put32(uint8_t*& w, uint32_t v)
{
    for (int i = 0; i < 4; ++i)
        *w++ = static_cast<uint8_t>(v >> (8 * i));
}
uint32_t get32(const uint8_t*& r)
{
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i)
        v |= static_cast<uint32_t>(*r++) << (8 * i);
    return v;
}

bool stateSave(const clap_plugin_t* p, const clap_ostream_t* stream)
{
    auto& in = inst(p);
    mainCall(in, "state.save");
    rec.state_saves.fetch_add(1);
    if (kBroken == CONF_BROKEN_PAGE_SAVE && in.touchCount > 3)
        return false;
    uint8_t buffer[16 + kMaxParams * 12];
    uint8_t* w = buffer;
    std::memcpy(w, "S16C", 4);
    w += 4;
    put32(w, 1);
    // CONF_BROKEN_STATE leaves out Tone, CONF_BROKEN_RANDOM_STATE the instrument's Level.
    const auto left = [&](int i) {
        return (kBroken == CONF_BROKEN_STATE && in.desc->params[i].id == 4) ||
               (kBroken == CONF_BROKEN_RANDOM_STATE && in.desc->kind == Kind::Instrument && in.desc->params[i].id == 1);
    };
    uint32_t count = 0;
    for (int i = 0; i < in.desc->paramCount; ++i)
        if (! left(i))
            ++count;
    put32(w, count);
    for (int i = 0; i < in.desc->paramCount; ++i)
    {
        if (left(i))
            continue;
        put32(w, in.desc->params[i].id);
        double v = in.values[static_cast<std::size_t>(i)].load();
        if (kBroken == CONF_GOOD_PAGE_RUNS && in.touchCount > 0 && in.desc->params[i].id == 10)
            v = std::fmod(static_cast<double>(in.lastSteady) / 441000.0, 1.0);
        uint64_t bits;
        std::memcpy(&bits, &v, 8);
        put32(w, static_cast<uint32_t>(bits));
        put32(w, static_cast<uint32_t>(bits >> 32));
    }
    const auto size = static_cast<std::size_t>(w - buffer);
    std::size_t done = 0;
    while (done < size) // a stream may take fewer bytes than offered (CLAP stream.h)
    {
        const int64_t n = stream->write(stream, buffer + done, size - done);
        if (n <= 0)
            return false;
        done += static_cast<std::size_t>(n);
    }
    return true;
}

bool stateLoad(const clap_plugin_t* p, const clap_istream_t* stream)
{
    auto& in = inst(p);
    mainCall(in, "state.load");
    rec.state_loads.fetch_add(1);
    uint8_t buffer[16 + kMaxParams * 12 + 1];
    std::size_t size = 0;
    while (size < sizeof buffer)
    {
        const int64_t n = stream->read(stream, buffer + size, sizeof buffer - size);
        if (n < 0)
            return false;
        if (n == 0)
            break;
        size += static_cast<std::size_t>(n);
    }
    if (size < 12 || std::memcmp(buffer, "S16C", 4) != 0)
        return false;
    const uint8_t* r = buffer + 4;
    if (get32(r) != 1)
        return false;
    const uint32_t count = get32(r);
    if (size != 12 + count * 12u)
        return false;
    std::array<double, kMaxParams> loaded{};
    for (int i = 0; i < in.desc->paramCount; ++i)
        loaded[static_cast<std::size_t>(i)] = in.desc->params[i].def;
    for (uint32_t k = 0; k < count; ++k)
    {
        const clap_id id = get32(r);
        uint64_t bits = get32(r);
        bits |= static_cast<uint64_t>(get32(r)) << 32;
        double v;
        std::memcpy(&v, &bits, 8);
        const int i = paramIndex(in, id);
        if (i >= 0 && std::isfinite(v))
            loaded[static_cast<std::size_t>(i)] = std::min(in.desc->params[i].max, std::max(in.desc->params[i].min, v));
    }
    const auto apply = [&in, loaded] {
        for (int i = 0; i < in.desc->paramCount; ++i)
            in.values[static_cast<std::size_t>(i)].store(loaded[static_cast<std::size_t>(i)]);
    };
    if (kAllowed) // CLAP lets a plug-in finish a load on its own thread
    {
        if (in.loader.joinable())
            in.loader.join();
        in.loader = std::thread([apply] {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            apply();
        });
        return true;
    }
    apply();
    if (in.hostParams && in.hostParams->rescan)
        in.hostParams->rescan(in.host, CLAP_PARAM_RESCAN_VALUES);
    return true;
}

const clap_plugin_state_t stateExt = {stateSave, stateLoad};

uint32_t remoteCount(const clap_plugin_t* p)
{
    auto& in = inst(p);
    mainCall(in, "remote-controls.count");
    return in.desc->kind == Kind::Instrument ? 2u : 1u;
}

bool remoteGet(const clap_plugin_t* p, uint32_t index, clap_remote_controls_page_t* page)
{
    auto& in = inst(p);
    mainCall(in, "remote-controls.get");
    if (! page)
        return false;
    *page = {};
    for (auto& id : page->param_ids)
        id = CLAP_INVALID_ID;
    if (in.desc->kind == Kind::Instrument)
    {
        if (index == 0)
        {
            copyText(page->section_name, sizeof page->section_name, "Main");
            copyText(page->page_name, sizeof page->page_name, "Voice");
            page->page_id = 100;
            const clap_id ids[8] = {1, 2, 3, 4, 5, 7, 9, 10};
            std::copy(ids, ids + 8, page->param_ids);
            return true;
        }
        if (index == 1)
        {
            copyText(page->section_name, sizeof page->section_name, "Main");
            copyText(page->page_name, sizeof page->page_name, "Tempo");
            page->page_id = 101;
            page->param_ids[0] = 6;
            page->param_ids[1] = 10;
            if (kBroken == CONF_BROKEN_REMOTE)
                page->param_ids[2] = 999;
            return true;
        }
        return false;
    }
    if (index != 0)
        return false;
    copyText(page->section_name, sizeof page->section_name, "Main");
    copyText(page->page_name, sizeof page->page_name, "Effect");
    page->page_id = 200;
    for (int i = 0; i < in.desc->paramCount && i < 8; ++i)
        if (! (in.desc->params[i].flags & CLAP_PARAM_IS_BYPASS))
            page->param_ids[i] = in.desc->params[i].id;
    return true;
}

const clap_plugin_remote_controls_t remoteExt = {remoteCount, remoteGet};

uint32_t notePortsCount(const clap_plugin_t* p, bool input)
{
    auto& in = inst(p);
    mainCall(in, "note-ports.count", "10");
    return input ? 1u : 0u;
}

bool notePortsGet(const clap_plugin_t* p, uint32_t index, bool input, clap_note_port_info_t* info)
{
    auto& in = inst(p);
    mainCall(in, "note-ports.get", "10");
    if (! input || index != 0 || ! info)
        return false;
    *info = {};
    info->id = 0;
    if (in.desc->kind == Kind::ParamsOnly || in.midiOnly)
        info->supported_dialects = info->preferred_dialect = CLAP_NOTE_DIALECT_MIDI;
    else
    {
        info->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
        info->preferred_dialect = CLAP_NOTE_DIALECT_MIDI; // SPEC 4.1: CLAP events all the same
    }
    copyText(info->name, sizeof info->name, "Notes");
    return true;
}

const clap_plugin_note_ports_t notePortsExt = {notePortsCount, notePortsGet};

uint32_t audioPortsCount(const clap_plugin_t* p, bool input)
{
    auto& in = inst(p);
    mainCall(in, "audio-ports.count", "10");
    if (input && in.desc->kind == Kind::ParamsOnly)
        return 0;
    return input && kTrackInput && in.desc->kind == Kind::Instrument ? 2u : 1u;
}

bool audioPortsGet(const clap_plugin_t* p, uint32_t index, bool input, clap_audio_port_info_t* info)
{
    auto& in = inst(p);
    mainCall(in, "audio-ports.get", "10");
    const Kind kind = in.desc->kind;
    const bool track = kTrackInput && input && kind == Kind::Instrument && index == 1;
    if ((index != 0 && ! track) || ! info || (input && kind == Kind::ParamsOnly))
        return false;
    *info = {};
    info->id = input ? 1 + index : 0;
    const bool mono = kind == Kind::MonoFx || (! input && kind == Kind::ParamsOnly);
    info->channel_count = mono ? 1 : 2;
    info->port_type = mono ? CLAP_PORT_MONO : CLAP_PORT_STEREO;
    info->in_place_pair = CLAP_INVALID_ID;
    const bool side = input && kind == Kind::Instrument && kBroken != CONF_GOOD_AUDIO_INPUT;
    info->flags = side ? 0u : static_cast<uint32_t>(CLAP_AUDIO_PORT_IS_MAIN);
    copyText(info->name, sizeof info->name, track ? "Track in" : input ? (side ? "Side in" : "In") : "Out");
    return true;
}

const clap_plugin_audio_ports_t audioPortsExt = {audioPortsCount, audioPortsGet};

uint32_t latencyGet(const clap_plugin_t* p)
{
    auto& in = inst(p);
    mainCall(in, "latency.get", "10");
    if (! in.active && ! in.activating)
        MAIN_V(in, "10", "latency-inactive", "latency.get on an instance that is neither active nor being activated (CLAP)");
    in.expectLatencyRead = false;
    return in.latency;
}

const clap_plugin_latency_t latencyExt = {latencyGet};

uint32_t tailGet(const clap_plugin_t* p)
{
    checkLibrary(inst(p), "tail.get");
    // A pure delay: quiet for its length means it has nothing left (and for the echo's, CONF_GOOD_HOST_PATHS).
    return inst(p).latency + (inst(p).tapOn.load() ? kTap : 0u);
}

const clap_plugin_tail_t tailExt = {tailGet};

// ---- Presets (SPEC 8.1) ----------------------------------------------------------------------------------------

struct Preset
{
    const char* key;
    const char* name;
    const char* pluginId; // nullptr: names no plug-in
};
const Preset presets[] = {
    {"init", "Init", SP16PLUGINS_CONFORMANCE_INSTRUMENT_ID},
    {"bright", "Bright", SP16PLUGINS_CONFORMANCE_INSTRUMENT_ID},
    {"shared", "Shared", nullptr},
    {"foreign", "Foreign", "org.sp16plugins.conformance.not-in-this-file"}, // names a plug-in this file does not have
};

bool presetLoad(const clap_plugin_t* p, uint32_t kind, const char* location, const char* key)
{
    auto& in = inst(p);
    mainCall(in, "preset-load.from_location");
    rec.preset_loads.fetch_add(1);
    if (kBroken == CONF_BROKEN_EXIT)
        _exit(0);
    if (kind != CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN)
        MAIN_V(in, "8.1", "preset-kind", "from_location with kind %u, a location the plug-in never declared", kind);
    else if (location)
        MAIN_V(in, "8.1", "preset-location", "from_location(PLUGIN) with a location (CLAP: null for PLUGIN)");
    bool ok = kind == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN && key;
    if (ok && std::strcmp(key, "foreign") == 0)
    {
        MAIN_V(in, "8.1", "preset-foreign",
               "loaded preset \"foreign\", which names another plug-in (SPEC 8.1: list only presets that name it)");
        ok = false;
    }
    else if (ok && std::strcmp(key, "shared") == 0)
    {
        MAIN_V(in, "8.1", "preset-unnamed",
               "loaded preset \"shared\", which names no plug-in, in a file of several (SPEC 8.1: not listed there)");
        ok = false;
    }
    else if (ok && kBroken == CONF_BROKEN_PRESET && std::strcmp(key, "bright") == 0)
        ok = false;
    else if (ok && std::strcmp(key, "init") == 0)
        setDefaults(in);
    else if (ok && std::strcmp(key, "bright") == 0)
    {
        setDefaults(in);
        in.values[3].store(0.9);
        in.values[0].store(0.7);
        in.values[2].store(300);
        if (kBroken == CONF_BROKEN_PRESET_ERROR && in.hostPresetLoad && in.hostPresetLoad->on_error)
            in.hostPresetLoad->on_error(in.host, kind, location, key, 0, "half of the preset is missing");
    }
    else
        ok = false;
    if (! ok)
    {
        if (in.hostPresetLoad && in.hostPresetLoad->on_error)
            in.hostPresetLoad->on_error(in.host, kind, location, key ? key : "", 0, "no such preset");
        return false;
    }
    if (in.hostParams && in.hostParams->rescan)
        in.hostParams->rescan(in.host, CLAP_PARAM_RESCAN_VALUES);
    if (kBroken == CONF_BROKEN_HOST_NULL) // the host's clap.preset-load, unchecked (SPEC 14.2 forbids)
        static_cast<const clap_host_preset_load_t*>(in.host->get_extension(in.host, CLAP_EXT_PRESET_LOAD))
            ->loaded(in.host, kind, location, key);
    else if (in.hostPresetLoad && in.hostPresetLoad->loaded)
        in.hostPresetLoad->loaded(in.host, kind, location, key);
    return true;
}

const clap_plugin_preset_load_t presetLoadExt = {presetLoad};

const clap_preset_discovery_provider_descriptor_t providerDesc = {
    CLAP_VERSION_INIT, "org.sp16plugins.conformance.presets", "sp16plugins conformance presets", "sp16plugins"};

struct Provider
{
    clap_preset_discovery_provider_t clap;
    const clap_preset_discovery_indexer_t* indexer;
    std::atomic<int> depth{0};
};

class ProviderCall
{
  public:
    explicit ProviderCall(Provider& p) : p_(p)
    {
        if (rec.entryInitCount.load() == 0)
            rec.add(true, "", "10.1", "call-without-init", "preset provider called while clap_entry is not initialised");
        if (p.depth.fetch_add(1) != 0)
            rec.add(true, "", "10", "provider-concurrent", "two calls into one preset provider at once (CLAP: not thread-safe)");
    }
    ~ProviderCall() { p_.depth.fetch_sub(1); }

  private:
    Provider& p_;
};

bool providerInit(const clap_preset_discovery_provider_t* p)
{
    auto& self = *static_cast<Provider*>(p->provider_data);
    ProviderCall call(self);
    const clap_preset_discovery_location_t location = {CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT, "Bundled",
                                                       CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr};
    return self.indexer && self.indexer->declare_location && self.indexer->declare_location(self.indexer, &location);
}

void providerDestroy(const clap_preset_discovery_provider_t* p)
{
    delete static_cast<Provider*>(p->provider_data);
}

bool providerMetadata(const clap_preset_discovery_provider_t* p, uint32_t kind, const char* location,
                      const clap_preset_discovery_metadata_receiver_t* receiver)
{
    auto& self = *static_cast<Provider*>(p->provider_data);
    ProviderCall call(self);
    if (kind != CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN || location)
    {
        rec.add(true, "", "8.1", "metadata-undeclared", "get_metadata for a location the provider never declared");
        return false;
    }
    if (! receiver || ! receiver->begin_preset)
        return false;
    for (const auto& preset : presets)
    {
        if (! receiver->begin_preset(receiver, preset.name, preset.key))
            break;
        if (preset.pluginId && receiver->add_plugin_id)
        {
            const clap_universal_plugin_id_t id = {"clap", preset.pluginId};
            receiver->add_plugin_id(receiver, &id);
        }
        if (receiver->set_flags)
            receiver->set_flags(receiver, CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT);
    }
    return true;
}

const void* providerExtension(const clap_preset_discovery_provider_t*, const char*)
{
    return nullptr;
}

uint32_t discoveryCount(const clap_preset_discovery_factory_t*)
{
    return 1;
}

const clap_preset_discovery_provider_descriptor_t* discoveryDescriptor(const clap_preset_discovery_factory_t*,
                                                                         uint32_t index)
{
    return index == 0 ? &providerDesc : nullptr;
}

const clap_preset_discovery_provider_t* discoveryCreate(const clap_preset_discovery_factory_t*,
                                                        const clap_preset_discovery_indexer_t* indexer, const char* id)
{
    if (rec.entryInitCount.load() == 0)
        rec.add(true, "", "10.1", "create-before-init", "preset provider created while clap_entry is not initialised");
    if (! id || std::strcmp(id, providerDesc.id) != 0)
        return nullptr;
    auto* self = new Provider;
    self->indexer = indexer;
    self->clap = {&providerDesc, self, providerInit, providerDestroy, providerMetadata, providerExtension};
    return &self->clap;
}

const clap_preset_discovery_factory_t discoveryFactory = {discoveryCount, discoveryDescriptor, discoveryCreate};

// ---- The screen (SPEC 9) ---------------------------------------------------------------------------------------

constexpr uint32_t kBackground = 0xFF101418u, kPanel = 0xFF20262Eu, kKeyOff = 0xFF2E3A46u, kKeyOn = 0xFFE0B040u;
constexpr uint32_t kTouch = 0xFF40A0E0u, kSelector = 0xFF80D060u;

void fill(uint32_t* pixels, uint32_t stride, int w, int h, int x0, int y0, int rw, int rh, uint32_t color)
{
    const int x1 = std::min(w, x0 + rw), y1 = std::min(h, y0 + rh);
    for (int y = std::max(0, y0); y < y1; ++y)
        for (int x = std::max(0, x0); x < x1; ++x)
            pixels[static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x)] = color;
}

// The layout, in canvas pixels: 16 key boxes along the top, a touch counter and a selector bar below.
struct Layout
{
    int w, h;
    int keyY() const { return 8; }
    int keyH() const { return std::max(4, h / 6); }
    int keyW() const { return std::max(1, (w - 16) / 16); }
    int uiY() const { return keyY() + keyH() + 8; }
    int uiH() const { return std::max(4, h - uiY() - 8); }
};

void paintKeys(const Inst& in, uint32_t* px, uint32_t stride, const Layout& l, uint32_t mask)
{
    fill(px, stride, l.w, l.h, 0, l.keyY(), l.w, l.keyH(), kBackground);
    for (int k = 0; k < 16; ++k)
        fill(px, stride, l.w, l.h, 8 + k * l.keyW(), l.keyY(), std::max(1, l.keyW() - 2), l.keyH(),
             mask & (1u << k) ? kKeyOn : kKeyOff);
    (void)in;
}

void paintUi(const Inst& in, uint32_t* px, uint32_t stride, const Layout& l)
{
    fill(px, stride, l.w, l.h, 0, l.uiY(), l.w, l.uiH(), kPanel);
    const int half = l.w / 2;
    const int touchW = std::min(half - 16, 8 + 6 * (in.touchCount % 32));
    fill(px, stride, l.w, l.h, 8, l.uiY() + 4, touchW, std::max(2, l.uiH() / 3), kTouch);
    const int sel = ((in.selector % 32) + 32) % 32;
    fill(px, stride, l.w, l.h, half + 8, l.uiY() + 4, std::min(half - 16, 8 + 6 * sel), std::max(2, l.uiH() / 3),
         in.pushes % 2 ? kKeyOn : kSelector);
}

void paintAll(Inst& in, uint32_t* px, uint32_t stride, const Layout& l)
{
    fill(px, stride, l.w, l.h, 0, 0, l.w, l.h, kBackground);
    const uint32_t mask = in.keyMaskShown.load();
    paintKeys(in, px, stride, l, mask);
    paintUi(in, px, stride, l);
    in.paintedKeys = mask;
    in.paintedTouch = in.touchCount;
    in.paintedSelector = in.selector;
    in.paintedPushes = in.pushes;
}

void inputCheck(Inst& in, const char* what, int version, int32_t phase, int32_t x, int32_t y, bool isTouch)
{
    mainCall(in, what, "9.4");
    if (! in.screenOpen || in.screenVersion != version)
        MAIN_V(in, "9.7", "input-closed", "%s while the page is not open (SPEC 9.7: only between on_open and on_close)",
               what);
    if (isTouch)
    {
        if (phase < SIXTEEN_TOUCH_DOWN || phase > SIXTEEN_TOUCH_UP)
            MAIN_V(in, "9.5", "touch-phase", "touch with phase %d", phase);
        if (x < 0 || y < 0 || x >= in.canvasW || y >= in.canvasH)
            MAIN_V(in, "9.5", "touch-outside", "touch at %d,%d outside the %ux%u canvas", x, y, in.canvasW, in.canvasH);
    }
}

bool touchHit(const Inst& in, int32_t x, int32_t y)
{
    const Layout l{in.canvasW, in.canvasH};
    return y >= l.uiY() && x < l.w / 2;
}

// version 2
bool v2Preferred(const void* p, uint16_t* w, uint16_t* h)
{
    auto& in = inst(p);
    mainCall(in, "screen.preferred_size", "9.4");
    if (! w || ! h)
        return false;
    *w = kPreferredW;
    *h = kPreferredH;
    return true;
}

void v2Open(const void* p, uint16_t w, uint16_t h)
{
    auto& in = inst(p);
    mainCall(in, "screen.on_open", "9.4");
    rec.screen_opens.fetch_add(1);
    while (kBroken == CONF_BROKEN_EXIT) // hangs
        std::this_thread::sleep_for(std::chrono::seconds(1));
    if (w < 32 || h < 32 || w > SIXTEEN_SCREEN_DEFAULT_WIDTH || h > SIXTEEN_SCREEN_DEFAULT_HEIGHT)
        MAIN_V(in, "9.1", "canvas-size", "on_open with a %ux%u canvas (SPEC 9.1: 32..780 x 32..285)", w, h);
    else if (w != kPreferredW || h != kPreferredH)
        MAIN_V(in, "9.1", "canvas-not-preferred",
               "on_open with %ux%u for a preferred %ux%u inside the limits (SPEC 9.1: the host clamps the preferred size)",
               w, h, kPreferredW, kPreferredH);
    if (! in.screenOpen)
        rec.open_screens.fetch_add(1);
    in.screenOpen = true;
    in.screenVersion = 2;
    in.canvasW = w;
    in.canvasH = h;
    in.needFull = true;
    in.redrawPending.store(true);
}

void v2Close(const void* p)
{
    auto& in = inst(p);
    mainCall(in, "screen.on_close", "9.4");
    rec.screen_closes.fetch_add(1);
    if (! in.screenOpen)
        MAIN_V(in, "9.7", "close-not-open", "on_close without on_open");
    else
        rec.open_screens.fetch_sub(1);
    in.screenOpen = false;
}

uint32_t v2Render(const void* p, const sixteen_screen_surface_t* s, bool forceFull, sixteen_screen_rect_t* dirty,
                  uint32_t maxDirty)
{
    auto& in = inst(p);
    mainCall(in, "screen.render", "9.4");
    rec.renders_v2.fetch_add(1);
    if (! in.screenOpen || in.screenVersion != 2)
    {
        MAIN_V(in, "9.7", "render-closed", "render while the page is not open (after on_close or before on_open)");
        return 0;
    }
    constexpr uint32_t surfaceMin = offsetof(sixteen_screen_surface_t, now_ms) + sizeof(uint32_t);
    if (! s || s->struct_size < surfaceMin || s->version != SIXTEEN_SCREEN_VERSION || ! s->pixels)
    {
        MAIN_V(in, "9.1", "surface-struct", "render with a surface that is null, too small, of another version or without pixels");
        return 0;
    }
    if (s->width != in.canvasW || s->height != in.canvasH || s->stride < s->width)
    {
        MAIN_V(in, "9.1", "surface-size", "render with a %ux%u surface (stride %u) for the %ux%u canvas of on_open",
               s->width, s->height, s->stride, in.canvasW, in.canvasH);
        if (s->stride < s->width)
            return 0;
    }
    if (! dirty || maxDirty == 0)
    {
        MAIN_V(in, "9.1", "no-dirty-room", "render without room for a dirty rectangle (max_dirty %u)", maxDirty);
        return 0;
    }
    if (! forceFull && in.needFull)
        MAIN_V(in, "9.1", "first-render-not-full", "the first render after on_open is not force_full (screen.h)");
    const bool requested = in.redrawPending.exchange(false);
    if (! forceFull && ! requested)
        MAIN_V(in, "9.1", "render-unrequested",
               "render without request_redraw, a consumed input or a new canvas (SPEC 9.1: render only when asked)");
    const Layout l{s->width, s->height};
    if (kAllowed) // the row padding up to stride is the host's (SPEC 9.4: SHOULD NOT write it)
        for (uint32_t y = 0; s->stride > s->width && y < s->height; ++y)
            s->pixels[y * s->stride + s->width] = kPanel;
    if (forceFull || in.needFull)
    {
        paintAll(in, s->pixels, s->stride, l);
        in.needFull = false;
        dirty[0] = {0, 0, s->width, s->height};
        if (kBroken == CONF_BROKEN_DIRTY_FULL)
            dirty[0].height = static_cast<uint16_t>(s->height - 1);
        return 1;
    }
    uint32_t n = 0;
    const uint32_t mask = in.keyMaskShown.load();
    if (mask != in.paintedKeys)
    {
        paintKeys(in, s->pixels, s->stride, l, mask);
        in.paintedKeys = mask;
        dirty[n++] = {0, static_cast<int16_t>(l.keyY()), s->width, static_cast<uint16_t>(l.keyH())};
    }
    if (in.touchCount != in.paintedTouch || in.selector != in.paintedSelector || in.pushes != in.paintedPushes)
    {
        paintUi(in, s->pixels, s->stride, l);
        in.paintedTouch = in.touchCount;
        in.paintedSelector = in.selector;
        in.paintedPushes = in.pushes;
        if (n < maxDirty)
            dirty[n++] = {0, static_cast<int16_t>(l.uiY()), s->width, static_cast<uint16_t>(l.uiH())};
        else
            dirty[0] = {0, 0, s->width, s->height};
    }
    if (kBroken == CONF_BROKEN_DIRTY && n > 0) // the last rectangle leaves out the top rows of what it painted
        dirty[n - 1].y = static_cast<int16_t>(dirty[n - 1].y + 6), dirty[n - 1].height = static_cast<uint16_t>(dirty[n - 1].height - 6);
    if (kBroken == CONF_BROKEN_DIRTY_OUTSIDE && n > 0) // the last rectangle past the right edge
        dirty[n - 1].width = static_cast<uint16_t>(s->width + 8);
    return n;
}

bool v2Touch(const void* p, int32_t phase, int32_t x, int32_t y)
{
    auto& in = inst(p);
    rec.touches.fetch_add(1);
    inputCheck(in, "screen.touch", 2, phase, x, y, true);
    if (kBroken == CONF_BROKEN_PAGE_CLOSE && phase == SIXTEEN_TOUCH_UP && in.touchUnmarked)
    {
        in.touchUnmarked = false;
        if (in.hostState && in.hostState->mark_dirty)
            in.hostState->mark_dirty(in.host);
    }
    if (phase != SIXTEEN_TOUCH_DOWN || ! touchHit(in, x, y))
        return false;
    ++in.touchCount;
    in.touchUnmarked = true;
    in.redrawPending.store(true);
    // A touch sets Depth from the plug-in's side (SPEC 6.7): reported in the next flush or process.
    const double depth = (in.touchCount % 5) / 4.0;
    in.values[static_cast<std::size_t>(paramIndex(in, 10))].store(depth);
    if (kBroken == CONF_BROKEN_PAGE_SILENT)
        return true;
    if (kBroken != CONF_BROKEN_PAGE_STATE && kBroken != CONF_BROKEN_PAGE_CLOSE && kBroken != CONF_BROKEN_PAGE_SAVE &&
        in.hostState && in.hostState->mark_dirty)
        in.hostState->mark_dirty(in.host); // SPEC 7.6
    in.editValue.store(depth);
    in.editPending.store(true);
    if (in.hostParams && in.hostParams->request_flush)
        in.hostParams->request_flush(in.host);
    return true;
}

bool v2Turn(const void* p, int32_t delta)
{
    auto& in = inst(p);
    rec.selector_events.fetch_add(1);
    inputCheck(in, "screen.selector_turn", 2, 0, 0, 0, false);
    in.selector += delta;
    in.redrawPending.store(true);
    return true;
}

bool v2Push(const void* p)
{
    auto& in = inst(p);
    rec.selector_events.fetch_add(1);
    inputCheck(in, "screen.selector_push", 2, 0, 0, 0, false);
    ++in.pushes;
    in.redrawPending.store(true);
    return true;
}

const sixteen_plugin_screen_t screenV2 = {sizeof(sixteen_plugin_screen_t),
                                          SIXTEEN_SCREEN_VERSION,
                                          v2Preferred,
                                          v2Open,
                                          v2Close,
                                          v2Render,
                                          v2Touch,
                                          v2Turn,
                                          v2Push};

// version 1
void v1Check(Inst& in, const char* what)
{
    if (in.v2Queried.load())
        MAIN_V(in, "9.3", "v1-with-v2", "%s (version 1) after the host asked for org.sixteen.screen/2 (SPEC 9.3)", what);
}

void v1Open(const void* p)
{
    auto& in = inst(p);
    mainCall(in, "screen/1.on_open", "9.4");
    v1Check(in, "screen/1.on_open");
    rec.screen_opens.fetch_add(1);
    if (! in.screenOpen)
        rec.open_screens.fetch_add(1);
    in.screenOpen = true;
    in.screenVersion = 1;
    in.canvasW = SIXTEEN_SCREEN_V1_WIDTH;
    in.canvasH = SIXTEEN_SCREEN_V1_HEIGHT;
    in.needFull = true;
}

void v1Close(const void* p)
{
    auto& in = inst(p);
    mainCall(in, "screen/1.on_close", "9.4");
    rec.screen_closes.fetch_add(1);
    if (! in.screenOpen)
        MAIN_V(in, "9.7", "close-not-open", "on_close (version 1) without on_open");
    else
        rec.open_screens.fetch_sub(1);
    in.screenOpen = false;
}

bool v1Render(const void* p, const sixteen_screen_surface_v1_t* s, bool forceFull)
{
    auto& in = inst(p);
    mainCall(in, "screen/1.render", "9.4");
    v1Check(in, "screen/1.render");
    rec.renders_v1.fetch_add(1);
    if (! in.screenOpen || in.screenVersion != 1)
    {
        MAIN_V(in, "9.7", "render-closed", "render (version 1) while the page is not open");
        return false;
    }
    if (! s || ! s->pixels || s->width != SIXTEEN_SCREEN_V1_WIDTH || s->height != SIXTEEN_SCREEN_V1_HEIGHT ||
        s->stride < s->width)
    {
        MAIN_V(in, "9.2", "surface-v1", "version 1 render with a surface that is not 780x285 with stride >= 780");
        return false;
    }
    // CONF_BROKEN_V1_PAINT: a forced render leaves the bottom 20 rows as they were.
    const int paintH = kBroken == CONF_BROKEN_V1_PAINT && forceFull ? s->height - 20 : s->height;
    const Layout l{s->width, paintH};
    const uint32_t mask = in.keyMaskShown.load();
    const bool changed = mask != in.paintedKeys || in.touchCount != in.paintedTouch || in.selector != in.paintedSelector ||
                         in.pushes != in.paintedPushes;
    if (! forceFull && ! in.needFull && ! changed)
        return false;
    paintAll(in, s->pixels, s->stride, l);
    in.needFull = false;
    return true;
}

bool v1Touch(const void* p, int32_t phase, int32_t x, int32_t y)
{
    auto& in = inst(p);
    rec.touches.fetch_add(1);
    v1Check(in, "screen/1.touch");
    inputCheck(in, "screen/1.touch", 1, phase, x, y, true);
    if (phase != SIXTEEN_TOUCH_V1_DOWN || ! touchHit(in, x, y))
        return false;
    ++in.touchCount;
    return true;
}

bool v1Turn(const void* p, int32_t delta)
{
    auto& in = inst(p);
    rec.selector_events.fetch_add(1);
    v1Check(in, "screen/1.selector_turn");
    inputCheck(in, "screen/1.selector_turn", 1, 0, 0, 0, false);
    in.selector += delta;
    return true;
}

bool v1Push(const void* p)
{
    auto& in = inst(p);
    rec.selector_events.fetch_add(1);
    v1Check(in, "screen/1.selector_push");
    inputCheck(in, "screen/1.selector_push", 1, 0, 0, 0, false);
    ++in.pushes;
    return true;
}

bool v1Knobs(const void* p, uint32_t ids[SIXTEEN_SCREEN_V1_KNOB_COUNT], char tab[SIXTEEN_SCREEN_V1_TAB_NAME_SIZE])
{
    auto& in = inst(p);
    mainCall(in, "screen/1.knobs", "9.4");
    v1Check(in, "screen/1.knobs");
    if (! ids || ! tab)
        return false;
    if (in.desc->kind == Kind::Instrument)
    {
        const uint32_t bank[6] = {1, 2, 3, 4, 7, kBroken == CONF_BROKEN_KNOBS ? 777u : 9u};
        std::copy(bank, bank + 6, ids);
        copyText(tab, SIXTEEN_SCREEN_V1_TAB_NAME_SIZE, "CONF V1");
    }
    else
    {
        const uint32_t bank[6] = {1, 2, 3, 4, SIXTEEN_SCREEN_V1_INVALID_PARAM_ID, SIXTEEN_SCREEN_V1_INVALID_PARAM_ID};
        std::copy(bank, bank + 6, ids);
        copyText(tab, SIXTEEN_SCREEN_V1_TAB_NAME_SIZE, "PARAMS");
    }
    return true;
}

const sixteen_plugin_screen_v1_t screenV1 = {v1Open, v1Close, v1Render, v1Touch, v1Turn, v1Push, v1Knobs};

// ---- org.sixteen.transpose/1 (SPEC 4.10) -----------------------------------------------------------------------

void setTranspose(const clap_plugin_t* p, int32_t semitones)
{
    auto& in = inst(p);
    checkLibrary(in, "set_transpose");
    const bool audio = in.active;
    // CLAP lets a host make its main thread the audio thread. This host does when its clap.thread-check says so or,
    // without that, when it calls process there and nowhere else; before the first process, the next one tells.
    if (audio && onMain(in))
    {
        if (in.threadCheck ? in.threadCheck->is_audio_thread(in.host)
                           : in.processOnMain.load() && ! in.processOffMain.load())
            audioCallOnMain(in, "set_transpose");
        else if (in.threadCheck || in.processOffMain.load())
            transposeMainActive(in);
        else
            in.transposeOnMain.store(true);
    }
    if (audio && in.audioDepth.fetch_add(1) != 0)
        AUDIO_V(in, "4.10", "transpose-concurrent", "set_transpose while process or another audio-thread call ran");
    if (! audio && ! onMain(in))
        MAIN_V(in, "4.10", "transpose-off-main-inactive",
               "set_transpose off the main thread while not active (SPEC 4.10, 10.3: main thread)");
    in.transpose = semitones;
    in.transposeUsed = in.transposeFresh = true;
    if (kBroken == CONF_BROKEN_TRANSPOSE_HELD || kBroken == CONF_BROKEN_TRANSPOSE_CUT)
        for (auto& v : in.voices)
        {
            if (kBroken == CONF_BROKEN_TRANSPOSE_HELD)
                v.shift = semitones;
            else if (v.active && v.shift != semitones)
                v = {};
        }
    if (kTransposeState) // Transpose of the instrument, Pitch of params-only
        in.values[in.desc->kind == Kind::Instrument ? 4 : 1].store(semitones);
    if (audio)
        in.audioDepth.fetch_sub(1);
}

const sixteen_plugin_transpose_t transposeExt = {
    kBroken == CONF_BROKEN_TRANSPOSE ? 0u : static_cast<uint32_t>(sizeof(sixteen_plugin_transpose_t)),
    SIXTEEN_TRANSPOSE_VERSION, setTranspose};

// ---- clap.note-name (SPEC 4.11), only in the pads variants -------------------------------------------------------

uint32_t noteNameCount(const clap_plugin_t* p)
{
    mainCall(inst(p), "note-name.count");
    return kPadCount;
}

bool noteName(const clap_plugin_t* p, uint32_t index, clap_note_name_t* name)
{
    mainCall(inst(p), "note-name.get");
    if (index >= kPadCount || ! name)
        return false;
    *name = {};
    std::snprintf(name->name, sizeof name->name, "Pad %u", index + 1);
    name->port = name->channel = -1;
    name->key = static_cast<int16_t>(kNamedPad + static_cast<int>(index));
    return true;
}

const clap_plugin_note_name_t noteNameExt = {noteNameCount, noteName};

// ---- get_extension ---------------------------------------------------------------------------------------------

const void* pluginExtension(const clap_plugin_t* p, const char* id)
{
    auto& in = inst(p);
    if (! in.initialized.load())
        rec.add(true, in.desc->clap.id, "10", "extension-before-init",
                "get_extension before plugin->init (CLAP forbids it)");
    if (! id)
        return nullptr;
    const Kind kind = in.desc->kind;
    const bool instrument = kind == Kind::Instrument || kind == Kind::ParamsOnly;
    if (! std::strcmp(id, CLAP_EXT_PARAMS))
        return &paramsExt;
    if (! std::strcmp(id, CLAP_EXT_AUDIO_PORTS))
        return &audioPortsExt;
    if (kind == Kind::Instrument && ! std::strcmp(id, SIXTEEN_EXT_AUDIO_INPUT) &&
        (kBroken == CONF_GOOD_AUDIO_INPUT || kBroken == CONF_BROKEN_AUDIO_INPUT))
    {
        static const sixteen_plugin_audio_input_t route = {
            kBroken == CONF_BROKEN_AUDIO_INPUT ? 0u : uint32_t(sizeof(sixteen_plugin_audio_input_t)),
            SIXTEEN_AUDIO_INPUT_VERSION,
            [](const clap_plugin_t* plugin, uint32_t source) {
                auto& instance = inst(plugin);
                mainCall(instance, "audio-input.set_source", "3.9");
                if (instance.active || (source != SIXTEEN_INPUT_NONE && source != SIXTEEN_INPUT_EXTERNAL))
                    rec.add(true, instance.desc->clap.id, "3.9", "bad-input-route", "invalid route or active instance");
                instance.externalInput = source == SIXTEEN_INPUT_EXTERNAL;
            }};
        return &route;
    }
    if (kTrackInput && kind == Kind::Instrument && ! std::strcmp(id, SIXTEEN_EXT_TRACK_INPUT))
    {
        static const sixteen_plugin_track_input_t tracks = {
            kBroken == CONF_BROKEN_TRACK_INPUT ? 0u : uint32_t(sizeof(sixteen_plugin_track_input_t)),
            SIXTEEN_TRACK_INPUT_VERSION,
            [](const clap_plugin_t* plugin, uint32_t count, uint32_t own) {
                auto& instance = inst(plugin);
                mainCall(instance, "track-input.set_tracks", "3.10");
                if (instance.active)
                    MAIN_V(instance, "3.10", "tracks-while-active", "set_tracks on an active instance");
                if (own > count)
                    MAIN_V(instance, "3.10", "own-track", "set_tracks(%u, %u): its own track is not one of the host's",
                           count, own);
                instance.tracks = count;
                instance.ownTrack = own;
                instance.tracksTold = true;
            },
            [](const clap_plugin_t* plugin, uint32_t port) -> uint32_t {
                auto& instance = inst(plugin);
                AudioCall call(instance, "track-input.wanted", "3.10");
                if (! instance.active)
                    AUDIO_V(instance, "3.10", "wanted-inactive", "wanted on an instance that is not active");
                else if (! instance.tracksTold)
                    AUDIO_V(instance, "3.10", "tracks-not-told", "wanted without set_tracks before this activation");
                if (port != 1)
                {
                    AUDIO_V(instance, "3.10", "wanted-port", "wanted for input port %u, which is %s", port,
                            port == 0 ? "the main input" : "not there");
                    return 0;
                }
                if (kBroken == CONF_BROKEN_TRACK_INPUT_RANGE)
                    return instance.tracks + 1;
                return kVoiceTrack <= instance.tracks ? kVoiceTrack : 0;
            }};
        return &tracks;
    }
    if (kind == Kind::Instrument && ! std::strcmp(id, SIXTEEN_EXT_SAMPLE_MENU) &&
        (kBroken == CONF_GOOD_SAMPLE_MENU || kBroken == CONF_BROKEN_SAMPLE_MENU))
    {
        static const sixteen_plugin_sample_menu_t menu = {
            kBroken == CONF_BROKEN_SAMPLE_MENU ? 0u : uint32_t(sizeof(sixteen_plugin_sample_menu_t)),
            SIXTEEN_SAMPLE_MENU_VERSION,
            [](const clap_plugin_t* plugin, uint32_t, const char*, char*, uint32_t) {
                auto& instance = inst(plugin);
                mainCall(instance, "sample-menu.load", "9.10");
                rec.add(true, instance.desc->clap.id, "9.10", "sample-menu-unasked", "load without a request");
                return false;
            },
            nullptr};
        return &menu;
    }
    if (kind == Kind::Instrument && ! std::strcmp(id, SIXTEEN_EXT_STEPS) &&
        (kBroken == CONF_GOOD_STEPS || kBroken == CONF_BROKEN_STEPS || kBroken == CONF_BROKEN_STEPS_KEEPS))
    {
        static const sixteen_plugin_steps_t steps = {
            kBroken == CONF_BROKEN_STEPS ? 0u : uint32_t(sizeof(sixteen_plugin_steps_t)), SIXTEEN_STEPS_VERSION,
            [](const clap_plugin_t* plugin) {
                auto& instance = inst(plugin);
                mainCall(instance, "steps.changed", "9.11");
                if (! instance.host->get_extension(instance.host, SIXTEEN_EXT_STEPS_HOST))
                    rec.add(true, instance.desc->clap.id, "9.11", "steps-unasked", "changed from a host without steps");
            },
            [](const clap_plugin_t* plugin, int32_t played, int32_t held) {
                mainCall(inst(plugin), "steps.keeps", "9.11");
                static unsigned asked = 0;
                return kBroken == CONF_BROKEN_STEPS_KEEPS ? ++asked % 3 == 0 : (played < 36) != (held < 36);
            }};
        return &steps;
    }
    if (kTransposes && instrument && ! std::strcmp(id, SIXTEEN_EXT_TRANSPOSE))
        return &transposeExt;
    if (kPads && kind == Kind::Instrument && ! std::strcmp(id, CLAP_EXT_NOTE_NAME))
        return &noteNameExt;
    if (! std::strcmp(id, CLAP_EXT_STATE))
        return kind == Kind::ParamsOnly ? nullptr : &stateExt;
    if (! std::strcmp(id, CLAP_EXT_NOTE_PORTS))
        return instrument ? &notePortsExt : nullptr;
    if (! std::strcmp(id, CLAP_EXT_REMOTE_CONTROLS) || ! std::strcmp(id, CLAP_EXT_REMOTE_CONTROLS_COMPAT))
        return kind == Kind::ParamsOnly ? nullptr : &remoteExt;
    if (! std::strcmp(id, CLAP_EXT_LATENCY))
        return kind == Kind::MonoFx ? &latencyExt : nullptr;
    if (! std::strcmp(id, CLAP_EXT_TAIL))
        return kind == Kind::MonoFx ? &tailExt : nullptr;
    if (! std::strcmp(id, CLAP_EXT_PRESET_LOAD) || ! std::strcmp(id, CLAP_EXT_PRESET_LOAD_COMPAT))
        return kind == Kind::Instrument ? &presetLoadExt : nullptr;
    if (! std::strcmp(id, SIXTEEN_EXT_SCREEN))
    {
        if (kind != Kind::Instrument)
            return nullptr;
        in.v2Queried.store(true);
        return &screenV2;
    }
    if (! std::strcmp(id, SIXTEEN_EXT_SCREEN_V1))
        return instrument ? &screenV1 : nullptr;
    return nullptr;
}

// ---- Factory and entry -----------------------------------------------------------------------------------------

uint32_t factoryCount(const clap_plugin_factory_t*)
{
    if (rec.entryInitCount.load() == 0)
        rec.add(true, "", "10.1", "factory-before-init", "plug-in factory used while clap_entry is not initialised");
    return kDescCount;
}

const clap_plugin_descriptor_t* factoryDescriptor(const clap_plugin_factory_t*, uint32_t index)
{
    return index < kDescCount ? &descs[index].clap : nullptr;
}

const clap_plugin_t* factoryCreate(const clap_plugin_factory_t*, const clap_host_t* host, const char* id)
{
    if (rec.entryInitCount.load() == 0)
        rec.add(true, "", "10.1", "create-before-init", "create_plugin while clap_entry is not initialised");
    if (! host || ! id)
    {
        rec.add(true, "", "10", "create-no-host", "create_plugin without a host or an id");
        return nullptr;
    }
    if (! host->get_extension || ! host->request_restart || ! host->request_process || ! host->request_callback)
    {
        rec.add(true, "", "10", "host-struct", "clap_host_t with a null callback");
        return nullptr;
    }
    for (const auto& d : descs)
        if (std::strcmp(id, d.clap.id) == 0)
        {
            auto* in = new Inst;
            in->desc = &d;
            in->host = host;
            auto* p = new clap_plugin_t{&d.clap,       in,         pluginInit,      pluginDestroy,
                                        pluginActivate, pluginDeactivate, pluginStart,  pluginStop,
                                        pluginReset,  process,    pluginExtension, pluginOnMainThread};
            rec.created.fetch_add(1);
            rec.live_instances.fetch_add(1);
            return p;
        }
    return nullptr;
}

const clap_plugin_factory_t pluginFactory = {factoryCount, factoryDescriptor, factoryCreate};

bool entryInit(const char*)
{
    rec.inits.fetch_add(1);
    if (rec.entryInitCount.fetch_add(1) != 0)
        rec.add(true, "", "10.1", "init-twice", "clap_entry.init again before deinit (SPEC 10.1: once per library, in pairs)");
    return true; // CLAP 1.2: a second init must succeed
}

void entryDeinit()
{
    if (kBroken == CONF_BROKEN_EXIT)
        std::abort();
    rec.deinits.fetch_add(1);
    uint32_t count = rec.entryInitCount.load();
    if (count == 0)
    {
        rec.add(true, "", "10.1", "deinit-without-init", "clap_entry.deinit without init");
        return;
    }
    rec.entryInitCount.store(count - 1);
    if (count == 1 && rec.live_instances.load() > 0)
    {
        char text[160];
        std::snprintf(text, sizeof text, "clap_entry.deinit while %d plug-in instance(s) still exist",
                      static_cast<int>(rec.live_instances.load()));
        rec.add(true, "", "10.1", "deinit-live", text);
    }
}

const void* entryFactory(const char* id)
{
    if (rec.entryInitCount.load() == 0)
        rec.add(true, "", "10.1", "factory-before-init", "clap_entry.get_factory while clap_entry is not initialised");
    if (! id)
        return nullptr;
    if (! std::strcmp(id, CLAP_PLUGIN_FACTORY_ID))
        return &pluginFactory;
    if (! std::strcmp(id, CLAP_PRESET_DISCOVERY_FACTORY_ID) || ! std::strcmp(id, CLAP_PRESET_DISCOVERY_FACTORY_ID_COMPAT))
        return &discoveryFactory;
    return nullptr;
}
} // namespace

extern "C" CLAP_EXPORT const clap_plugin_entry_t clap_entry = {CLAP_VERSION_INIT, entryInit, entryDeinit, entryFactory};

// Test only: see include/sp16plugins/conformance.h. Not part of the plug-in ABI of SPEC 1.2.
extern "C" CLAP_EXPORT const sp16plugins_conformance_report_t* sp16plugins_conformance_report(uint32_t flags)
{
    return rec.report(flags);
}

#if CONF_BROKEN == CONF_BROKEN_EXPORT
extern "C" CLAP_EXPORT int sp16plugins_conformance_extra_symbol(void)
{
    return 1;
}
#endif

#if CONF_BROKEN == CONF_BROKEN_ELF
// Defined in no library: an undefined global symbol without a version (SPEC 1.3). Never called.
extern "C" int sp16plugins_conformance_missing(void);
extern "C" int (*const sp16plugins_conformance_needs)(void) = sp16plugins_conformance_missing;
#endif
