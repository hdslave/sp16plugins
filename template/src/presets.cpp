// SPDX-License-Identifier: MIT
//
// Bundled presets (SPEC 8.1). They live inside the .clap, so the preset-discovery provider declares one location of
// kind PLUGIN (no path), lists each preset with a load key, and names the plug-in it belongs to. The host passes the
// load key back to clap.preset-load (Synth::loadPreset). User presets are the host's business (SPEC 8.3).
#include "plugins.h"
#include "synth.h"

#include <cstring>
#include <new>

namespace tpl
{

// Values in parameter-id order: Wave, Cutoff, Resonance, Filter env, Vibrato, Level, Attack, Decay, Sustain, Release.
// Keys are stored by hosts: keep them once released, even if you rename a preset.
const SynthPreset kSynthPresets[] = {
    {"warm-pad", "Warm Pad", {0, 0.42, 0.15, 0.2, 0.25, -14, 0.55, 0.6, 0.8, 0.6}},
    {"pluck-bass", "Pluck Bass", {1, 0.28, 0.45, 0.6, 0, -10, 0.05, 0.38, 0, 0.22}},
};
const uint32_t kSynthPresetCount = sizeof kSynthPresets / sizeof kSynthPresets[0];

namespace
{
const clap_preset_discovery_provider_descriptor_t kProvider = {CLAP_VERSION_INIT, "org.example.template-presets",
                                                               "Template presets", "Example"};

struct Provider
{
    clap_preset_discovery_provider_t clap;
    const clap_preset_discovery_indexer_t* indexer;
};

bool providerInit(const clap_preset_discovery_provider_t* p)
{
    const auto* indexer = static_cast<Provider*>(p->provider_data)->indexer;
    const clap_preset_discovery_location_t location = {CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT, "Template Synth",
                                                       CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr};
    return indexer->declare_location(indexer, &location);
}

void providerDestroy(const clap_preset_discovery_provider_t* p)
{
    delete static_cast<Provider*>(p->provider_data);
}

bool providerMetadata(const clap_preset_discovery_provider_t*, uint32_t kind, const char* location,
                      const clap_preset_discovery_metadata_receiver_t* receiver)
{
    if (kind != CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN || location)
        return false;
    const clap_universal_plugin_id_t synth = {"clap", kSynthDescriptor.id};
    for (uint32_t i = 0; i < kSynthPresetCount; ++i)
    {
        if (! receiver->begin_preset(receiver, kSynthPresets[i].name, kSynthPresets[i].key))
            break; // the host wants no more
        receiver->add_plugin_id(receiver, &synth); // only for Template Synth (a host lists it there alone)
        receiver->set_flags(receiver, CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT);
    }
    return true;
}

const void* providerExtension(const clap_preset_discovery_provider_t*, const char*)
{
    return nullptr;
}

uint32_t factoryCount(const clap_preset_discovery_factory_t*)
{
    return 1;
}

const clap_preset_discovery_provider_descriptor_t* factoryDescriptor(const clap_preset_discovery_factory_t*,
                                                                     uint32_t index)
{
    return index == 0 ? &kProvider : nullptr;
}

const clap_preset_discovery_provider_t* factoryCreate(const clap_preset_discovery_factory_t*,
                                                      const clap_preset_discovery_indexer_t* indexer, const char* id)
{
    if (! indexer || std::strcmp(id, kProvider.id) != 0)
        return nullptr;
    auto* p = new (std::nothrow) Provider{};
    if (! p)
        return nullptr;
    p->indexer = indexer;
    p->clap = {&kProvider, p, providerInit, providerDestroy, providerMetadata, providerExtension};
    return &p->clap;
}
} // namespace

const clap_preset_discovery_factory_t kPresetDiscoveryFactory = {factoryCount, factoryDescriptor, factoryCreate};

} // namespace tpl
