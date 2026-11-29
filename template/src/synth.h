// SPDX-License-Identifier: MIT
//
// Template Synth: a small polyphonic instrument. Eight voices, each a sawtooth or square oscillator through a
// resonant low-pass filter, shaped by an ADSR envelope; vibrato locked to the host's tempo; its own page on the screen.
#pragma once

#include "canvas.h"
#include "dsp.h"
#include "plugin_base.h"

#include <sixteen/screen-v1.h>

namespace tpl
{

// Parameter ids. Their order is also the order a host without clap.remote-controls pages through, six per encoder
// page (SPEC 6, Parameters and the encoders), so the first six are the "Sound" page and the next four the
// "Envelope" page either way.
enum SynthParam : clap_id
{
    kWave = 1,
    kCutoff,
    kResonance,
    kFilterEnv,
    kVibrato,
    kLevel,
    kAttack,
    kDecay,
    kSustain,
    kRelease
};
constexpr uint32_t kSynthParamCount = 10;
inline uint32_t synthIndex(SynthParam id)
{
    return id - 1;
}

// A bundled preset (SPEC 8, Presets): a load key the host passes back, a name it shows, and one value per parameter.
struct SynthPreset
{
    const char* key;
    const char* name;
    double values[kSynthParamCount];
};
extern const SynthPreset kSynthPresets[];
extern const uint32_t kSynthPresetCount;

class Synth;

// The plug-in's own page (SPEC 9, The plug-in's screen): org.sixteen.screen/2, and /1 for hosts that only have
// version 1. Both versions share the drawing; version 2 reports which panels it repainted. Every call is on the main
// thread.
class SynthScreen
{
  public:
    explicit SynthScreen(Synth& synth) : synth_(synth) {}
    void open(int width, int height);
    void close() { endDrag(); }
    // Paints what changed (everything when full) and lists the rectangles it painted. Returns how many.
    uint32_t paint(Canvas& c, bool full, sixteen_screen_rect_t* dirty, uint32_t maxDirty);
    bool touch(int32_t phase, int32_t x, int32_t y);
    bool selectorTurn(int32_t delta);

    static const sixteen_plugin_screen_t kVersion2;
    static const sixteen_plugin_screen_v1_t kVersion1;

  private:
    enum Panel
    {
        kPad,
        kEnvelope,
        kInfo,
        kVoices,
        kPanels
    };
    struct View // what the page shows; a panel is repainted when its part of this changes
    {
        double v[kSynthParamCount];
        uint32_t voices;
        bool dragging;
    };
    bool differs(Panel panel, const View& a, const View& b) const;
    void draw(Canvas& c, Panel panel, const View& v);
    void padValues(int32_t x, int32_t y, double& cutoff, double& resonance) const;
    void endDrag();

    Synth& synth_;
    int width_ = 0, height_ = 0;
    Rect rect_[kPanels];
    View shown_{};
    bool valid_ = false; // false: the canvas holds nothing of ours yet
    bool dragging_ = false;
};

class Synth final : public PluginBase
{
  public:
    explicit Synth(const clap_host_t* host);
    uint32_t voiceMask() const { return voiceMask_.load(std::memory_order_relaxed); }
    SynthScreen& screen() { return screen_; }
    bool loadPreset(const char* key); // [main]

    static constexpr uint32_t kVoices = 8;

  protected:
    bool onActivate(double sampleRate) override;
    void onReset() override;
    clap_process_status onProcess(const clap_process_t* p) override;
    const void* onExtension(const char* id) override;
    void onParamChanged(uint32_t index, double value) override;

  private:
    enum class Stage : uint8_t
    {
        Off,
        Attack,
        Decay,
        Sustain,
        Release,
        Choke
    };
    struct Voice
    {
        Stage stage = Stage::Off;
        int16_t port = 0, channel = 0, key = 0;
        int32_t noteId = -1;
        uint32_t order = 0; // when it started: the oldest voice is stolen first
        float velocity = 0, env = 0, fall = 0;
        float phase = 0, baseStep = 0, step = 0, lfo = 0;
        uint32_t untilControl = 0; // frames until the next control-rate update
        SvfTuning tuning;
        SvfState filter;
        bool held() const { return stage == Stage::Attack || stage == Stage::Decay || stage == Stage::Sustain; }
    };

    void handle(const clap_event_header_t* e, const clap_output_events_t* out);
    void noteOn(const clap_event_note_t& n, const clap_output_events_t* out);
    void noteOff(const clap_event_note_t& n, bool choke);
    void render(float* left, float* right, uint32_t frames, uint32_t time, const clap_output_events_t* out);
    uint32_t renderVoice(Voice& v, uint32_t frames, const float* cutoff, const float* resonance, float* mix,
                         float lfoStep);
    void endVoice(Voice& v, uint32_t time, const clap_output_events_t* out);
    void updateEnvelopeRates();
    void clearVoices();
    float valueOf(SynthParam id) const { return static_cast<float>(value(synthIndex(id))); }

    Voice voices_[kVoices];
    Voice stolen_[kVoices]; // a stolen voice fading out in its slot's own place; its note has ended for the host
    uint32_t nextOrder_ = 0;
    Ramp cutoff_, resonance_, level_;
    float attackStep_ = 0, decayStep_ = 0, sustain_ = 0, filterEnv_ = 0, vibrato_ = 0;
    bool square_ = false;
    double tempo_ = 120; // from the host's transport (SPEC 5, Transport)
    std::atomic<uint32_t> voiceMask_{0};
    SynthScreen screen_{*this};
};

} // namespace tpl
