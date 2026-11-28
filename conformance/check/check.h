// SPDX-License-Identifier: MIT
//
// sixteen-check: a strict host that drives each plug-in in a .clap the way SPEC.md says a host does, and checks what
// the plug-in does in return.
#pragma once

#include "../host/kit_host.h"

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace sixteen::check
{

constexpr double kRate = 44100.0;  // SPEC 3.1
constexpr uint32_t kMaxBlock = 64; // SPEC 3.2

// "The same output" (SPEC 3.2, 7.1, 7.2, 11): the largest difference of any sample is at most 1e-4 (-80 dBFS).
// Float rounding that depends on how a loop is split (vector tails, summation order) stays far below that, while real
// block-size dependence (events moved to a block start, per-block smoothing or control rate) shows up far above it.
constexpr double kSameTolerance = 1e-4;
constexpr double kSilence = 1e-6;  // the host's "quiet output" for sleep (SPEC 11.1): peak at most -120 dBFS
constexpr uint64_t kContinueQuietFrames = 3450ull * 64; // SPEC 11.1: CONTINUE may stop after 3450 64-frame blocks
constexpr double kSounding = 1e-4; // "would have sounded" (SPEC 11.1): peak above -80 dBFS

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
    void hostViolation(const sixteen_conformance_violation_t& v);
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
    void finish(); // deinit, then the conformance plug-in's report (FINAL), if the file has one
    kit::Library lib;
    kit::AudioThread audio;
    std::thread::id main;
    Reporter& out;
    std::string path;
    bool verbose;
    bool unitBuild = false; // checks run under --unit (the binary checks of SPEC 1.3 passed or failed)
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
    // Main-thread housekeeping: on_main_thread when asked, and request_restart (SPEC 3.6): deactivate, re-read the
    // ports, note ports, latency and parameters, activate again.
    void pump();
    void readPorts();

    // Parameters (main thread).
    struct Param
    {
        clap_param_info_t info;
        double value;
    };
    std::vector<Param> params() const;
    bool flushParams(const std::vector<std::pair<clap_id, double>>& values); // inactive: main thread (SPEC 10.3)
    double value(clap_id id) const;

    kit::Ports ports;
    bool hasPorts = false;      // false: no clap.audio-ports (the legacy stereo fallback is used)
    int mainIn = -1, mainOut = -1; // the IS_MAIN port, else port 0 (SPEC 3)
    uint32_t dialect = 0;       // CLAP_NOTE_DIALECT_CLAP or _MIDI, 0 without a usable note input (SPEC 4.1)
    int16_t notePort = 0;       // the note port the notes go to
    bool legacyNotes = false;   // no clap.note-ports: CLAP events on port 0
    uint32_t latency = 0;       // clap.latency after the last activation
    uint32_t tail = 0;          // clap.tail (0 without it); re-read after clap_host_tail.changed
    int restartsHonoured = 0;
    Role role = Role::Other;
    std::string id;

  private:
    explicit Instance(Session& s) : s_(s) {}
    Session& s_;
    std::unique_ptr<kit::Host> host_;
    const clap_plugin_t* p_ = nullptr;
    bool active_ = false;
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
    Stop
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

struct Scenario
{
    uint64_t length = 0;
    std::vector<Event> events;
    double tempo = 120;
    bool playing = true;          // the transport at frame 0
    bool garbageOptional = false; // fill the fields of clear flags (seconds timeline, loop) with nonsense (SPEC 5)
    bool finalChoke = true;       // a wildcard choke at the last frame, as a host does when it stops (SPEC 4.6)
    std::vector<std::pair<uint64_t, uint64_t>> input; // effect input sounds in these spans

    Scenario& on(double t, int key, int32_t id, double velocity = 0.8);
    Scenario& off(double t, int key, int32_t id);
    Scenario& choke(double t, int key, int32_t id);
    Scenario& param(double t, clap_id id, double value);
    Scenario& play(double t, bool playing);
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
    bool error = false; // process returned CLAP_PROCESS_ERROR, or start_processing failed
    std::string errorText;
    bool nonFinite = false;
    uint64_t nonFiniteAt = 0;
    std::vector<SleepSpan> asleep;
    uint32_t wakes = 0;
    uint64_t calls = 0;
};

struct RenderOptions
{
    Blocks blocks;
    bool sleep = false;      // honour SLEEP and quiet output the way SPEC 11.1 allows
    bool keepActive = false; // leave the instance active afterwards
};

// Activates (if needed), renders the scenario on the audio thread, stops processing, deactivates.
Audio render(Instance& in, const Scenario& sc, const RenderOptions& opt = {});

struct Diff
{
    double maxAbs = 0;
    uint64_t at = 0;
    bool identical = true;
};
Diff compare(const Audio& a, const Audio& b, uint64_t from = 0, uint64_t to = UINT64_MAX);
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

} // namespace sixteen::check
