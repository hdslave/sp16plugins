// SPDX-License-Identifier: MIT
//
// Template Filter: a small stereo effect. A resonant filter (low-pass, band-pass or high-pass), a dry/wet mix and an
// output gain. It has no page of its own, so hosts show its parameters on their own page (SPEC 9).
#include "dsp.h"
#include "plugin_base.h"
#include "plugins.h"
#include "units.h"

#include <cstdio>
#include <initializer_list>
#include <new>

namespace tpl
{

namespace
{
enum FilterParam : clap_id
{
    kMode = 1,
    kCutoff,
    kResonance,
    kMix,
    kGain
};

void modeText(double v, char* out, uint32_t size)
{
    static const char* const names[] = {"Low-pass", "Band-pass", "High-pass"};
    std::snprintf(out, size, "%s", names[std::min(2, std::max(0, static_cast<int>(v + 0.5)))]);
}

constexpr uint32_t kAuto = CLAP_PARAM_IS_AUTOMATABLE;
const ParamInfo kFilterParams[] = {
    {kMode, "Mode", 0, 2, 0, kAuto | CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM, modeText, nullptr},
    {kCutoff, "Cutoff", 0, 1, 0.7, kAuto, units::hzText, units::hzFromText},
    {kResonance, "Resonance", 0, 1, 0.1, kAuto, units::percentText, units::percentFromText},
    {kMix, "Mix", 0, 1, 1, kAuto, units::percentText, units::percentFromText},
    {kGain, "Gain", -24, 12, 0, kAuto, units::dbText, nullptr},
};

constexpr clap_id kNone = CLAP_INVALID_ID;
const RemotePage kFilterPages[] = {
    {"Filter", {kMode, kCutoff, kResonance, kMix, kGain, kNone, kNone, kNone}},
};

const char* const kFilterFeatures[] = {CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, CLAP_PLUGIN_FEATURE_FILTER,
                                       CLAP_PLUGIN_FEATURE_STEREO, nullptr};
} // namespace

const clap_plugin_descriptor_t kFilterDescriptor = {
    CLAP_VERSION_INIT, "org.example.template-filter", "Template Filter", "Example", "", "", "", "0.1.0",
    "A resonant stereo filter to start from", kFilterFeatures};

namespace
{
const PluginDef kFilterDef = {&kFilterDescriptor, kFilterParams, paramCountOf(kFilterParams), kFilterPages, 1, true, 1};

class Filter final : public PluginBase
{
  public:
    explicit Filter(const clap_host_t* host) : PluginBase(host, kFilterDef) {}

  protected:
    bool onActivate(double sampleRate) override
    {
        const auto rampFrames = static_cast<uint32_t>(sampleRate * 0.010);
        for (Ramp* r : {&cutoff_, &resonance_, &mix_, &gain_})
            r->setLength(rampFrames);
        onReset();
        return true;
    }

    void onReset() override
    {
        cutoff_.snap(get(kCutoff));
        resonance_.snap(get(kResonance));
        mix_.snap(get(kMix));
        gain_.snap(units::gain(get(kGain)));
        mode_ = static_cast<int>(get(kMode));
        retune(cutoff_.value(), resonance_.value());
        state_[0].clear();
        state_[1].clear();
    }

    void onParamChanged(uint32_t index, double v) override
    {
        switch (param(index).id)
        {
        case kMode:
            mode_ = static_cast<int>(v);
            break;
        case kCutoff:
            cutoff_.setTarget(static_cast<float>(v));
            break;
        case kResonance:
            resonance_.setTarget(static_cast<float>(v));
            break;
        case kMix:
            mix_.setTarget(static_cast<float>(v));
            break;
        case kGain:
            gain_.setTarget(units::gain(v));
            break;
        default:
            break;
        }
    }

    clap_process_status onProcess(const clap_process_t* p) override
    {
        if (p->audio_inputs_count < 1 || p->audio_outputs_count < 1 || ! p->audio_inputs || ! p->audio_outputs)
            return CLAP_PROCESS_ERROR;
        const auto& in = p->audio_inputs[0];
        const auto& out = p->audio_outputs[0];
        if (in.channel_count < 1 || out.channel_count < 1 || ! in.data32 || ! out.data32 ||
            ! in.data32[0] || ! out.data32[0] ||
            (in.channel_count > 1 && ! in.data32[1]) || (out.channel_count > 1 && ! out.data32[1]))
            return CLAP_PROCESS_ERROR;
        // A mono input feeds both channels, and a mono output gets their mean (SPEC 3.5).
        const float* inL = in.data32[0];
        const float* inR = in.channel_count > 1 ? in.data32[1] : inL;
        float* outL = out.data32[0];
        float* outR = out.channel_count > 1 ? out.data32[1] : nullptr;

        bool silent = true; // was the input silent for the whole block?
        slices(
            p,
            [&](uint32_t from, uint32_t to) {
                for (uint32_t i = from; i < to; ++i)
                {
                    // Retune only while the cutoff or resonance glides: tan() is not free.
                    const bool moving = ! cutoff_.settled() || ! resonance_.settled();
                    const float c = cutoff_.next(), r = resonance_.next(), mix = mix_.next(), gain = gain_.next();
                    if (moving)
                        retune(c, r);
                    const float x[2] = {inL[i], inR[i]}; // read both before writing: the buffers may be shared
                    silent = silent && x[0] == 0.0f && x[1] == 0.0f;
                    float y[2];
                    for (int ch = 0; ch < 2; ++ch)
                    {
                        float low, band, high;
                        state_[ch].run(tuning_, x[ch], low, band, high);
                        const float wet = mode_ == 0 ? low : mode_ == 1 ? band : high;
                        y[ch] = gain * (x[ch] + mix * (wet - x[ch]));
                    }
                    if (outR)
                    {
                        outL[i] = y[0];
                        outR[i] = y[1];
                    }
                    else
                        outL[i] = 0.5f * (y[0] + y[1]);
                }
            },
            [&](const clap_event_header_t* e) { paramEvent(e); });

        // Silent input and a filter that has rung out: clear it (no denormals) and let the host stop calling process
        // until the input sounds again or a parameter changes (SPEC 11, Sleep). A tail that still rings keeps it awake.
        if (silent && state_[0].quiet() && state_[1].quiet() && cutoff_.settled() && resonance_.settled() &&
            mix_.settled() && gain_.settled())
        {
            state_[0].clear();
            state_[1].clear();
            return CLAP_PROCESS_SLEEP;
        }
        return CLAP_PROCESS_CONTINUE;
    }

  private:
    float get(FilterParam id) const { return static_cast<float>(value(id - 1)); } // the table lists ids 1, 2, ... in order
    void retune(float cutoff, float resonance)
    {
        tuning_.set(static_cast<float>(units::hz(cutoff)), resonance, static_cast<float>(sampleRate_));
    }

    Ramp cutoff_, resonance_, mix_, gain_;
    int mode_ = 0;
    SvfTuning tuning_;
    SvfState state_[2];
};
} // namespace

const clap_plugin_t* createFilter(const clap_host_t* host)
{
    auto* f = new (std::nothrow) Filter(host);
    return f ? f->clapPlugin() : nullptr;
}

} // namespace tpl
