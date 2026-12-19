// SPDX-License-Identifier: MIT
#include "synth.h"

#include "plugins.h"
#include "units.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>

namespace tpl
{

// ---- What the host sees ---------------------------------------------------------------------------------------

namespace
{
void waveText(double v, char* out, uint32_t size)
{
    std::snprintf(out, size, "%s", v < 0.5 ? "Saw" : "Square");
}
bool waveFromText(const char* text, double* out)
{
    if (text[0] == 's' || text[0] == 'S')
    {
        *out = (text[1] == 'q' || text[1] == 'Q') ? 1 : 0;
        return true;
    }
    char* end = nullptr;
    *out = std::strtod(text, &end);
    return end != text;
}

constexpr uint32_t kAuto = CLAP_PARAM_IS_AUTOMATABLE;

const ParamInfo kSynthParams[kSynthParamCount] = {
    {kWave, "Wave", 0, 1, 0, kAuto | CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM, waveText, waveFromText},
    {kCutoff, "Cutoff", 0, 1, 0.6, kAuto, units::hzText, units::hzFromText},
    {kResonance, "Resonance", 0, 1, 0.2, kAuto, units::percentText, units::percentFromText},
    {kFilterEnv, "Filter env", 0, 1, 0.3, kAuto, units::percentText, units::percentFromText},
    {kVibrato, "Vibrato", 0, 1, 0, kAuto, units::percentText, units::percentFromText},
    {kLevel, "Level", -48, 6, -12, kAuto, units::dbText, nullptr},
    {kAttack, "Attack", 0, 1, 0.1, kAuto, units::timeText, units::timeFromText},
    {kDecay, "Decay", 0, 1, 0.4, kAuto, units::timeText, units::timeFromText},
    {kSustain, "Sustain", 0, 1, 0.6, kAuto, units::percentText, units::percentFromText},
    {kRelease, "Release", 0, 1, 0.37, kAuto, units::timeText, units::timeFromText},
};

constexpr clap_id kNone = CLAP_INVALID_ID;
const RemotePage kSynthPages[] = {
    {"Sound", {kWave, kCutoff, kResonance, kFilterEnv, kVibrato, kLevel, kNone, kNone}},
    {"Envelope", {kAttack, kDecay, kSustain, kRelease, kNone, kNone, kNone, kNone}},
};

const char* const kSynthFeatures[] = {CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_SYNTHESIZER,
                                      CLAP_PLUGIN_FEATURE_STEREO, nullptr};
} // namespace

// The id never changes once released: projects store it (SPEC 1, Format and binary). Use a domain you own.
const clap_plugin_descriptor_t kSynthDescriptor = {
    CLAP_VERSION_INIT, "org.example.template-synth", "Template Synth", "Example", "", "", "", "0.1.0",
    "A small polyphonic synthesizer to start from", kSynthFeatures};

namespace
{
// State version 1, the format of plugin_base.cpp. Raise it when a saved value changes meaning
// (docs/state-and-presets.md).
const PluginDef kSynthDef = {&kSynthDescriptor, kSynthParams, paramCountOf(kSynthParams), kSynthPages, 2, false, 1};

constexpr uint32_t kControlFrames = 16; // filter and vibrato are updated every 16 frames of each voice
constexpr uint32_t kChokeFrames = 64;   // a choke fades over 64 frames (1.5 ms), short enough to be "at once"
} // namespace

Synth::Synth(const clap_host_t* host) : PluginBase(host, kSynthDef) {}

const clap_plugin_t* createSynth(const clap_host_t* host)
{
    auto* s = new (std::nothrow) Synth(host);
    return s ? s->clapPlugin() : nullptr;
}

// ---- Activation and parameters --------------------------------------------------------------------------------

bool Synth::onActivate(double sampleRate)
{
    const auto rampFrames = static_cast<uint32_t>(sampleRate * 0.010); // parameter changes glide over 10 ms
    cutoff_.setLength(rampFrames);
    resonance_.setLength(rampFrames);
    level_.setLength(rampFrames);
    onReset();
    return true;
}

void Synth::onReset()
{
    // Start from the current values without gliding: a state loaded before activation must sound at once
    // (SPEC 7, State).
    cutoff_.snap(valueOf(kCutoff));
    resonance_.snap(valueOf(kResonance));
    level_.snap(units::gain(valueOf(kLevel)));
    square_ = valueOf(kWave) >= 0.5f;
    filterEnv_ = valueOf(kFilterEnv);
    vibrato_ = valueOf(kVibrato);
    updateEnvelopeRates();
    clearVoices();
}

void Synth::onParamChanged(uint32_t index, double v)
{
    switch (PluginBase::param(index).id)
    {
    case kWave:
        square_ = v >= 0.5;
        break;
    case kCutoff:
        cutoff_.setTarget(static_cast<float>(v));
        break;
    case kResonance:
        resonance_.setTarget(static_cast<float>(v));
        break;
    case kLevel:
        level_.setTarget(units::gain(v));
        break;
    case kFilterEnv:
        filterEnv_ = static_cast<float>(v);
        break;
    case kVibrato:
        vibrato_ = static_cast<float>(v);
        break;
    default: // the envelope
        updateEnvelopeRates();
        break;
    }
    screenChanged(); // the page shows every parameter
}

void Synth::updateEnvelopeRates()
{
    const auto frames = [this](SynthParam id) {
        return std::max(1.0, units::seconds(valueOf(id)) * sampleRate_);
    };
    sustain_ = valueOf(kSustain);
    attackStep_ = static_cast<float>(1.0 / frames(kAttack));
    decayStep_ = static_cast<float>((1.0 - sustain_) / frames(kDecay));
}

void Synth::clearVoices()
{
    for (auto& v : voices_)
        v = Voice{};
    for (auto& v : stolen_)
        v = Voice{};
    voiceMask_.store(0, std::memory_order_relaxed);
    screenChanged(); // the voice lights go out
}

// ---- Processing -----------------------------------------------------------------------------------------------

clap_process_status Synth::onProcess(const clap_process_t* p)
{
    // SPEC 5, Transport: the transport for frame 0 is in p->transport. Read only the fields whose flag is set.
    if (p->transport && (p->transport->flags & CLAP_TRANSPORT_HAS_TEMPO) &&
        std::isfinite(p->transport->tempo) && p->transport->tempo > 0.0)
        tempo_ = p->transport->tempo;

    if (p->audio_outputs_count < 1 || ! p->audio_outputs || p->audio_outputs[0].channel_count < 1 ||
        ! p->audio_outputs[0].data32 || ! p->audio_outputs[0].data32[0] ||
        (p->audio_outputs[0].channel_count > 1 && ! p->audio_outputs[0].data32[1]))
        return CLAP_PROCESS_ERROR;
    float* left = p->audio_outputs[0].data32[0];
    float* right = p->audio_outputs[0].channel_count > 1 ? p->audio_outputs[0].data32[1] : left;

    // Sound up to each event, then the event, at the frame it falls on (SPEC 3, Audio; 4, Notes).
    slices(
        p, [&](uint32_t from, uint32_t to) { render(left + from, right + from, to - from, from, p->out_events); },
        [&](const clap_event_header_t* e) { handle(e, p->out_events); });

    uint32_t mask = 0;
    for (uint32_t i = 0; i < kVoices; ++i)
        if (voices_[i].stage != Stage::Off)
            mask |= 1u << i;
    if (mask != voiceMask_.load(std::memory_order_relaxed))
    {
        voiceMask_.store(mask, std::memory_order_relaxed);
        screenChanged(); // the page lights one square per sounding voice
    }
    // Nothing sounds and nothing glides: the host may stop calling process until the next note, edit or transport
    // start (SPEC 11, Sleep). The output is silent either way, so sleeping changes nothing you can hear.
    bool settled = cutoff_.settled() && resonance_.settled() && level_.settled();
    for (const auto& v : stolen_)
        settled = settled && v.stage == Stage::Off;
    return mask == 0 && settled ? CLAP_PROCESS_SLEEP : CLAP_PROCESS_CONTINUE;
}

void Synth::handle(const clap_event_header_t* e, const clap_output_events_t* out)
{
    if (paramEvent(e) || e->space_id != CLAP_CORE_EVENT_SPACE_ID)
        return;
    switch (e->type)
    {
    case CLAP_EVENT_NOTE_ON:
        noteOn(*reinterpret_cast<const clap_event_note_t*>(e), out);
        break;
    case CLAP_EVENT_NOTE_OFF:
        noteOff(*reinterpret_cast<const clap_event_note_t*>(e), false);
        break;
    case CLAP_EVENT_NOTE_CHOKE:
        noteOff(*reinterpret_cast<const clap_event_note_t*>(e), true);
        break;
    case CLAP_EVENT_TRANSPORT: // a change of tempo inside the block
    {
        const auto* t = reinterpret_cast<const clap_event_transport_t*>(e);
        if ((t->flags & CLAP_TRANSPORT_HAS_TEMPO) && std::isfinite(t->tempo) && t->tempo > 0.0)
            tempo_ = t->tempo;
        break;
    }
    default: // MIDI, note expressions: this synth ignores them
        break;
    }
}

void Synth::noteOn(const clap_event_note_t& n, const clap_output_events_t* out)
{
    if (n.key < 0 || n.key > 127)
        return;
    // A free voice; else steal the oldest released one; else the oldest of all. Several notes of one key each get
    // their own voice (SPEC 4, Notes).
    Voice* v = nullptr;
    for (auto& c : voices_)
        if (c.stage == Stage::Off)
        {
            v = &c;
            break;
        }
    for (int pass = 0; ! v && pass < 2; ++pass)
        for (auto& c : voices_)
            if ((pass == 1 || ! c.held()) && (! v || c.order < v->order))
                v = &c;
    if (v->stage != Stage::Off)
    {
        // Cutting the stolen voice would click: it fades out over kChokeFrames in a place of its own, like a choke,
        // while its note ends for the host now. (A slot stolen again within those frames cuts the older fade.)
        Voice& fading = stolen_[v - voices_];
        fading = *v;
        fading.stage = Stage::Choke;
        fading.fall = std::max(fading.env, 1e-6f) / kChokeFrames;
        endVoice(*v, n.header.time, out);
    }

    *v = Voice{};
    v->stage = Stage::Attack;
    v->port = n.port_index;
    v->channel = n.channel;
    v->key = n.key;
    v->noteId = n.note_id;
    v->order = nextOrder_++;
    v->velocity = static_cast<float>(n.velocity);
    // Key 60 is the pad at its track's pitch 0 (SPEC 4, Notes); here it is middle C.
    const double hz = 440.0 * std::pow(2.0, (n.key - 69) / 12.0);
    v->baseStep = v->step = static_cast<float>(hz / sampleRate_);
}

void Synth::noteOff(const clap_event_note_t& n, bool choke)
{
    // -1 in port, channel, key or note_id matches every voice (CLAP's wildcards): an off with note_id -1 releases
    // every held note of that key; port, channel, key and note_id all -1 release (or choke) everything (SPEC 4).
    const double releaseFrames = units::seconds(valueOf(kRelease)) * sampleRate_;
    for (auto& v : voices_)
    {
        if (v.stage == Stage::Off || (n.port_index >= 0 && v.port != n.port_index) ||
            (n.channel >= 0 && v.channel != n.channel) || (n.key >= 0 && v.key != n.key) ||
            (n.note_id >= 0 && v.noteId != n.note_id))
            continue;
        if (choke)
        {
            v.stage = Stage::Choke; // a fade of 1.5 ms rather than a cut, so a choke does not click
            v.fall = std::max(v.env, 1e-6f) / kChokeFrames;
        }
        else if (v.held())
        {
            v.stage = Stage::Release;
            v.fall = static_cast<float>(v.env / std::max(1.0, releaseFrames));
        }
    }
}

void Synth::endVoice(Voice& v, uint32_t time, const clap_output_events_t* out)
{
    // Tell the host the voice is gone (CLAP's NOTE_END), with the note's own port, channel, key and id.
    clap_event_note_t end{};
    end.header = {sizeof end, time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_END, 0};
    end.port_index = v.port;
    end.channel = v.channel;
    end.key = v.key;
    end.note_id = v.noteId;
    out->try_push(out, &end.header);
    v.stage = Stage::Off;
}

void Synth::render(float* left, float* right, uint32_t frames, uint32_t time, const clap_output_events_t* out)
{
    const float lfoStep = static_cast<float>(tempo_ / 60.0 * 2.0 / sampleRate_); // one cycle per eighth note
    while (frames > 0)
    {
        const uint32_t n = std::min(frames, kMaxFrames);
        float cutoff[kMaxFrames], resonance[kMaxFrames], mix[kMaxFrames];
        for (uint32_t i = 0; i < n; ++i)
        {
            cutoff[i] = cutoff_.next();
            resonance[i] = resonance_.next();
            mix[i] = 0;
        }
        // One voice after the other, so their ends come out of frame order. CLAP wants output events in frame order
        // (process.h): keep each end in a list sorted by frame, and send the list after the loop.
        struct End
        {
            uint32_t frame, voice;
        } ends[kVoices];
        uint32_t endCount = 0;
        for (uint32_t k = 0; k < kVoices; ++k)
        {
            if (voices_[k].stage == Stage::Off)
                continue;
            const uint32_t at = renderVoice(voices_[k], n, cutoff, resonance, mix, lfoStep);
            if (at == n)
                continue;
            uint32_t j = endCount++;
            for (; j > 0 && ends[j - 1].frame > at; --j)
                ends[j] = ends[j - 1];
            ends[j] = {at, k};
        }
        for (auto& v : stolen_)
            if (v.stage != Stage::Off)
                renderVoice(v, n, cutoff, resonance, mix, lfoStep); // its note has already ended
        for (uint32_t e = 0; e < endCount; ++e)
            endVoice(voices_[ends[e].voice], time + ends[e].frame, out);

        for (uint32_t i = 0; i < n; ++i)
            left[i] = right[i] = mix[i] * level_.next();
        left += n;
        right += n;
        time += n;
        frames -= n;
    }
}

// Adds a voice's next frames to mix. Returns the frame on which it fell silent, or frames if it still sounds.
uint32_t Synth::renderVoice(Voice& v, uint32_t frames, const float* cutoff, const float* resonance, float* mix,
                            float lfoStep)
{
    const float rate = static_cast<float>(sampleRate_);
    for (uint32_t i = 0; i < frames; ++i)
    {
        // Control rate, counted in this voice's own frames, never in blocks: the same whatever the host's block sizes.
        if (v.untilControl == 0)
        {
            v.untilControl = kControlFrames;
            const float tri = 4.0f * std::fabs(std::fmod(v.lfo + 0.75f, 1.0f) - 0.5f) - 1.0f;
            v.step = v.baseStep * std::exp2(vibrato_ * tri / 12.0f); // up to a semitone each way
            v.lfo = std::fmod(v.lfo + lfoStep * kControlFrames, 1.0f);
            // The cutoff opens with the envelope, by up to five octaves at Filter env 100 %.
            const float hz = static_cast<float>(units::hz(cutoff[i])) * std::exp2(5.0f * filterEnv_ * v.env);
            v.tuning.set(hz, resonance[i], rate);
        }
        --v.untilControl;

        // The envelope, one frame at a time.
        switch (v.stage)
        {
        case Stage::Attack:
            if ((v.env += attackStep_) >= 1.0f)
                v.env = 1.0f, v.stage = Stage::Decay;
            break;
        case Stage::Decay:
            if ((v.env -= decayStep_) <= sustain_)
                v.env = sustain_, v.stage = Stage::Sustain;
            break;
        case Stage::Sustain:
            v.env = sustain_;
            break;
        default: // Release and Choke
            if ((v.env -= v.fall) <= 0.0f)
                v.env = 0.0f, v.stage = Stage::Off;
            break;
        }

        // The oscillator: a sawtooth or a square, with PolyBLEP edges.
        const float t = v.phase;
        float s;
        if (square_)
            s = (t < 0.5f ? 1.0f : -1.0f) + polyBlep(t, v.step) - polyBlep(std::fmod(t + 0.5f, 1.0f), v.step);
        else
            s = 2.0f * t - 1.0f - polyBlep(t, v.step);
        v.phase += v.step;
        if (v.phase >= 1.0f)
            v.phase -= 1.0f;

        float low, band, high;
        v.filter.run(v.tuning, s, low, band, high);
        mix[i] += low * v.env * v.env * v.velocity; // the square of the envelope sounds more natural
        if (v.stage == Stage::Off)
            return i;
    }
    return frames;
}

// ---- Extensions -----------------------------------------------------------------------------------------------

namespace
{
Synth& synth(const clap_plugin_t* p)
{
    return static_cast<Synth&>(*PluginBase::from(p));
}

// clap.note-ports: one input port that takes CLAP note events (SPEC 4, Notes).
uint32_t notePortCount(const clap_plugin_t*, bool input)
{
    return input ? 1 : 0;
}
bool notePort(const clap_plugin_t*, uint32_t index, bool input, clap_note_port_info_t* info)
{
    if (! input || index != 0)
        return false;
    *info = {};
    info->id = 0;
    info->supported_dialects = CLAP_NOTE_DIALECT_CLAP;
    info->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
    std::snprintf(info->name, sizeof info->name, "Notes");
    return true;
}
const clap_plugin_note_ports_t kNotePorts = {notePortCount, notePort};

// clap.preset-load: the host found a preset through the preset-discovery factory and passes back its load key.
bool presetFromLocation(const clap_plugin_t* p, uint32_t kind, const char* location, const char* key)
{
    if (kind != CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN || location || ! key)
        return false;
    return synth(p).loadPreset(key);
}
const clap_plugin_preset_load_t kPresetLoad = {presetFromLocation};
} // namespace

bool Synth::loadPreset(const char* key)
{
    for (uint32_t i = 0; i < kSynthPresetCount; ++i)
        if (! std::strcmp(kSynthPresets[i].key, key))
        {
            setAllFromMain(kSynthPresets[i].values);
            if (hostParams_)
                hostParams_->rescan(host_, CLAP_PARAM_RESCAN_VALUES); // the values changed: let the host re-read them
            if (hostPresetLoad_)
                hostPresetLoad_->loaded(host_, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, key);
            return true;
        }
    if (hostPresetLoad_)
        hostPresetLoad_->on_error(host_, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, key, 0, "no such preset");
    return false;
}

const void* Synth::onExtension(const char* id)
{
    if (! std::strcmp(id, CLAP_EXT_NOTE_PORTS))
        return &kNotePorts;
    if (! std::strcmp(id, CLAP_EXT_PRESET_LOAD) || ! std::strcmp(id, CLAP_EXT_PRESET_LOAD_COMPAT))
        return &kPresetLoad;
    if (! std::strcmp(id, SIXTEEN_EXT_SCREEN))
        return &SynthScreen::kVersion2;
    if (! std::strcmp(id, SIXTEEN_EXT_SCREEN_V1))
        return &SynthScreen::kVersion1;
    return nullptr;
}

} // namespace tpl
