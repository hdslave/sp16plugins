// SPDX-License-Identifier: MIT
//
// sp16plugins-check: a strict host that drives each plug-in in a .clap the way SPEC.md says a host does, and checks what
// the plug-in does in return.
#pragma once

#include "../host/kit_host.h"

#include <sixteen/track-input.h>
#include <sixteen/transpose.h>

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace sp16plugins::check
{

constexpr double kRate = 44100.0;  // SPEC 3.1
constexpr uint32_t kMaxBlock = 64; // SPEC 3.2

// "The same output" (SPEC 3.2, 7.1, 7.2, 11): the largest difference of any sample is at most 1e-4 (-80 dBFS).
// Float rounding that depends on how a loop is split (vector tails, summation order) stays far below that, while real
// block-size dependence (events moved to a block start, per-block smoothing or control rate) shows up far above it.
constexpr double kSameTolerance = 1e-4;
// A difference above 1e-2 (-40 dBFS) is a clear one: where a SPEC rule asks for the same output (3.2, 11.6), it fails;
// between the two it is a warning.
constexpr double kClearDifference = 1e-2;
constexpr double kSilence = 1e-6;  // the host's "quiet" for sleep (SPEC 11): peak at most -120 dBFS
constexpr uint64_t kContinueQuietFrames = 3450ull * 64; // SPEC 11.4: CONTINUE may stop after 3450 64-frame blocks
constexpr double kSounding = 1e-4; // "would have sounded" (SPEC 11): peak above -80 dBFS

enum class Status
{
    Pass,
    Fail,
    Warn,
    Skip,
    Info
};
const char* statusName(Status s);

// Where results go: a pipe to the parent process, or a list in this process.
class Reporter
{
  public:
    explicit Reporter(int fd = -1) : fd_(fd) {}
    void result(Status status, const std::string& section, const std::string& plugin, const std::string& message);
    void plugin(const std::string& id, const std::string& name, const std::string& kind);
    void hostViolation(const sp16plugins_conformance_violation_t& v);
    // The section now being checked: a crash or a hang from here on is reported under it.
    void stage(const std::string& section);
    // The child process's progress: 'G' when the checks are done, 'E' when the library is closed.
    void marker(char m);
    // The lines written so far (when there is no pipe).
    std::vector<std::string> lines;

  private:
    void write(const std::string& line);
    int fd_;
};

// The library loaded and initialised in this process, with the host's main and audio threads.
class Session
{
  public:
    Session(std::string path, Reporter& out, bool verbose);
    ~Session();
    bool open(); // dlopen and clap_entry.init; reports what fails
    void finish(); // ends the audio thread, deinit, the conformance plug-in's report (FINAL) if it has one, dlclose
    kit::Library lib;
    kit::AudioThread audio;
    std::thread::id main;
    Reporter& out;
    std::string path;
    bool verbose;
    std::set<std::string> stepsChecked; // the plug-ins whose steps extension was looked at: once is enough
};

enum class Role
{
    Instrument,
    Effect,
    Other
};

// One plug-in instance with its own host.
class Instance
{
  public:
    ~Instance();
    static std::unique_ptr<Instance> create(Session& s, const std::string& id,
                                            kit::Host::Offer offer = kit::Host::Offer::All);
    const clap_plugin_t* plugin() const { return p_; }
    kit::Host& host() { return *host_; }
    Session& session() { return s_; }
    template <class T> const T* ext(const char* id, const char* compat = nullptr) const
    {
        auto* e = static_cast<const T*>(p_->get_extension(p_, id));
        if (! e && compat)
            e = static_cast<const T*>(p_->get_extension(p_, compat));
        return e;
    }
    bool activate();   // activate(44100, 1, 64), then reads latency and tail; reports a failure
    void deactivate(); // main thread
    bool active() const { return active_; }
    // Main-thread housekeeping, whenever the host's main thread is free: on_main_thread when asked, a parameter or
    // note-ports rescan, request_flush answered with params.flush when the plug-in is not processing (SPEC 6.7, 10.3),
    // and request_restart when it is not processing (SPEC 3.6): deactivate, re-read the audio ports, note ports,
    // latency and parameters, activate again.
    void pump();
    // After a state or preset load: pump until no callback is asked for, give the plug-in's own threads 100 ms, and
    // pump again, so a plug-in that finishes the load on on_main_thread or a worker thread has done so.
    void settle();
    bool restartPending() const { return host_->restartRequests.load() > restartsHonoured; }
    void readPorts();
    void readNotePorts();
    // The plug-in's output events (SPEC 6.7): checked against its parameters and cleared. Main thread.
    void checkOutput(kit::OutEvents& events);
    uint64_t valuesReported = 0; // the CLAP_EVENT_PARAM_VALUE among them so far

    // Parameters (main thread).
    struct Param
    {
        clap_param_info_t info;
        double value;
    };
    std::vector<Param> params() const;
    bool flushParams(const std::vector<std::pair<clap_id, double>>& values); // SPEC 10.3: main if inactive, else audio
    double value(clap_id id) const;
    std::vector<int> namedKeys() const; // the keys clap.note-name names (SPEC 4.11), in its order; main thread

    kit::Ports ports;
    bool hasPorts = false;      // false: no clap.audio-ports (the legacy stereo fallback is used)
    int mainIn = -1, mainOut = -1; // the IS_MAIN port, else port 0 (SPEC 3)
    uint32_t dialect = 0;       // CLAP_NOTE_DIALECT_CLAP or _MIDI, 0 without a usable note input (SPEC 4.1)
    int16_t notePort = 0;       // the note port the notes go to
    bool legacyNotes = false;   // no clap.note-ports: CLAP events on port 0
    uint32_t latency = 0;       // clap.latency after the last activation
    uint32_t tail = 0;          // clap.tail (0 without it); re-read after clap_host_tail.changed
    int restartsHonoured = 0;
    bool processing = false;    // between start_processing and stop_processing (set by the renderer)
    int64_t steadyBase = 0;     // frames processed by earlier renders that left it active (SPEC 5: steady_time grows)
    Role role = Role::Other;
    bool liveInput = false; // SPEC 3.9, only the main input alongside instrument notes
    const sixteen_plugin_transpose_t* transpose = nullptr; // SPEC 4.10, only an instrument's, when it is valid
    static constexpr uint32_t kTracks = 16, kOwnTrack = 1; // SPEC 3.10: this host's tracks, and the instance's own
    // Audio thread, before each process: the track an input port wants, 0 for none and for the main input.
    uint32_t wantedTrack(std::size_t port);
    std::string id;

  private:
    explicit Instance(Session& s) : s_(s) {}
    void readInfos();
    void configureInput();
    void configureTranspose();
    void configureTracks();
    void checkSampleMenu();
    void checkSteps();
    Session& s_;
    std::unique_ptr<kit::Host> host_;
    const clap_plugin_t* p_ = nullptr;
    bool active_ = false;
    const sixteen_plugin_track_input_t* tracks_ = nullptr; // SPEC 3.10, when it is valid
    uint32_t badTrack_ = 0, badTrackPort_ = 0;             // the first track it asked for that is not there
    int paramRescansSeen_ = 0, noteRescansSeen_ = 0;
    std::map<clap_id, clap_param_info_t> infos_; // for the output events
    std::set<clap_id> openGestures_;
    std::vector<std::string> outFails_, outWarns_;
    kit::OutEvents flushOut_;
};

// ---- Scenarios -------------------------------------------------------------------------------------------------

enum class Ev
{
    NoteOn,
    NoteOff,
    Choke,
    Param,
    GestureBegin,
    GestureEnd,
    Play,
    Stop,
    Transpose,
    Split
};

struct Event
{
    uint64_t frame;
    Ev type;
    int key = -1;
    int32_t id = -1;
    double value = 0;
    clap_id param = CLAP_INVALID_ID;
};

uint64_t frames(double seconds);

// What a host plays. The renderer adds what a host adds: a wildcard NOTE_OFF when the transport stops (SPEC 4.5),
// a wildcard choke in the last block of a restart (3.6, 4.6) and at the last frame (4.6).
struct Scenario
{
    uint64_t length = 0;
    std::vector<Event> events;
    double tempo = 120;
    bool playing = true;          // the transport at frame 0
    bool garbageOptional = false; // fill the fields of clear flags (seconds timeline, loop) with nonsense (SPEC 5)
    std::vector<std::pair<uint64_t, uint64_t>> input; // main input sounds in these spans

    Scenario& on(double t, int key, int32_t id, double velocity = 0.8);
    Scenario& off(double t, int key, int32_t id);
    Scenario& choke(double t, int key, int32_t id);
    Scenario& param(double t, clap_id id, double value);
    Scenario& play(double t, bool playing);
    // The track transpose from t on, for a plug-in that takes it (SPEC 4.10); others hear nothing of it.
    Scenario& transpose(double t, int semitones);
    // Only a block boundary at t, for the reference of a scenario that has a transpose or a transport change there.
    Scenario& split(double t);
    Scenario& signal(double from, double to);
};

struct Blocks
{
    enum Kind
    {
        Fixed,
        Ones,
        Random,
        Cycle
    } kind = Fixed;
    uint32_t size = kMaxBlock;
    uint32_t seed = 1;
    std::string name() const;
};

struct SleepSpan
{
    uint64_t from, to;
    clap_process_status why;
};

struct Audio
{
    std::vector<float> l, r;
    bool error = false; // activate failed, start_processing failed, or process returned CLAP_PROCESS_ERROR
    std::string errorText;
    const char* errorSection = "3"; // 3.2 activate, 10.4 start_processing, 10.5 CLAP_PROCESS_ERROR
    bool nonFinite = false;
    uint64_t nonFiniteAt = 0;
    std::vector<SleepSpan> asleep;
    uint32_t wakes = 0;
    uint64_t calls = 0;
};

struct RenderOptions
{
    Blocks blocks;
    bool sleep = false;      // stop processing the way SPEC 11 allows
    bool keepActive = false; // leave the instance active afterwards
    bool transpose = true;   // false: as a host without org.sixteen.transpose/1, which never calls it (SPEC 4.10)
};

// Activates (if needed), renders the scenario on the audio thread, stops processing, deactivates. The main thread
// looks at the plug-in's requests (callback, restart, flush) every 4096 frames.
Audio render(Instance& in, const Scenario& sc, const RenderOptions& opt = {});
// The same for several instances at once, block-interleaved: one block of each in turn on the audio thread (3.7).
std::vector<Audio> renderTogether(const std::vector<Instance*>& ins, const Scenario& sc, const RenderOptions& opt = {});

struct Diff
{
    double maxAbs = 0;
    uint64_t at = 0;
    bool identical = true;
};
Diff compare(const Audio& a, const Audio& b, uint64_t from = 0, uint64_t to = UINT64_MAX);
// The largest difference of the two outputs' levels (RMS over 1024-frame windows), and where.
Diff compareLevels(const Audio& a, const Audio& b);
double peak(const Audio& a, uint64_t from = 0, uint64_t to = UINT64_MAX);
// The first frame at or after `from` from which every sample to the end is at most thr (a.l.size() when none).
uint64_t quietFrom(const Audio& a, double thr, uint64_t from);
std::string seconds(uint64_t frame);
std::string fmt(const char* f, ...);

// ---- Groups of checks ------------------------------------------------------------------------------------------

struct PluginEntry
{
    std::string id, name, kind;
};

void groupDiscover(Session& s);
void groupBasics(Session& s, const std::string& id);
void groupBlocks(Session& s, const std::string& id);
void groupNotes(Session& s, const std::string& id);
void groupTransport(Session& s, const std::string& id);
void groupState(Session& s, const std::string& id);
void groupPresets(Session& s, const std::string& id);
void groupScreen(Session& s, const std::string& id);
void groupSleep(Session& s, const std::string& id);

} // namespace sp16plugins::check
