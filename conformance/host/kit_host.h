// SPDX-License-Identifier: MIT
//
// A small CLAP host core for the conformance kit: loading a .clap, one clap_host_t per instance, an audio thread,
// event lists, audio buffers and state streams. sp16plugins-check and the kit's broken test host are built on it.
#pragma once

#include <clap/clap.h>
#include <sp16plugins/conformance.h>
#include <sixteen/screen-v1.h>
#include <sixteen/screen.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace sp16plugins::kit
{

// The binary inside a .clap: the file itself, or a macOS bundle's Contents/MacOS/<name>.
std::string resolveBinary(const std::string& path);

class Library
{
  public:
    ~Library();
    bool open(const std::string& path, std::string& error); // dlopen and find clap_entry
    bool init();                                            // clap_entry.init, at most once until deinit
    void deinit();
    void close(); // deinit if needed, then dlclose
    void abandon(); // forget the library without deinit or dlclose (a test of a host that never calls deinit)

    const clap_plugin_entry_t* entry() const { return entry_; }
    const clap_plugin_factory_t* pluginFactory() const;
    const clap_preset_discovery_factory_t* presetFactory() const;
    // The conformance plug-in's test-only report, or null for any other plug-in.
    sp16plugins_conformance_report_fn reportFn() const { return report_; }
    const std::string& path() const { return path_; }
    bool initialized() const { return initialized_; }

  private:
    void* handle_ = nullptr;
    const clap_plugin_entry_t* entry_ = nullptr;
    sp16plugins_conformance_report_fn report_ = nullptr;
    std::string path_;
    bool initialized_ = false;
};

// Runs jobs on one worker thread, the host's audio thread, and waits for each.
class AudioThread
{
  public:
    AudioThread();
    ~AudioThread();
    AudioThread(const AudioThread&) = delete;
    AudioThread& operator=(const AudioThread&) = delete;
    void run(const std::function<void()>& job);
    // Ends the thread and waits for it, so that a plug-in's thread_local destructors run while its library is still
    // loaded (glibc before 2.18 does not keep a library loaded for them). Later run() calls do nothing.
    void stop();
    std::thread::id id() const { return id_; }

  private:
    void loop();
    std::mutex lock_;
    std::condition_variable wake_;
    const std::function<void()>* job_ = nullptr;
    bool done_ = false, quit_ = false;
    std::thread::id id_;
    std::thread thread_;
};

// One clap_host_t. It records what the plug-in asks of it, and the plug-in's own breaches of the host-side thread
// rules (a [main-thread] host function called elsewhere).
class Host
{
  public:
    enum class Offer
    {
        All,          // every host extension the kit has
        LogAndParams, // only clap.log and clap.params, the two a plug-in may require (SPEC 14.2)
        OtherStrings, // every extension, other name, vendor, url and version strings (SPEC 14.3)
        ScreenV1,     // every extension but org.sixteen.screen-host/2: a host that has only version 1 (SPEC 9.2)
        None
    };
    Host(Offer offer, std::thread::id mainThread, std::thread::id audioThread);
    Host(const Host&) = delete;
    Host& operator=(const Host&) = delete;
    const clap_host_t* clap() const { return &host_; }

    std::atomic<bool> callbackPending{false}, processPending{false}, redrawPending{false}, flushPending{false};
    std::atomic<int> restartRequests{0}, redrawRequests{0}, tailChanges{0};
    std::atomic<int> paramRescans{0}, noteRescans{0}; // clap_host_params.rescan, clap_host_note_ports.rescan
    std::atomic<int> presetErrors{0};                 // clap_host_preset_load.on_error (SPEC 8.1)
    std::atomic<int> stateMarks{0};                   // clap_host_state.mark_dirty (SPEC 7.6)
    bool printLog = false;

    std::vector<std::string> takeThreadErrors();
    // Calls on_main_thread if the plug-in asked for it. Main thread only.
    void pump(const clap_plugin_t* plugin);

    std::thread::id mainThread() const { return main_; }
    std::thread::id audioThread() const { return audio_; }

    void mainOnly(const char* what);  // records a breach when not on the main thread
    void audioOnly(const char* what); // records a breach when not on the audio thread
    void notAudio(const char* what);  // records a breach when on the audio thread
    void addLog(const std::string& line);

  private:
    static const void* getExtension(const clap_host_t* h, const char* id);
    clap_host_t host_{};
    Offer offer_;
    std::thread::id main_, audio_;
    std::mutex lock_;
    std::vector<std::string> threadErrors_;
};

// A list of input events, kept in the order they are pushed.
class EventList
{
  public:
    EventList();
    void clear() { items_.clear(); }
    uint32_t size() const { return static_cast<uint32_t>(items_.size()); }
    void note(uint16_t type, uint32_t time, int16_t key, int32_t id, double velocity, int16_t channel = 0,
              int16_t port = 0);
    void midi(uint32_t time, uint8_t status, uint8_t data1, uint8_t data2, uint16_t port = 0);
    void param(uint32_t time, clap_id id, double value, void* cookie = nullptr);
    void gesture(uint16_t type, uint32_t time, clap_id id);
    void transport(const clap_event_transport_t& t);
    void push(const clap_event_header_t& e); // any core event of at most the size of the largest kind above
    const clap_input_events_t* clap() const { return &iface_; }

  private:
    union Storage {
        clap_event_header_t header;
        clap_event_note_t note;
        clap_event_param_value_t param;
        clap_event_param_gesture_t gesture;
        clap_event_transport_t transport;
        clap_event_midi_t midi;
        clap_event_param_mod_t mod;
    };
    std::vector<Storage> items_;
    clap_input_events_t iface_{};
};

// Output events: the parameter values and gestures the plug-in reports (SPEC 6.7), in order.
class OutEvents
{
  public:
    struct Item
    {
        uint16_t type; // CLAP_EVENT_PARAM_VALUE, _GESTURE_BEGIN or _GESTURE_END
        clap_id param;
        double value;
    };
    OutEvents();
    const clap_output_events_t* clap() const { return &iface_; }
    std::vector<Item> items; // at most 4096 between two reads; the rest are dropped

  private:
    clap_output_events_t iface_{};
};

struct PortInfo
{
    clap_id id = 0;
    uint32_t channels = 0;
    uint32_t flags = 0;
    std::string name;
};

struct Ports
{
    std::vector<PortInfo> in, out;
    uint32_t failedGets = 0; // audio-ports.get returned false for an index below count (kept as a 0-channel port)
};

// Reads a plug-in's audio ports (main thread). False when it has no clap.audio-ports.
bool readPorts(const clap_plugin_t* plugin, Ports& ports);

class Buffers
{
  public:
    void setup(const Ports& ports, uint32_t maxFrames);
    float* in(std::size_t port, std::size_t channel) { return inData_[port][channel].data(); }
    float* out(std::size_t port, std::size_t channel) { return outData_[port][channel].data(); }
    clap_audio_buffer_t* inputs() { return inBuf_.empty() ? nullptr : inBuf_.data(); }
    clap_audio_buffer_t* outputs() { return outBuf_.empty() ? nullptr : outBuf_.data(); }
    uint32_t inputCount() const { return static_cast<uint32_t>(inBuf_.size()); }
    uint32_t outputCount() const { return static_cast<uint32_t>(outBuf_.size()); }

  private:
    std::vector<std::vector<std::vector<float>>> inData_, outData_;
    std::vector<std::vector<float*>> inPtr_, outPtr_;
    std::vector<clap_audio_buffer_t> inBuf_, outBuf_;
};

// A memory stream for clap.state. maxChunk limits the bytes one read or write call takes (CLAP lets a stream take
// fewer than asked).
class OStream
{
  public:
    explicit OStream(std::size_t maxChunk = SIZE_MAX);
    const clap_ostream_t* clap() const { return &iface_; }
    std::vector<uint8_t> data;

  private:
    std::size_t maxChunk_;
    clap_ostream_t iface_{};
};

class IStream
{
  public:
    explicit IStream(std::vector<uint8_t> bytes, std::size_t maxChunk = SIZE_MAX);
    const clap_istream_t* clap() const { return &iface_; }

  private:
    std::vector<uint8_t> data_;
    std::size_t pos_ = 0, maxChunk_;
    clap_istream_t iface_{};
};

// The params-v1: text of SPEC 7.2. The writer writes each value with 17 significant digits and leaves out values that
// are not finite; the reader accepts any JSON whitespace and number form and leaves out ids that are not integers in
// 0..2^32-2. On failure the reader leaves no pairs. Both use the "C" locale regardless of the process locale.
std::string writeParamsV1(const std::vector<std::pair<clap_id, double>>& values);
bool readParamsV1(const std::string& text, std::vector<std::pair<clap_id, double>>& values, std::string& error);

} // namespace sp16plugins::kit
