// SPDX-License-Identifier: MIT
//
// The checks, one group per SPEC topic. Each group makes its own instances, so a group can run in its own process.
#include "check.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstring>
#include <functional>
#include <map>
#include <optional>
#include <set>

namespace sp16plugins::check
{
namespace
{
using Values = std::vector<std::pair<clap_id, double>>;

void add(Session& s, Status st, const char* section, const std::string& id, const std::string& message)
{
    s.out.result(st, section, id, message);
}

bool writable(const clap_param_info_t& i)
{
    return ! (i.flags & (CLAP_PARAM_IS_READONLY | CLAP_PARAM_IS_BYPASS));
}

// A value that differs from the default: stepped parameters move one step, others 37 % of the way to an end.
double edited(const clap_param_info_t& i)
{
    if (i.flags & CLAP_PARAM_IS_STEPPED)
    {
        if (i.default_value + 1 <= i.max_value)
            return std::floor(i.default_value + 1);
        return std::ceil(std::max(i.min_value, i.default_value - 1));
    }
    if (i.max_value > i.default_value)
        return i.default_value + 0.37 * (i.max_value - i.default_value);
    return i.default_value - 0.37 * (i.default_value - i.min_value);
}

// The first parameter a host would edit: writable and automatable, else just writable.
std::optional<clap_param_info_t> editable(const std::vector<Instance::Param>& params)
{
    for (const auto& p : params)
        if (writable(p.info) && (p.info.flags & CLAP_PARAM_IS_AUTOMATABLE) && p.info.max_value > p.info.min_value)
            return p.info;
    for (const auto& p : params)
        if (writable(p.info) && p.info.max_value > p.info.min_value)
            return p.info;
    return std::nullopt;
}

// What an instrument plays, or what an effect is fed, over `length` seconds.
Scenario basic(const Instance& in, double length)
{
    Scenario sc;
    sc.length = frames(length);
    if (in.role == Role::Instrument)
    {
        const double step = length / 8;
        sc.on(0.01, 60, 1).on(step, 64, 2, 0.6).off(3 * step, 60, 1).on(4 * step, 67, 3, 1.0).off(5 * step, 64, 2);
        sc.off(6 * step, 67, 3);
    }
    else
        sc.signal(0, length);
    return sc;
}

std::unique_ptr<Instance> make(Session& s, const std::string& id, kit::Host::Offer offer = kit::Host::Offer::All)
{
    return Instance::create(s, id, offer);
}

// Renders on a fresh instance after `prepare` (main thread, inactive). False when anything failed (reported).
bool renderFresh(Session& s, const std::string& id, const Scenario& sc, const RenderOptions& opt, Audio& out,
                 const char* section, const std::function<bool(Instance&)>& prepare = {},
                 kit::Host::Offer offer = kit::Host::Offer::All)
{
    auto in = make(s, id, offer);
    if (! in)
        return false;
    if (prepare && ! prepare(*in))
        return false;
    out = render(*in, sc, opt);
    if (out.error)
    {
        add(s, Status::Fail, section, id, out.errorText + " (" + opt.blocks.name() + " blocks)");
        return false;
    }
    if (out.nonFinite)
    {
        add(s, Status::Fail, section, id, "output is not finite (NaN or infinity) at " + seconds(out.nonFiniteAt));
        return false;
    }
    return true;
}

std::string diffText(const Diff& d)
{
    return d.identical ? "bit-identical" : fmt("largest difference %.3g at %s", d.maxAbs, seconds(d.at).c_str());
}

struct Judge
{
    Status mismatch = Status::Fail;
    double failAbove = 0; // > 0: a difference up to this is a warning, a larger one `mismatch` (SPEC 3.2, 11.6)
};

// PASS when b matches a. Otherwise `mismatch`, unless two fresh renders of the reference already differ
// (randomness per instance): then b still fails when it differs clearly more than they do, sample by sample or in
// level (RMS over 1024 frames), and is not judged (WARN) when it does not.
void judgeSame(Session& s, const char* section, const std::string& id, const std::string& what, const Audio& a,
               const Audio& b, const std::function<bool(Audio&)>& again, Judge j = {})
{
    const Diff d = compare(a, b);
    if (d.maxAbs <= kSameTolerance)
    {
        add(s, Status::Pass, section, id, what + ": " + diffText(d));
        return;
    }
    Audio a2;
    if (again && again(a2))
    {
        const Diff noise = compare(a, a2);
        if (noise.maxAbs > kSameTolerance)
        {
            const Diff level = compareLevels(a, b), levelNoise = compareLevels(a, a2);
            const bool samples = d.maxAbs > 4 * noise.maxAbs && d.maxAbs > kClearDifference;
            const bool levels = level.maxAbs > 4 * levelNoise.maxAbs && level.maxAbs > kClearDifference;
            if (samples || levels)
                add(s, j.mismatch, section, id,
                    what + fmt(": two fresh instances differ (%.3g, level %.3g), but this differs clearly more "
                               "(%.3g at %s, level %.3g at %s)",
                               noise.maxAbs, levelNoise.maxAbs, d.maxAbs, seconds(d.at).c_str(), level.maxAbs,
                               seconds(level.at).c_str()));
            else
                add(s, Status::Warn, section, id,
                    what + ": not judged, two fresh instances given the same input already differ (" + diffText(noise) +
                        ")");
            return;
        }
    }
    const bool clear = j.failAbove <= 0 || d.maxAbs > j.failAbove;
    add(s, clear ? j.mismatch : Status::Warn, section, id,
        what + ": " + diffText(d) + fmt(" (tolerance %g", kSameTolerance) +
            (j.failAbove > 0 && ! clear ? fmt("; a warning up to %g)", j.failAbove) : std::string(")")));
}

// Whether a render is quiet from frame q on for longer than its last 0.25 s, which the host's final choke silences.
bool quietBeforeEnd(const Audio& a, uint64_t q)
{
    return q + frames(0.25) <= a.l.size();
}

// Whether the sound ends after an off at frame `off`: quiet before the end of the render, or quieter 0.5 to 1 s after
// the off than just before it.
bool releases(const Audio& a, uint64_t off, double thr)
{
    if (quietBeforeEnd(a, quietFrom(a, thr, off)))
        return true;
    return peak(a, off + frames(0.5), off + frames(1.0)) < peak(a, off > frames(0.1) ? off - frames(0.1) : 0, off);
}

bool isReverseDomain(const std::string& id)
{
    int labels = 0;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= id.size(); ++i)
        if (i == id.size() || id[i] == '.')
        {
            if (i == start)
                return false;
            ++labels;
            start = i + 1;
        }
        else if (! (std::isalnum(static_cast<unsigned char>(id[i])) || id[i] == '-' || id[i] == '_'))
            return false;
    return labels >= 2;
}

std::string versionText(const clap_version_t& v)
{
    return fmt("%u.%u.%u", v.major, v.minor, v.revision);
}

// The state of one instance, saved (main thread). False when it has no clap.state or save fails.
bool saveState(Instance& in, std::vector<uint8_t>& bytes, std::size_t chunk = SIZE_MAX)
{
    const auto* st = in.ext<clap_plugin_state_t>(CLAP_EXT_STATE);
    kit::OStream o(chunk);
    if (! st || ! st->save || ! st->save(in.plugin(), o.clap()))
        return false;
    bytes = o.data;
    return true;
}

// Loads a state and lets the plug-in finish the load (on_main_thread, its own threads) before anything else.
bool loadState(Instance& in, const std::vector<uint8_t>& bytes, std::size_t chunk = SIZE_MAX)
{
    const auto* st = in.ext<clap_plugin_state_t>(CLAP_EXT_STATE);
    kit::IStream i(bytes, chunk);
    const bool ok = st && st->load && st->load(in.plugin(), i.clap());
    in.settle();
    return ok;
}

// ---- Bundled presets (SPEC 8.1) -------------------------------------------------------------------------------

struct FoundPreset
{
    std::string name, key;
    std::vector<std::string> pluginIds; // clap ids only
    bool namesAny = false;
};

struct Indexer
{
    std::vector<clap_preset_discovery_location_t> locations;
    std::vector<std::string> names;
    std::vector<bool> hasPath;
};

struct Receiver
{
    std::vector<FoundPreset> presets;
    std::string error;
};

// The presets of the file's PLUGIN locations. `report` gets what is wrong with the providers (nothing when null).
std::vector<FoundPreset> discoverPresets(Session& s, const std::string& id,
                                         const std::function<void(Status, const std::string&)>& report)
{
    const auto note = [&](Status st, const std::string& text) {
        if (report)
            report(st, text);
    };
    std::vector<FoundPreset> found;
    const auto* factory = s.lib.presetFactory();
    const uint32_t providers = factory && factory->count && factory->get_descriptor && factory->create
                                   ? factory->count(factory)
                                   : 0;
    for (uint32_t i = 0; i < providers; ++i)
    {
        const auto* d = factory->get_descriptor(factory, i);
        if (! d || ! d->id)
        {
            note(Status::Fail, fmt("preset provider %u has no descriptor", i));
            continue;
        }
        Indexer idx;
        clap_preset_discovery_indexer_t indexer{};
        indexer.clap_version = CLAP_VERSION;
        indexer.name = "sp16plugins-check";
        indexer.vendor = "sp16plugins";
        indexer.url = "";
        indexer.version = "0.2.0";
        indexer.indexer_data = &idx;
        indexer.declare_filetype = [](const clap_preset_discovery_indexer_t*, const clap_preset_discovery_filetype_t* t) {
            return t != nullptr;
        };
        indexer.declare_location = [](const clap_preset_discovery_indexer_t* self, const clap_preset_discovery_location_t* l) {
            if (! l)
                return false;
            auto& x = *static_cast<Indexer*>(self->indexer_data);
            x.locations.push_back(*l);
            x.names.push_back(l->name ? l->name : "");
            x.hasPath.push_back(l->location != nullptr);
            return true;
        };
        indexer.declare_soundpack = [](const clap_preset_discovery_indexer_t*, const clap_preset_discovery_soundpack_t* p) {
            return p != nullptr;
        };
        indexer.get_extension = [](const clap_preset_discovery_indexer_t*, const char*) -> const void* { return nullptr; };
        const auto* provider = factory->create(factory, &indexer, d->id);
        if (! provider || ! provider->init || ! provider->get_metadata || ! provider->destroy)
        {
            note(Status::Fail, fmt("preset provider %s could not be created (or lacks init, get_metadata or destroy)", d->id));
            if (provider && provider->destroy)
                provider->destroy(provider);
            continue;
        }
        if (! provider->init(provider))
        {
            note(Status::Fail, fmt("preset provider %s: init returned false", d->id));
            provider->destroy(provider);
            continue;
        }
        for (std::size_t k = 0; k < idx.locations.size(); ++k)
        {
            const auto& l = idx.locations[k];
            if (l.kind == CLAP_PRESET_DISCOVERY_LOCATION_FILE)
            {
                note(Status::Info, fmt("provider %s declares a FILE location \"%s\" (SPEC 8.1: a host MAY support it; not "
                                       "checked)",
                                       d->id, idx.names[k].c_str()));
                continue;
            }
            if (l.kind != CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN)
                continue;
            if (idx.hasPath[k])
                note(Status::Fail,
                     fmt("provider %s: a PLUGIN location with a location string (CLAP: null for PLUGIN)", d->id));
            Receiver r;
            clap_preset_discovery_metadata_receiver_t rec{};
            rec.receiver_data = &r;
            rec.on_error = [](const clap_preset_discovery_metadata_receiver_t* self, int32_t, const char* msg) {
                static_cast<Receiver*>(self->receiver_data)->error = msg ? msg : "error";
            };
            rec.begin_preset = [](const clap_preset_discovery_metadata_receiver_t* self, const char* name, const char* key) {
                static_cast<Receiver*>(self->receiver_data)->presets.push_back({name ? name : "", key ? key : "", {}, false});
                return true;
            };
            rec.add_plugin_id = [](const clap_preset_discovery_metadata_receiver_t* self, const clap_universal_plugin_id_t* pid) {
                auto& list = static_cast<Receiver*>(self->receiver_data)->presets;
                if (list.empty() || ! pid)
                    return;
                list.back().namesAny = true;
                if (pid->abi && pid->id && std::strcmp(pid->abi, "clap") == 0)
                    list.back().pluginIds.push_back(pid->id);
            };
            rec.set_soundpack_id = [](const clap_preset_discovery_metadata_receiver_t*, const char*) {};
            rec.set_flags = [](const clap_preset_discovery_metadata_receiver_t*, uint32_t) {};
            rec.add_creator = [](const clap_preset_discovery_metadata_receiver_t*, const char*) {};
            rec.set_description = [](const clap_preset_discovery_metadata_receiver_t*, const char*) {};
            rec.set_timestamps = [](const clap_preset_discovery_metadata_receiver_t*, clap_timestamp, clap_timestamp) {};
            rec.add_feature = [](const clap_preset_discovery_metadata_receiver_t*, const char*) {};
            rec.add_extra_info = [](const clap_preset_discovery_metadata_receiver_t*, const char*, const char*) {};
            if (! provider->get_metadata(provider, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, &rec))
                note(Status::Fail, fmt("provider %s: get_metadata(PLUGIN) returned false", d->id));
            if (! r.error.empty())
                note(Status::Warn, fmt("provider %s reported an error: %s", d->id, r.error.c_str()));
            found.insert(found.end(), r.presets.begin(), r.presets.end());
        }
        provider->destroy(provider);
    }
    return found;
}

// SPEC 8.1: a host lists the presets that name this plug-in, and in a file with a single plug-in those that name none.
std::vector<FoundPreset> listed(Session& s, const std::string& id, const std::vector<FoundPreset>& found, int* named = nullptr,
                                int* none = nullptr, int* other = nullptr)
{
    const auto* plugins = s.lib.pluginFactory();
    const bool single = plugins && plugins->get_plugin_count && plugins->get_plugin_count(plugins) == 1;
    std::vector<FoundPreset> out;
    int n = 0, z = 0, o = 0;
    for (const auto& p : found)
    {
        if (std::find(p.pluginIds.begin(), p.pluginIds.end(), id) != p.pluginIds.end())
            ++n;
        else if (! p.namesAny)
        {
            ++z;
            if (! single)
                continue;
        }
        else
        {
            ++o;
            continue;
        }
        out.push_back(p);
    }
    if (named)
        *named = n, *none = z, *other = o;
    return out;
}

// Loads one of its own presets and lets the plug-in finish the load. False when from_location fails or reports an
// error through clap_host_preset_load.on_error (SPEC 8.1).
bool loadPreset(Instance& in, const std::string& key, std::string* why = nullptr, bool settle = true)
{
    const auto* l = in.ext<clap_plugin_preset_load_t>(CLAP_EXT_PRESET_LOAD, CLAP_EXT_PRESET_LOAD_COMPAT);
    if (! l || ! l->from_location)
    {
        if (why)
            *why = "no clap.preset-load from_location";
        return false;
    }
    in.host().presetErrors = 0;
    const bool ok = l->from_location(in.plugin(), CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, key.c_str());
    if (settle)
        in.settle();
    else
        in.pump();
    if (! ok)
    {
        if (why)
            *why = "from_location returned false";
        return false;
    }
    if (in.host().presetErrors.load() > 0)
    {
        if (why)
            *why = "from_location returned true but the plug-in reported an error (clap_host_preset_load.on_error)";
        return false;
    }
    return true;
}

// ---- The screen (SPEC 9) --------------------------------------------------------------------------------------

constexpr uint32_t kSentinelA = 0x13579BDFu, kSentinelB = 0x2468ACE0u, kCanary = 0xC0FFEE11u;

struct Surface
{
    uint16_t w, h, stride;
    std::vector<uint32_t> px; // stride * (h + 2): two guard rows
    Surface(uint16_t width, uint16_t height) : w(width), h(height), stride(static_cast<uint16_t>(width + 8))
    {
        px.assign(static_cast<std::size_t>(stride) * (h + 2u), kCanary);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                at(x, y) = (x + y) & 1 ? kSentinelA : kSentinelB;
    }
    uint32_t& at(int x, int y) { return px[static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x)]; }
    std::size_t unpainted() const
    {
        std::size_t n = 0;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
            {
                const uint32_t v = px[static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x)];
                n += v == ((x + y) & 1 ? kSentinelA : kSentinelB) ? 1 : 0;
            }
        return n;
    }
    // Pixels written outside the canvas: in the row padding (x >= width inside the stride), or past the last row.
    void outside(bool& padding, bool& past) const
    {
        padding = past = false;
        for (std::size_t i = 0; i < px.size(); ++i)
        {
            const std::size_t x = i % stride, y = i / stride;
            if ((x >= w || y >= h) && px[i] != kCanary)
                (y >= h ? past : padding) = true;
        }
        for (std::size_t i = static_cast<std::size_t>(stride) * h; i < px.size(); ++i)
            past = past || px[i] != kCanary;
    }
};

// Reports writes outside the canvas: past the last row fails (the surface ends there); the row padding a host allots
// is not the plug-in's to paint, a warning (SPEC 9.4).
bool checkOutside(Session& s, const std::string& id, const char* section, const std::string& what, Surface& sf,
                  bool& paddingWarned)
{
    bool padding, past;
    sf.outside(padding, past);
    if (padding && ! paddingWarned)
    {
        add(s, Status::Warn, "9.4", id, what + ": render wrote into the row padding (x >= width inside the stride)");
        paddingWarned = true;
    }
    if (past)
        add(s, Status::Fail, section, id, what + ": render wrote past the last row of the canvas");
    return ! past;
}

uint32_t nowMs()
{
    using namespace std::chrono;
    return static_cast<uint32_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

// 14.2 beyond one render: with a host that offers only clap.log and clap.params, open the screen, save and load a
// state, and load a preset, each also on a full host. A plug-in that uses a host extension without checking the
// pointer shows here: it fails (or crashes) only with the minimal host.
void minimalHostExtras(Session& s, const std::string& id)
{
    std::vector<std::string> worked, failed;
    const auto both = [&](const std::string& what, const std::function<bool(Instance&)>& op) {
        auto full = make(s, id);
        auto bare = make(s, id, kit::Host::Offer::LogAndParams);
        if (! full || ! bare || ! op(*full))
            return; // the full host's own failure is for the other groups to report
        (op(*bare) ? worked : failed).push_back(what);
    };
    const auto openScreen = [](Instance& in) {
        const void* p = in.plugin();
        if (const auto* scr = in.ext<sixteen_plugin_screen_t>(SIXTEEN_EXT_SCREEN))
        {
            if (scr->struct_size < sizeof(sixteen_plugin_screen_t) || ! scr->render)
                return false;
            uint16_t w = SIXTEEN_SCREEN_DEFAULT_WIDTH, h = SIXTEEN_SCREEN_DEFAULT_HEIGHT;
            if (scr->preferred_size && scr->preferred_size(p, &w, &h))
            {
                w = static_cast<uint16_t>(std::clamp<int>(w, 32, SIXTEEN_SCREEN_DEFAULT_WIDTH));
                h = static_cast<uint16_t>(std::clamp<int>(h, 32, SIXTEEN_SCREEN_DEFAULT_HEIGHT));
            }
            Surface sf(w, h);
            sixteen_screen_surface_t surface{sizeof surface, SIXTEEN_SCREEN_VERSION, sf.px.data(), w, h, sf.stride, 0, nowMs()};
            sixteen_screen_rect_t rects[SIXTEEN_SCREEN_MAX_DIRTY];
            if (scr->on_open)
                scr->on_open(p, w, h);
            scr->render(p, &surface, true, rects, SIXTEEN_SCREEN_MAX_DIRTY);
            const bool touched = scr->touch && scr->touch(p, SIXTEEN_TOUCH_DOWN, w / 4, h * 3 / 4);
            if (scr->touch)
                scr->touch(p, SIXTEEN_TOUCH_UP, w / 4, h * 3 / 4);
            const bool turned = scr->selector_turn && scr->selector_turn(p, 1);
            in.pump();
            if (touched || turned || in.host().redrawPending.exchange(false))
                scr->render(p, &surface, false, rects, SIXTEEN_SCREEN_MAX_DIRTY);
            if (scr->on_close)
                scr->on_close(p);
            return true;
        }
        if (const auto* v1 = in.ext<sixteen_plugin_screen_v1_t>(SIXTEEN_EXT_SCREEN_V1))
        {
            if (! v1->render)
                return false;
            Surface sf(SIXTEEN_SCREEN_V1_WIDTH, SIXTEEN_SCREEN_V1_HEIGHT);
            sixteen_screen_surface_v1_t surface{sf.px.data(), sf.w, sf.h, sf.stride, nowMs()};
            if (v1->on_open)
                v1->on_open(p);
            v1->render(p, &surface, true);
            if (v1->touch)
            {
                v1->touch(p, SIXTEEN_TOUCH_V1_DOWN, sf.w / 4, sf.h * 3 / 4);
                v1->touch(p, SIXTEEN_TOUCH_V1_UP, sf.w / 4, sf.h * 3 / 4);
            }
            if (v1->selector_turn)
                v1->selector_turn(p, 1);
            in.pump();
            v1->render(p, &surface, false);
            if (v1->on_close)
                v1->on_close(p);
            return true;
        }
        return false;
    };
    s.out.stage("14.2");
    both("its screen", openScreen);
    both("a state saved and loaded", [](Instance& in) {
        std::vector<uint8_t> bytes;
        return saveState(in, bytes) && loadState(in, bytes);
    });
    const auto presets = listed(s, id, discoverPresets(s, id, {}));
    if (! presets.empty() && ! presets.front().key.empty())
        both("a preset loaded", [&](Instance& in) { return loadPreset(in, presets.front().key); });
    std::string list;
    for (const auto& w : failed)
        list += (list.empty() ? "" : ", ") + w;
    if (! failed.empty())
        add(s, Status::Fail, "14.2", id, "with a host that offers only clap.log and clap.params, " + list +
                                             " fails where it works with a full host (SPEC 14.2: check each host "
                                             "extension pointer)");
    list.clear();
    for (const auto& w : worked)
        list += (list.empty() ? "" : ", ") + w;
    if (! worked.empty())
        add(s, Status::Pass, "14.2", id, "with a host that offers only clap.log and clap.params: " + list + " work");
}

bool samePorts(const Instance& a, const Instance& b)
{
    const auto same = [](const std::vector<kit::PortInfo>& x, const std::vector<kit::PortInfo>& y) {
        if (x.size() != y.size())
            return false;
        for (std::size_t i = 0; i < x.size(); ++i)
            if (x[i].channels != y[i].channels || x[i].flags != y[i].flags)
                return false;
        return true;
    };
    return a.dialect == b.dialect && a.notePort == b.notePort && a.legacyNotes == b.legacyNotes &&
           same(a.ports.in, b.ports.in) && same(a.ports.out, b.ports.out);
}
} // namespace

Scenario in2Scenario(Session& s, const std::string& id)
{
    auto probe = make(s, id);
    return probe ? basic(*probe, 1.0) : Scenario{};
}

// ---- 1: the library and its descriptors ---------------------------------------------------------------------------

void groupDiscover(Session& s)
{
    const auto* e = s.lib.entry();
    if (! clap_version_is_compatible(e->clap_version))
        add(s, Status::Fail, "1.1", "", "clap_entry has CLAP version " + versionText(e->clap_version));
    else if (e->clap_version.major == 1 && e->clap_version.minor < 2)
        add(s, Status::Fail, "1.1", "",
            "clap_entry was built for CLAP " + versionText(e->clap_version) + " (SPEC 1.1: CLAP 1.2)");
    else
        add(s, Status::Pass, "1.1", "", "clap_entry, CLAP " + versionText(e->clap_version));
    const auto* f = s.lib.pluginFactory();
    if (! f || ! f->get_plugin_count || ! f->get_plugin_descriptor || ! f->create_plugin)
    {
        add(s, Status::Fail, "1.1", "", "no plug-in factory (clap.plugin-factory)");
        return;
    }
    const uint32_t n = f->get_plugin_count(f);
    if (n == 0)
        add(s, Status::Fail, "1.1", "", "the factory has no plug-ins");
    std::set<std::string> ids;
    for (uint32_t i = 0; i < n; ++i)
    {
        const auto* d = f->get_plugin_descriptor(f, i);
        if (! d || ! d->id || ! *d->id)
        {
            add(s, Status::Fail, "1.1", "", fmt("descriptor %u is null or has no id", i));
            continue;
        }
        const std::string id = d->id;
        if (! ids.insert(id).second)
            add(s, Status::Fail, "1.1", id, "two descriptors with this id in one file");
        if (! clap_version_is_compatible(d->clap_version) || (d->clap_version.major == 1 && d->clap_version.minor < 2))
            add(s, Status::Fail, "1.1", id, "descriptor built for CLAP " + versionText(d->clap_version));
        if (! isReverseDomain(id))
            add(s, Status::Fail, "1.5", id, "the id is not a reverse-domain string (com.example.synth)");
        else
            add(s, Status::Pass, "1.5", id, "reverse-domain id");
        std::string features;
        for (auto p = d->features; p && *p; ++p)
            features += (features.empty() ? "" : " ") + std::string(*p);
        if (! d->name || ! *d->name)
            add(s, Status::Warn, "1.1", id, "the descriptor has no name");
        s.out.plugin(id, d->name ? d->name : "", features);
    }
    add(s, Status::Info, "1.1", "", fmt("%u plug-in(s) in the file", n));
    if (s.lib.presetFactory())
        add(s, Status::Info, "8.1", "", "the file has a preset discovery factory");
}

// ---- 3, 4.1, 6, 14: ports, parameters, remote controls, activation, the host extensions a plug-in may require -----

void groupBasics(Session& s, const std::string& id)
{
    s.out.stage("3");
    auto in = make(s, id);
    if (! in)
        return;
    const auto& ports = in->ports;
    const char* role = in->role == Role::Instrument ? "instrument" : in->role == Role::Effect ? "effect" : "other";
    add(s, Status::Info, "3", id,
        fmt("role %s; %zu audio input(s), %zu output(s); notes %s", role, ports.in.size(), ports.out.size(),
            in->dialect == CLAP_NOTE_DIALECT_CLAP   ? "CLAP dialect"
            : in->dialect == CLAP_NOTE_DIALECT_MIDI ? "MIDI dialect"
                                                    : "none"));

    // 3.3 audio ports, 3.4 / 3.5 the main output
    const char* outSection = in->role == Role::Effect ? "3.5" : "3.4";
    if (! in->hasPorts)
        add(s, Status::Fail, "3.3", id, "no clap.audio-ports (SPEC 3.3: MUST); checked with a legacy stereo fallback");
    else if (ports.failedGets)
        add(s, Status::Fail, "3.3", id,
            fmt("audio-ports.get returned false for %u port(s) below its count (checked as ports without channels)",
                ports.failedGets));
    else
        add(s, Status::Pass, "3.3", id, "clap.audio-ports; the main ports are IS_MAIN, else port 0");
    if (ports.out.empty())
        add(s, Status::Fail, outSection, id, "no audio output port");
    else
    {
        const auto& out = ports.out[static_cast<std::size_t>(in->mainOut)];
        if (out.channels == 1 || out.channels == 2)
            add(s, Status::Pass, outSection, id, fmt("main output \"%s\", %u channel(s)", out.name.c_str(), out.channels));
        else
            add(s, Status::Fail, outSection, id, fmt("main output has %u channels (1 or 2)", out.channels));
        if (ports.out.size() > 1)
            add(s, Status::Info, "3.3", id, fmt("%zu output ports; only the main one is heard", ports.out.size()));
    }
    // 3.4 / 3.5 inputs
    if (in->role == Role::Effect)
    {
        if (in->mainIn < 0)
            add(s, Status::Fail, "3.5", id, "an effect without a main audio input");
        else
        {
            const auto ch = ports.in[static_cast<std::size_t>(in->mainIn)].channels;
            add(s, ch == 1 || ch == 2 ? Status::Pass : Status::Fail, "3.5", id,
                fmt("main input with %u channel(s)%s", ch, ch == 1 ? " (fed (L + R) / 2)" : ""));
        }
        if (ports.in.size() > 1)
            add(s, Status::Info, "3.3", id, fmt("%zu other input(s), fed silence", ports.in.size() - 1));
    }
    else if (in->liveInput)
        add(s, Status::Pass, "3.9", id, "main input with instrument notes, silent auxiliary inputs");
    else if (! ports.in.empty())
        add(s, Status::Info, "3.4", id, fmt("an instrument with %zu audio input(s): fed silence with constant_mask set", ports.in.size()));

    // 4.1 notes
    if (in->role == Role::Instrument)
    {
        if (! in->dialect)
            add(s, Status::Fail, "4.1", id, "an instrument without a note input port in the CLAP or MIDI dialect");
        else if (in->legacyNotes)
            add(s, Status::Warn, "4.1", id,
                "no clap.note-ports: notes as CLAP events on port 0 (legacy; SPEC 4.1: plug-ins SHOULD have note ports)");
        else
            add(s, Status::Pass, "4.1", id,
                fmt(in->dialect == CLAP_NOTE_DIALECT_CLAP ? "note port %d supports the CLAP dialect: notes as CLAP events"
                                                          : "note port %d supports MIDI but not CLAP: notes as MIDI 1.0, channel 0",
                    in->notePort));
    }
    if (in->transpose)
        add(s, Status::Pass, "4.10", id, "org.sixteen.transpose/1 with a valid size, version and callback");

    // 6.1 parameters
    const auto* pext = in->ext<clap_plugin_params_t>(CLAP_EXT_PARAMS);
    std::vector<Instance::Param> params;
    std::set<clap_id> ids;
    if (! pext)
        add(s, Status::Info, "6.1", id, "no clap.params");
    else if (! pext->count || ! pext->get_info || ! pext->get_value)
        add(s, Status::Fail, "6.1", id, "clap.params without count, get_info or get_value");
    else
    {
        const uint32_t n = pext->count(in->plugin());
        int bad = 0;
        for (uint32_t i = 0; i < n && i < 100000; ++i)
        {
            clap_param_info_t info{};
            if (! pext->get_info(in->plugin(), i, &info))
            {
                add(s, Status::Fail, "6.1", id, fmt("params.get_info(%u) returned false (count is %u)", i, n));
                ++bad;
                continue;
            }
            info.name[sizeof info.name - 1] = '\0';
            if (info.id == CLAP_INVALID_ID || ! ids.insert(info.id).second)
            {
                add(s, Status::Fail, "6.1", id, fmt("parameter %u has id %u, invalid or used twice", i, info.id));
                ++bad;
            }
            if (! std::isfinite(info.min_value) || ! std::isfinite(info.max_value) || ! std::isfinite(info.default_value) ||
                info.min_value > info.max_value || info.default_value < info.min_value || info.default_value > info.max_value)
            {
                add(s, Status::Fail, "6.1", id,
                    fmt("parameter %u (%s): min %g, max %g, default %g (CLAP: finite, min <= default <= max)", info.id,
                        info.name, info.min_value, info.max_value, info.default_value));
                ++bad;
            }
            double v = 0;
            if (! pext->get_value(in->plugin(), info.id, &v))
            {
                add(s, Status::Fail, "6.1", id, fmt("params.get_value(%u) returned false", info.id));
                ++bad;
            }
            else if (! std::isfinite(v) || v < info.min_value - 1e-9 || v > info.max_value + 1e-9)
            {
                add(s, Status::Fail, "6.1", id, fmt("parameter %u (%s) has value %g outside %g..%g", info.id, info.name, v,
                                                    info.min_value, info.max_value));
                ++bad;
            }
            params.push_back({info, v});
        }
        int automatable = 0, readonly = 0, pageable = 0;
        for (const auto& p : params)
        {
            automatable += (p.info.flags & CLAP_PARAM_IS_AUTOMATABLE) ? 1 : 0;
            readonly += (p.info.flags & CLAP_PARAM_IS_READONLY) ? 1 : 0;
            pageable += (p.info.flags & CLAP_PARAM_IS_AUTOMATABLE) &&
                                ! (p.info.flags & (CLAP_PARAM_IS_HIDDEN | CLAP_PARAM_IS_READONLY))
                            ? 1
                            : 0;
        }
        if (! bad)
            add(s, Status::Pass, "6.1", id,
                fmt("%zu parameter(s) (%d automatable, %d read-only): ids unique, ranges and values valid", params.size(),
                    automatable, readonly));
        // 6.2 remote controls
        const auto* rc = in->ext<clap_plugin_remote_controls_t>(CLAP_EXT_REMOTE_CONTROLS, CLAP_EXT_REMOTE_CONTROLS_COMPAT);
        if (! rc)
            add(s, Status::Warn, "6.2", id,
                fmt("no clap.remote-controls (SPEC 6.2: SHOULD); a host offers the %d automatable, visible, writable "
                    "parameter(s), six per page (%d page(s))",
                    pageable, (pageable + 5) / 6));
        else
        {
            const uint32_t pages = rc->count ? rc->count(in->plugin()) : 0;
            std::set<clap_id> pageIds;
            int problems = 0;
            for (uint32_t i = 0; i < pages && i < 1000; ++i)
            {
                clap_remote_controls_page_t page{};
                if (! rc->get || ! rc->get(in->plugin(), i, &page))
                {
                    add(s, Status::Fail, "6.2", id, fmt("remote-controls.get(%u) returned false (count is %u)", i, pages));
                    ++problems;
                    continue;
                }
                page.page_name[sizeof page.page_name - 1] = '\0';
                if (! pageIds.insert(page.page_id).second)
                {
                    add(s, Status::Fail, "6.2", id, fmt("two remote-controls pages with page_id %u", page.page_id));
                    ++problems;
                }
                int used = 0;
                for (int k = 0; k < CLAP_REMOTE_CONTROLS_COUNT; ++k)
                {
                    const clap_id pid = page.param_ids[k];
                    if (pid == CLAP_INVALID_ID)
                        continue;
                    ++used;
                    if (! ids.count(pid))
                    {
                        add(s, Status::Fail, "6.2", id,
                            fmt("remote-controls page \"%s\" slot %d names parameter %u, which does not exist",
                                page.page_name, k + 1, pid));
                        ++problems;
                    }
                }
                if (used == 0)
                    add(s, Status::Warn, "6.2", id, fmt("remote-controls page \"%s\" has no parameters", page.page_name));
            }
            if (pages == 0)
                add(s, Status::Warn, "6.2", id, "clap.remote-controls with no pages");
            else if (! problems)
                add(s, Status::Pass, "6.2", id, fmt("%u remote-controls page(s); slots 1-6 go to the encoders", pages));
        }
    }

    // 3.2 activation, 3.6 latency
    if (in->activate())
    {
        add(s, Status::Pass, "3.2", id, "activate(44100, 1, 64)");
        if (in->ext<clap_plugin_latency_t>(CLAP_EXT_LATENCY))
            add(s, in->latency > 8192 ? Status::Warn : Status::Info, "3.6", id,
                fmt("reports %u frame(s) of latency%s", in->latency,
                    in->latency > 8192 ? " (SPEC 3.6: hosts compensate at least 8192)" : ""));
        if (in->ext<clap_plugin_tail_t>(CLAP_EXT_TAIL))
            add(s, Status::Info, "11.3", id,
                in->tail >= 0x7fffffffu ? std::string("reports an infinite tail: a host never stops it on TAIL")
                                        : fmt("reports a tail of %u frame(s)", in->tail));
        in->deactivate();
    }
    in.reset();

    // A plain render with the full host.
    if (auto i2 = make(s, id))
    {
        const Audio a = render(*i2, basic(*i2, 1.0));
        if (a.error)
            add(s, Status::Fail, a.errorSection, id, a.errorText);
        else if (a.nonFinite)
            add(s, Status::Fail, "3", id, "output is not finite (NaN or infinity) at " + seconds(a.nonFiniteAt));
        else
            add(s, Status::Info, "3", id, fmt("1 s render: %llu process calls, peak %.3g", static_cast<unsigned long long>(a.calls), peak(a)));
    }

    // 14.2: a host that offers only clap.log and clap.params; 14.3: other host name, vendor, url and version strings.
    const Scenario plain = in2Scenario(s, id);
    Audio full, strings;
    if (renderFresh(s, id, plain, {}, full, "14.2"))
    {
        const auto again = [&](Audio& o) { return renderFresh(s, id, plain, {}, o, "14.2"); };
        s.out.stage("14.2");
        auto ref = make(s, id);
        auto bare = make(s, id, kit::Host::Offer::LogAndParams);
        if (ref && bare)
        {
            const bool same = samePorts(*ref, *bare);
            ref.reset();
            const Audio b = render(*bare, plain);
            bare.reset();
            if (b.error)
                add(s, Status::Fail, "14.2", id, "with a host that offers only clap.log and clap.params: " + b.errorText);
            else if (b.nonFinite)
                add(s, Status::Fail, "14.2", id, "with a host that offers only clap.log and clap.params the output is not "
                                                 "finite at " + seconds(b.nonFiniteAt));
            else if (! same) // a plug-in may adapt its ports to the host's extensions; then only "it renders" is judged
                add(s, Status::Info, "14.2", id,
                    "with a host that offers only clap.log and clap.params it offers other audio or note ports (or "
                    "another note dialect): it renders, the sound is not compared");
            else
                judgeSame(s, "14.2", id, "with a host that offers only clap.log and clap.params it sounds the same", full,
                          b, again);
        }
        minimalHostExtras(s, id);
        s.out.stage("14.3");
        if (renderFresh(s, id, plain, {}, strings, "14.3", {}, kit::Host::Offer::OtherStrings))
            judgeSame(s, "14.3", id, "with other host name, vendor, url and version strings it sounds the same", full,
                      strings, again);
    }

    // 3.7: any number of instances, never activated, state-only, destroyed and made again from state at any time,
    // and two processed block by block in turn on one audio thread, each as it sounds alone.
    s.out.stage("3.7");
    {
        std::vector<std::unique_ptr<Instance>> many;
        for (int i = 0; i < 6; ++i)
            if (auto x = make(s, id))
                many.push_back(std::move(x));
        bool ok = many.size() == 6;
        std::unique_ptr<Instance> again;
        Scenario sc;
        if (ok)
        {
            sc = basic(*many[0], 0.5);
            ok = ! render(*many[0], sc, {Blocks{}, false, true}).error; // stays active while the others come and go
            std::vector<uint8_t> saved;
            const bool hasState = many[1]->ext<clap_plugin_state_t>(CLAP_EXT_STATE) != nullptr;
            if (hasState) // a state-only instance
                ok = saveState(*many[1], saved) && loadState(*many[1], saved) && ok;
            many[2].reset(); // destroyed, never activated
            again = make(s, id);
            if (again && hasState)
                ok = loadState(*again, saved) && ok;
            ok = ok && again && ! render(*many[3], sc).error;
            many[0]->deactivate();
        }
        // Two that have not played before (a plug-in may keep state across deactivate): one made again from state.
        auto other = ok ? make(s, id) : nullptr;
        Audio solo;
        if (ok && other && renderFresh(s, id, sc, {}, solo, "3.7"))
        {
            const auto both = renderTogether({other.get(), again.get()}, sc);
            if (both[0].error || both[1].error)
                ok = false;
            else
            {
                const Diff d0 = compare(solo, both[0]), d1 = compare(solo, both[1]);
                judgeSame(s, "3.7", id, "two instances processed block by block in turn sound as one does alone", solo,
                          d0.maxAbs >= d1.maxAbs ? both[0] : both[1],
                          [&](Audio& o) { return renderFresh(s, id, sc, {}, o, "3.7"); });
            }
        }
        many.clear();
        again.reset();
        other.reset();
        add(s, ok ? Status::Pass : Status::Fail, "3.7", id,
            ok ? "six instances at once: one playing, one state-only, one destroyed unused, one made again from state"
               : "fails with several instances (never activated, state-only, made again from state, or two processing)");
    }
}

// ---- 3.2: the same output whatever the block sizes ---------------------------------------------------------------

void groupBlocks(Session& s, const std::string& id)
{
    s.out.stage("3.2");
    auto probe = make(s, id);
    if (! probe)
        return;
    Scenario sc;
    sc.length = frames(0.8);
    if (probe->role == Role::Instrument)
    {
        // Notes on frames that fall inside blocks; one with an id and one without.
        sc.events.push_back({101, Ev::NoteOn, 60, 1, 0.8});
        sc.events.push_back({1234, Ev::NoteOn, 64, -1, 0.7});
        sc.events.push_back({12000, Ev::NoteOff, 60, 1});
        sc.events.push_back({12000, Ev::NoteOn, 60, 4, 0.5}); // same-frame retrigger, in the middle of a 64-frame block
        sc.events.push_back({15001, Ev::NoteOn, 67, 3, 0.9});
        sc.events.push_back({18001, Ev::NoteOff, 60, 4});
        sc.events.push_back({20000, Ev::NoteOff, 64, -1});
        sc.events.push_back({30000, Ev::NoteOff, -1, -1});
    }
    else
        sc.signal(0, 0.8);
    if (const auto p = editable(probe->params()))
    {
        // A host edit inside a block, inside a gesture (SPEC 6.1, 6.4).
        sc.events.push_back({7000, Ev::GestureBegin, -1, -1, 0, p->id});
        sc.events.push_back({7000, Ev::Param, -1, -1, edited(*p), p->id});
        sc.events.push_back({7040, Ev::GestureEnd, -1, -1, 0, p->id});
    }
    probe.reset();

    RenderOptions ref;
    Audio a;
    if (! renderFresh(s, id, sc, ref, a, "3.2"))
        return;
    if (peak(a) < kSounding)
        add(s, Status::Warn, "3.2", id, "the test scenario is silent, so the comparison proves little");
    const auto again = [&](Audio& out) { return renderFresh(s, id, sc, ref, out, "3.2"); };
    const Blocks variants[] = {{Blocks::Ones}, {Blocks::Fixed, 37}, {Blocks::Random, 64, 1}, {Blocks::Random, 64, 7},
                               {Blocks::Cycle}};
    for (const auto& v : variants)
    {
        RenderOptions o;
        o.blocks = v;
        Audio b;
        if (! renderFresh(s, id, sc, o, b, "3.2"))
            continue;
        // SPEC 3.2: a plug-in MUST accept 1 to 64 frames and time by frames, so its output does not depend on how a host
        // splits blocks (within floating-point rounding): a clear difference fails, a small one is a warning.
        judgeSame(s, "3.2", id, v.name() + " blocks against 64-frame blocks", a, b, again, {Status::Fail, kClearDifference});
    }
}

// ---- 4: notes -----------------------------------------------------------------------------------------------------

namespace
{
// Another key for a roll or a chord, n semitones from `key`.
int away(int key, int n)
{
    return key + n <= 127 ? key + n : key - n;
}

// The key whose notes are judged when key 60 is silent: the first of the plug-in's named pads that sounds (SPEC 4.11),
// else 36, where the pads begin, else still 60.
int padKey(Session& s, const std::string& id, bool clap, double thr)
{
    auto in = make(s, id);
    if (! in)
        return 60;
    auto keys = in->namedKeys();
    in.reset();
    keys.resize(std::min<std::size_t>(keys.size(), 16));
    keys.push_back(36);
    for (const int key : keys)
    {
        Scenario one;
        one.playing = false;
        one.length = frames(1.1);
        one.on(0.05, key, clap ? 1 : -1).off(1.05, key, clap ? 1 : -1);
        Audio a;
        if (! renderFresh(s, id, one, {}, a, "4.4"))
            return 60;
        if (peak(a) > thr)
            return key;
    }
    return 60;
}

// A host-generated roll at 120 bpm. Release each strike before its same-frame replacement. One key stops early.
void checkRoll(Session& s, const std::string& id, bool clap, int key, double thr, double slack)
{
    Scenario roll;
    roll.playing = false;
    const auto note = [clap](int n) { return clap ? n : -1; };
    const int other = away(key, 4);
    double t = 0.05;
    roll.on(t, key, note(1)).on(t, other, note(2), 0.6);
    t += 0.125; // 1/16
    roll.off(t, key, note(1)).off(t, other, note(2)).on(t, key, note(3)).on(t, other, note(4), 0.6);
    t += 1.0 / 12; // 1/16 triplet
    roll.off(t, key, note(3)).off(t, other, note(4)).on(t, key, note(5));
    t += 0.03125; // 1/64
    roll.off(t, key, note(5)).on(t, key, note(6));
    t += 0.03125;
    roll.off(t, key, note(6));
    roll.length = frames(t + slack + 1.0);

    Audio a;
    if (! renderFresh(s, id, roll, {}, a, "4.4"))
        return;
    const uint64_t end = frames(t);
    const std::string what = clap ? "two-key roll (CLAP)" : "two-key roll (MIDI)";
    if (peak(a, 0, end) <= thr)
        add(s, Status::Skip, "4.4", id, what + " was silent, so releases are not judged");
    else if (quietBeforeEnd(a, quietFrom(a, thr, end)))
        add(s, Status::Pass, "4.4", id, what + " ends after the individual offs");
    else
    {
        // A dense roll can have a longer tail than a single note. Only blame a missed release if the same roll
        // becomes quiet with an extra all-notes-off, and the two renders agree up to that event.
        roll.off(t, -1, -1);
        Audio control;
        if (! renderFresh(s, id, roll, {}, control, "4.4"))
            return;
        if (compare(a, control, 0, end).maxAbs <= kSameTolerance &&
            quietFrom(control, thr, end) + frames(0.5) <= roll.length)
            add(s, Status::Fail, "4.4", id, what + " keeps sounding after individual offs but ends with all-notes-off");
        else
            add(s, Status::Skip, "4.4", id, what + " has a long tail or varies between renders, so releases are not judged");
    }
}

// How far a render of `sc` has to differ from `a` to differ audibly: more than two fresh instances do given the same
// input. Negative when those already differ (randomness per instance), so that "no difference" proves nothing.
double differs(Session& s, const std::string& id, const Scenario& sc, const Audio& a, const char* section)
{
    Audio again;
    if (! renderFresh(s, id, sc, {}, again, section))
        return -kSameTolerance;
    const double noise = compare(a, again).maxAbs;
    return noise > kSameTolerance ? -4 * noise : kSameTolerance;
}

// SPEC 4.4: a second note-on for a held key is a new note, which a monophonic plug-in strikes again. A polyphonic one
// adds a voice, so its output always changes. Where nothing changes, the missing strike is a warning, but only for a
// sound that decays while held: a strike of a steady sound with no attack to speak of cannot be told from none.
void checkRetrigger(Session& s, const std::string& id, bool clap, int key, double thr)
{
    const auto note = [clap](int n) { return clap ? n : -1; };
    Scenario once;
    once.playing = false;
    once.length = frames(1.1);
    once.on(0.05, key, note(1)).off(1.0, key, note(1));
    Scenario twice = once;
    twice.on(0.55, key, note(2)).off(1.0, key, note(2));
    Audio a, b;
    if (! renderFresh(s, id, once, {}, a, "4.4") || ! renderFresh(s, id, twice, {}, b, "4.4"))
        return;
    const std::string what = std::string("a second note-on for a held key") + (clap ? "" : " (MIDI)");
    const double before = peak(a, frames(0.45), frames(0.55));
    if (before <= thr)
    {
        add(s, Status::Skip, "4.4", id, what + ": the first note has died away by then, so the strike is not judged");
        return;
    }
    const double least = differs(s, id, once, a, "4.4");
    const double d = compare(a, b, frames(0.55), frames(1.0)).maxAbs;
    if (d > std::fabs(least))
        add(s, Status::Pass, "4.4", id, what + " strikes again");
    else if (least < 0)
        add(s, Status::Skip, "4.4", id, what + ": two fresh instances differ as much, so the strike is not judged");
    else if (peak(a, frames(0.05), frames(0.15)) < 1.5 * before)
        add(s, Status::Skip, "4.4", id, what + " changes nothing, but the sound is steady, so the strike is not judged");
    else
        add(s, Status::Warn, "4.4", id,
            what + " changes nothing (SPEC 4.4: it is a new note, which SHOULD strike again even in a monophonic plug-in)");
}

// The magnitudes of kFrame samples from `from` on, under a Hann window.
constexpr std::size_t kFrame = 4096;
std::vector<double> spectrum(const std::vector<float>& x, std::size_t from)
{
    const double pi = std::acos(-1.0);
    std::vector<std::complex<double>> f(kFrame);
    for (std::size_t i = 0, j = 0; i < kFrame; ++i)
    {
        f[j] = x[from + i] * (0.5 - 0.5 * std::cos(2 * pi * static_cast<double>(i) / kFrame));
        std::size_t bit = kFrame / 2;
        for (; j & bit; bit /= 2)
            j ^= bit;
        j |= bit;
    }
    for (std::size_t half = 1; half < kFrame; half *= 2)
        for (std::size_t k = 0; k < half; ++k)
        {
            const auto turn = std::polar(1.0, -pi * static_cast<double>(k) / static_cast<double>(half));
            for (std::size_t i = k; i < kFrame; i += 2 * half)
            {
                const auto odd = f[i + half] * turn;
                f[i + half] = f[i] - odd;
                f[i] += odd;
            }
        }
    std::vector<double> out(kFrame / 2);
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i] = std::abs(f[i]);
    return out;
}

// How well the lines of a sound's spectrum stay where they are from one 93 ms frame to the next, 0 to 1: each bin
// against the 25 around it, compared between frames. Tones hold their places, also those of a chord whose wave does not
// repeat (dim7 and min11 chords of saws: 0.9, thickly detuned ones 0.4 and more). The peaks of noise move each time
// (white and filtered noise: under 0.1, a 20 Hz band of it up to 0.3).
double steadyLines(const std::vector<float>& x, std::size_t from)
{
    std::vector<double> before, beforeLine;
    double loudBefore = 0, sum = 0;
    int pairs = 0;
    for (std::size_t frame = 0; frame < 8 && from + (frame + 1) * kFrame <= x.size(); ++frame)
    {
        const auto now = spectrum(x, from + frame * kFrame);
        const double loud = *std::max_element(now.begin(), now.end());
        std::vector<double> line(now.size()), around(now.size());
        for (std::size_t i = 0; i < now.size(); ++i)
        {
            const std::size_t lo = i > 12 ? i - 12 : 0, hi = std::min(now.size() - 1, i + 12);
            for (std::size_t k = lo; k <= hi; ++k)
                around[i] += now[k] / static_cast<double>(hi - lo + 1);
            line[i] = around[i] > 0 ? now[i] / around[i] : 0;
        }
        if (frame > 0)
        {
            if (loud < 0.01 * loudBefore) // it has died away
                break;
            double n = 0, a = 0, b = 0, aa = 0, bb = 0, ab = 0;
            for (std::size_t i = 2; i < now.size(); ++i)
                if (around[i] > 0.003 * loud && before[i] > 0.003 * loudBefore)
                {
                    n += 1, a += beforeLine[i], b += line[i];
                    aa += beforeLine[i] * beforeLine[i], bb += line[i] * line[i], ab += beforeLine[i] * line[i];
                }
            const double spread = (n * aa - a * a) * (n * bb - b * b);
            if (n >= 8 && spread > 0)
            {
                sum += (n * ab - a * b) / std::sqrt(spread);
                ++pairs;
            }
        }
        before = around, beforeLine = line, loudBefore = loud;
    }
    return pairs ? sum / pairs : 0;
}

// Whether a sound has pitches to move. Either some lag up to 46 ms, past the first zero of its autocorrelation, brings
// the wave back, or the lines of its spectrum stay in place. Noise does neither.
bool pitched(const Audio& a, double thr)
{
    constexpr std::size_t kWindow = 2048;
    std::size_t from = 0;
    while (from < a.l.size() && std::max(std::fabs(a.l[from]), std::fabs(a.r[from])) <= thr)
        ++from;
    if (from + 2 * kWindow > a.l.size())
        return true; // too little of it to tell
    std::vector<double> x(2 * kWindow);
    const auto take = [&](const std::vector<float>& side) {
        double mean = 0, energy = 0;
        for (std::size_t i = 0; i < x.size(); ++i)
            mean += side[from + i] / static_cast<double>(x.size());
        for (std::size_t i = 0; i < x.size(); ++i)
        {
            x[i] = side[from + i] - mean;
            energy += x[i] * x[i];
        }
        return energy;
    };
    const double right = take(a.r);
    if (take(a.l) < right) // the louder side
        take(a.r);
    double first = 0;
    for (std::size_t i = 0; i < kWindow; ++i)
        first += x[i] * x[i];
    double later = first;
    bool crossed = false;
    for (std::size_t lag = 1; lag <= kWindow; ++lag)
    {
        double sum = 0;
        for (std::size_t i = 0; i < kWindow; ++i)
            sum += x[i] * x[i + lag];
        later += x[lag + kWindow - 1] * x[lag + kWindow - 1] - x[lag - 1] * x[lag - 1];
        crossed = crossed || sum <= 0;
        if (crossed && later > 1e-3 * first && sum > 0.6 * std::sqrt(first * later))
            return true;
    }
    return steadyLines(a.l, from) > 0.3 || steadyLines(a.r, from) > 0.3;
}

// SPEC 4.10, for an instrument that takes the host's track transpose itself. The transport is stopped, so what the
// value does to the plug-in's own sequence is not checked. A host changes the value between two blocks, so each render
// with a change is compared with one that splits its block at the same frame: a plug-in that does some work once per
// block (SPEC 3.2 judges that) must not pass for one that follows the value, or for one that bends a sounding note.
void checkTranspose(Session& s, const std::string& id, bool clap, int key, double thr, bool quiet, double slack)
{
    s.out.stage("4.10");
    const auto note = [clap](int n) { return clap ? n : -1; };
    Scenario one;
    one.playing = false;
    one.length = frames(1.5);
    one.on(0.05, key, note(1)).off(1.05, key, note(1));
    const uint64_t off = frames(1.05);

    // The value 0, also set on the main thread while inactive (10.3), against a host that never calls.
    RenderOptions without;
    without.transpose = false;
    const auto never = [&](Audio& o) { return renderFresh(s, id, one, without, o, "4.10"); };
    const auto early = [](Instance& in) {
        if (in.transpose)
            in.transpose->set_transpose(in.plugin(), 0);
        return true;
    };
    Audio none, zero;
    if (! never(none) || ! renderFresh(s, id, one, {}, zero, "4.10", early))
        return;
    const std::string zeroText = "set_transpose(0) changes nothing";
    if (compare(none, zero).identical)
        add(s, Status::Pass, "4.10", id, zeroText + ": bit-identical");
    else if (Audio none2; never(none2) && ! compare(none, none2).identical)
        judgeSame(s, "4.10", id, zeroText, none, zero, never);
    else
        add(s, Status::Fail, "4.10", id,
            "set_transpose(0) changes the sound: " + diffText(compare(none, zero)) + " (it must match bit for bit)");

    // A fifth up, or a fourth down where that changes nothing. Not an octave: an instrument may bring a pitch back into
    // its range by octaves, or play the highest one it has.
    const int fifth = 7, fourth = -5;

    // The value is not saved: the bytes of clap.state, or without it the parameter values a host saves (7.2). This
    // needs no sound.
    const auto saved = [&](int semitones, std::vector<uint8_t>& bytes) {
        Scenario sc = one;
        if (semitones != 0)
            sc.transpose(0.02, semitones);
        auto in = make(s, id);
        if (! in || render(*in, sc).error)
            return false;
        if (in->ext<clap_plugin_state_t>(CLAP_EXT_STATE))
            return saveState(*in, bytes);
        for (const auto& p : in->params())
            if (! (p.info.flags & CLAP_PARAM_IS_READONLY))
            {
                const auto* v = reinterpret_cast<const uint8_t*>(&p.value);
                bytes.insert(bytes.end(), v, v + sizeof p.value);
            }
        return true;
    };
    std::vector<uint8_t> plain, again, after;
    if (! saved(0, plain) || ! saved(0, again) || ! saved(fifth, after))
        add(s, Status::Fail, "4.10", id, "the state could not be saved after a render with set_transpose");
    else if (plain != again)
        add(s, Status::Skip, "4.10", id,
            "two saves after the same render differ, so whether the value is saved is not judged");
    else
        add(s, plain == after ? Status::Pass : Status::Fail, "4.10", id,
            fmt("set_transpose(%d) ", fifth) +
                (plain == after ? "leaves the saved state the same bytes: the value is not saved"
                                : "changes the saved state (the value is the host's, never saved)"));

    if (peak(zero, 0, off) <= thr)
    {
        add(s, Status::Skip, "4.10", id, "a single note is silent, so what a transpose does to it is not judged");
        return;
    }

    // The next note.
    Scenario ref = one;
    ref.split(0.02);
    Audio base;
    if (! renderFresh(s, id, ref, {}, base, "4.10"))
        return;
    const double least = differs(s, id, ref, base, "4.10");
    int semitones = fifth;
    Diff d;
    for (const int v : {fifth, fourth})
    {
        Scenario up = one;
        up.transpose(0.02, v);
        Audio shifted;
        if (! renderFresh(s, id, up, {}, shifted, "4.10"))
            return;
        d = compare(base, shifted);
        if (d.maxAbs > std::fabs(least))
        {
            semitones = v;
            break;
        }
    }
    const std::string both = fmt("set_transpose(%d) and set_transpose(%d)", fifth, fourth);
    if (d.maxAbs > std::fabs(least))
        add(s, Status::Pass, "4.10", id, fmt("set_transpose(%d) changes the next note: ", semitones) + diffText(d));
    else if (least < 0)
        add(s, Status::Skip, "4.10", id, "two fresh instances differ as much as with " + both + ": not judged");
    else if (! pitched(base, thr))
        add(s, Status::Warn, "4.10", id,
            both + " do not change the next note, but it has no clear pitch, so the value may have nothing to move");
    else
        add(s, Status::Fail, "4.10", id,
            both + " do not change the next note: " + diffText(d) + " (the value adds to its pitch)");

    // A change while the note sounds: it goes on at its own pitch, and its off, which names the key of its note-on,
    // still ends it. In CLAP by its id, and in both dialects by its key.
    for (const int32_t n : {note(1), int32_t{-1}})
    {
        Scenario held;
        held.playing = false;
        held.length = frames(1.05 + slack + 1.0);
        held.on(0.05, key, n).off(1.05, key, n);
        Scenario moved = held;
        held.split(0.5);
        moved.transpose(0.5, semitones);
        Audio h, m;
        if (! renderFresh(s, id, held, {}, h, "4.10") || ! renderFresh(s, id, moved, {}, m, "4.10"))
            return;
        const std::string what = fmt("set_transpose(%d) while a note sounds", semitones) +
                                 (clap ? n >= 0 ? " (released by id)" : " (released by key)" : " (MIDI)");
        bool ok = true;
        if (peak(h, frames(0.95), off) > thr && peak(m, frames(0.95), off) <= thr)
        {
            add(s, Status::Fail, "4.10", id, what + " silences it (notes already sounding go on)");
            ok = false;
        }
        else if (least > 0 && compare(h, m, 0, off).maxAbs > least)
            add(s, Status::Warn, "4.10", id,
                what + " changes it: " + diffText(compare(h, m, 0, off)) +
                    " (notes already sounding keep their pitch; a held arpeggio or sequence may have started new ones)");
        if (quiet && quietBeforeEnd(h, quietFrom(h, thr, off)) && quietFrom(m, thr, off) > off + frames(slack))
        {
            add(s, Status::Fail, "4.10", id, what + ": its off no longer ends it (an off names the key of its note-on)");
            ok = false;
        }
        if (ok)
            add(s, Status::Pass, "4.10", id,
                what + (quiet ? ": it goes on and its off ends it" : ": it goes on (the release is not judged)"));
        if (! clap)
            break;
    }
}
} // namespace

void groupNotes(Session& s, const std::string& id)
{
    s.out.stage("4");
    auto probe = make(s, id);
    if (! probe)
        return;
    if (probe->role != Role::Instrument || ! probe->dialect)
    {
        add(s, Status::Skip, "4", id, "not an instrument with a note port");
        return;
    }
    const bool clap = probe->dialect == CLAP_NOTE_DIALECT_CLAP;
    const bool transposes = probe->transpose != nullptr;
    probe.reset();
    const char* dialect = clap ? "" : " (MIDI)";

    // The transport stays stopped, so a plug-in with its own sequencer plays only the notes it is sent.
    // How quiet the plug-in is without notes, and how a single note ends.
    Scenario idle;
    idle.playing = false;
    idle.length = frames(0.5);
    Audio silent;
    if (! renderFresh(s, id, idle, {}, silent, "4"))
        return;
    const double idlePeak = peak(silent);
    if (idlePeak > 1e-2)
    {
        add(s, Status::Skip, "4", id,
            fmt("not quiet without notes and with the transport stopped (peak %.3g): release checks not judged", idlePeak));
        return;
    }
    const double thr = std::max(1e-4, 4 * idlePeak);

    s.out.stage("4.4");
    const uint64_t off1 = frames(1.05);
    Scenario one;
    Audio a;
    const auto single = [&](int k) {
        one = {};
        one.playing = false;
        one.length = frames(11.05);
        one.on(0.05, k, clap ? 1 : -1).off(1.05, k, clap ? 1 : -1);
        return renderFresh(s, id, one, {}, a, "4.4");
    };
    if (! single(60))
        return;
    // Key 60 is the track's pitch 0 (SPEC 4.3), but drum pads sit on keys 36 to 51 (4.11).
    const int key = peak(a) > thr ? 60 : padKey(s, id, clap, thr);
    if (key != 60)
    {
        add(s, Status::Info, "4", id, fmt("key 60 is silent%s: the checks of notes play key %d", dialect, key));
        if (! single(key))
            return;
    }
    const int key2 = away(key, 4), key3 = away(key, 7);
    const bool sustains = peak(a, frames(0.95), off1) > thr;
    const uint64_t q = quietFrom(a, thr, off1);
    const bool quiet = quietBeforeEnd(a, q);
    const double release = quiet ? static_cast<double>(q - off1) / kRate : 0;
    if (quiet)
        add(s, Status::Info, "4", id,
            fmt("a single note %s while held and is quiet %.3f s after its off%s", sustains ? "sounds" : "has died away",
                release, dialect));
    else if (sustains && ! releases(a, off1, thr))
        add(s, Status::Fail, "4.4", id,
            fmt("a single note does not end after its off%s: 0.5-1 s after it the level is %.3g, %.3g just before it "
                "(the release-time checks are skipped; the all-notes-off and choke checks run)",
                dialect, peak(a, off1 + frames(0.5), off1 + frames(1.0)), peak(a, off1 - frames(0.1), off1)));
    else
        add(s, Status::Warn, "4.4", id,
            std::string("a single note is not quiet within 10 s of its off") + dialect +
                " (a long tail?): the release-time checks are skipped");
    // Notes summed take longer to fall below the threshold than one, and an internal reverb rings with them: twice the
    // single note's release, plus 0.5 s (2 s when that is unknown).
    const double slack = quiet ? 2 * release + 0.5 : 2.0;

    if (quiet && clap)
    {
        // 4.4: an off with -1 releases by key just as an off with the note's id does (a plug-in may use the id for
        // more than the release, so the time to quiet is compared, not the samples).
        Scenario b = one;
        b.events.clear();
        b.on(0.05, key, -1).off(1.05, key, -1);
        Audio bb;
        if (renderFresh(s, id, b, {}, bb, "4.4"))
        {
            const uint64_t qb = quietFrom(bb, thr, off1);
            const double rb = static_cast<double>(qb - off1) / kRate;
            const bool ok = quietBeforeEnd(bb, qb) && std::fabs(rb - release) <= 0.05 + 0.25 * release;
            add(s, ok ? Status::Pass : Status::Fail, "4.4", id,
                quietBeforeEnd(bb, qb)
                    ? fmt("a note with id -1 released by key is quiet %.3f s after its off, one released by its id %.3f s", rb,
                          release)
                    : std::string("a note with id -1 is not released by an off with its key and id -1"));
        }

        // Two notes of one key, released by id.
        const double off11 = 0.8 + release + 0.4;
        Scenario two;
        two.playing = false;
        two.length = frames(off11 + slack + 1.0);
        two.on(0.05, key, 10).on(0.30, key, 11).off(0.80, key, 10).off(off11, key, 11);
        Audio t;
        if (renderFresh(s, id, two, {}, t, "4.4"))
        {
            if (sustains)
            {
                const double p = peak(t, frames(off11 - 0.2), frames(off11));
                add(s, p > thr ? Status::Pass : Status::Fail, "4.4", id,
                    p > thr ? "two notes of one key: the off of one (by id) leaves the other sounding"
                            : "two notes of one key: the off with note_id 10 also silenced note 11");
            }
            else
                add(s, Status::Skip, "4.4", id, "two notes of one key: the note dies away while held, so release by id is not judged");
            const uint64_t tq = quietFrom(t, thr, frames(off11));
            add(s, tq <= frames(off11 + slack) ? Status::Pass : Status::Fail, "4.4", id,
                tq <= frames(off11 + slack) ? "two notes of one key: both end after their offs"
                                            : "two notes of one key, released by id: still sounding " +
                                                  fmt("%.2f s after the last off", slack));
        }
    }

    // Two notes of one key with -1, one off each. In CLAP the first off releases both (SPEC 4.4: -1 applies to every
    // held note of the key); MIDI 1.0 leaves open what one note-off does to two notes of a key, so there both need
    // only end after the second off.
    if (quiet)
    {
        const double off2 = 0.8 + slack + 0.4; // the pair rings longer than one note: wait the slack
        Scenario two;
        two.playing = false;
        two.length = frames(off2 + slack + 1.0);
        two.on(0.05, key, -1).on(0.30, key, -1).off(0.80, key, -1).off(off2, key, -1);
        Audio t;
        if (renderFresh(s, id, two, {}, t, "4.4"))
        {
            const uint64_t tq = quietFrom(t, thr, frames(off2));
            if (tq > frames(off2 + slack))
                add(s, Status::Fail, "4.4", id, std::string("two notes of one key without ids") + dialect +
                                                    ": still sounding after an off for each");
            else if (clap && sustains && peak(t, frames(off2 - 0.2), frames(off2)) > thr)
                add(s, Status::Fail, "4.4", id,
                    "two notes of one key without ids: the first off released only one (SPEC 4.4: -1 applies to every "
                    "held note of the key)");
            else
                add(s, Status::Pass, "4.4", id,
                    clap ? std::string("two notes of one key without ids: the first off releases both")
                         : std::string("two notes of one key without ids (MIDI): both end after the second note-off"));
        }
    }

    if (quiet)
        checkRoll(s, id, clap, key, thr, slack);
    checkRetrigger(s, id, clap, key, thr);
    if (transposes)
        checkTranspose(s, id, clap, key, thr, quiet, slack);

    // 4.5: all-notes-off and the wildcard choke.
    s.out.stage("4.5");
    Scenario chord;
    chord.playing = false;
    chord.length = frames(0.8 + slack + 1.0);
    chord.on(0.05, key, clap ? 1 : -1).on(0.10, key2, clap ? 2 : -1).on(0.15, key3, -1);
    Scenario wild = chord, each = chord, choke = chord;
    wild.off(0.8, -1, -1);
    each.off(0.8, key, clap ? 1 : -1).off(0.8, key2, clap ? 2 : -1).off(0.8, key3, -1);
    choke.choke(0.8, -1, -1);
    Audio w, e, c;
    const uint64_t at = frames(0.8);
    if (renderFresh(s, id, wild, {}, w, "4.5") && renderFresh(s, id, each, {}, e, "4.5"))
    {
        const Diff d = compare(w, e);
        const uint64_t wq = quietFrom(w, thr, at), eq = quietFrom(e, thr, at);
        const std::string what = clap ? "NOTE_OFF with key -1" : "CC 123";
        if (! releases(w, at, thr))
            add(s, Status::Fail, "4.5", id, what + " (all-notes-off) left notes sounding");
        else if (d.maxAbs <= kSameTolerance)
            add(s, Status::Pass, "4.5", id, what + " releases every note, like an off for each (" + diffText(d) + ")");
        else if (wq <= eq + frames(0.5))
            add(s, Status::Warn, "4.5", id, what + " ends every note but not like an off for each (" + diffText(d) + ")");
        else
            add(s, Status::Fail, "4.5", id,
                what + fmt(" (all-notes-off) left notes sounding: quiet %.2f s after it, an off for each %.2f s",
                           static_cast<double>(wq - at) / kRate, static_cast<double>(eq - at) / kRate));
    }
    // A choke stops the voices at once, though an effect stage inside the plug-in (its reverb) may ring on (SPEC 4.5).
    // From 4 blocks (256 frames) after the choke, over the next 1024 frames, the voices count as stopped when the
    // level is 12 dB below the level just before the choke, or when the output differs from a release of the same
    // notes by at least half the release's level (a choke handled like a release does not differ at all). A choke
    // must not ring longer than the release of the same notes (plus 0.5 s).
    const auto judgeChoke = [&](const Audio& ch, const Audio& rel, double when, const char* section, const std::string& what) {
        const uint64_t f = frames(when);
        const double before = peak(ch, f > 1024 ? f - 1024 : 0, f);
        const double after = peak(ch, f + 256, f + 256 + 1024), afterRelease = peak(rel, f + 256, f + 256 + 1024);
        const double gap = compare(ch, rel, f + 256, f + 256 + 1024).maxAbs;
        const uint64_t cq = quietFrom(ch, thr, f), rq = quietFrom(rel, thr, f);
        const double ms = static_cast<double>(cq - f) * 1000.0 / kRate;
        if (before <= thr)
            add(s, Status::Skip, section, id, what + ": nothing sounds when the choke comes");
        else if (cq <= f + frames(0.02))
            add(s, Status::Pass, section, id, what + fmt(" silences at once (quiet after %.1f ms)", ms));
        else if (cq > rq + frames(0.5))
            add(s, Status::Fail, section, id,
                what + fmt(" left notes sounding: quiet %.0f ms after it, a release of the same notes %.0f ms", ms,
                           static_cast<double>(rq - f) * 1000.0 / kRate));
        else if (after <= 0.25 * before || gap >= 0.5 * afterRelease)
            add(s, Status::Pass, section, id,
                what + fmt(" stops the voices at once (6-29 ms after it: peak %.3g, %.3g before; a release there peaks "
                           "%.3g and differs by %.3g); an effect inside the plug-in rings on for %.0f ms, as SPEC 4.5 allows",
                           after, before, afterRelease, gap, ms));
        else
            add(s, Status::Fail, section, id,
                what + fmt(" sounds like a release (6-29 ms after it: peak %.3g, %.3g before; a release there peaks %.3g "
                           "and differs by only %.3g; quiet after %.0f ms)",
                           after, before, afterRelease, gap, ms));
    };
    if (renderFresh(s, id, choke, {}, c, "4.5") && ! e.l.empty())
        judgeChoke(c, e, 0.8, "4.5", clap ? "NOTE_CHOKE with port, channel, key and note_id -1" : "CC 120");

    // 4.4: a choke with the note's id, against an off with it.
    if (clap)
    {
        s.out.stage("4.4");
        Scenario ch, rel;
        ch.playing = rel.playing = false;
        ch.length = rel.length = frames(0.5 + slack + 1.0);
        ch.on(0.05, key, 5).choke(0.5, key, 5);
        rel.on(0.05, key, 5).off(0.5, key, 5);
        Audio cc, rr;
        if (renderFresh(s, id, ch, {}, cc, "4.4") && renderFresh(s, id, rel, {}, rr, "4.4"))
            judgeChoke(cc, rr, 0.5, "4.4", "a NOTE_CHOKE with the note's id");
    }

    // 4.3: the edges of the key range at full velocity, and (CLAP) a note of velocity 0. Every key is a pitch
    // (SPEC 4.3: 60 is the track's pitch 0), so keys 0 and 127 should sound where key 60 does. Pads need not.
    s.out.stage("4.3");
    Scenario edge;
    edge.playing = false;
    edge.length = frames(1.0);
    edge.on(0.05, 0, clap ? 20 : -1, 1.0).on(0.06, 127, clap ? 21 : -1, 1.0).off(0.5, 0, clap ? 20 : -1).off(0.5, 127, clap ? 21 : -1);
    if (clap)
        edge.on(0.6, key, 22, 0.0).off(0.8, key, 22);
    Audio ed;
    if (renderFresh(s, id, edge, {}, ed, "4.3"))
    {
        const std::string what = clap ? fmt("keys 0 and 127 at velocity 1, and key %d at velocity 0,", key)
                                      : "keys 0 and 127 at velocity 127 (MIDI: a note-on of velocity 0 is a note-off)";
        if (key != 60 || peak(ed, frames(0.05), frames(0.5)) > thr || peak(a, frames(0.05), off1) <= thr)
            add(s, Status::Pass, "4.3", id, what + " play without error");
        else
            add(s, Status::Warn, "4.3", id,
                what + " play without error, but keys 0 and 127 make no sound where key 60 does (SPEC 4.3: each key is "
                       "a pitch)");
    }
}

// ---- 5: the transport ---------------------------------------------------------------------------------------------

void groupTransport(Session& s, const std::string& id)
{
    s.out.stage("5");
    auto probe = make(s, id);
    if (! probe)
        return;
    Scenario sc = basic(*probe, 2.0);
    probe.reset();
    sc.play(1.0, false).play(1.4, true);
    Scenario garbage = sc;
    garbage.garbageOptional = true;
    Audio x, y;
    if (! renderFresh(s, id, sc, {}, x, "5") || ! renderFresh(s, id, garbage, {}, y, "5"))
        return;
    judgeSame(s, "5", id,
              "reads only the fields whose flags are set (values in the seconds timeline and loop fields, flags clear)", x,
              y, [&](Audio& out) { return renderFresh(s, id, sc, {}, out, "5"); });
    Scenario slow = sc;
    slow.tempo = 90;
    Audio z;
    if (renderFresh(s, id, slow, {}, z, "5"))
    {
        if (compare(x, z).maxAbs > kSameTolerance)
            add(s, Status::Info, "5", id, "with default parameters, the output follows the tempo");
        else
        {
            std::string presetFollows;
            int checkedPresets = 0;
            const auto presets = listed(s, id, discoverPresets(s, id, {}));
            for (const auto& pr : presets)
            {
                if (pr.key.empty() || checkedPresets >= 8)
                    continue;
                ++checkedPresets;
                const auto apply = [&](Instance& in) { return loadPreset(in, pr.key); };
                Audio px, pz;
                if (renderFresh(s, id, sc, {}, px, "5", apply) && renderFresh(s, id, slow, {}, pz, "5", apply) &&
                    compare(px, pz).maxAbs > kSameTolerance)
                {
                    presetFollows = pr.name.empty() ? pr.key : pr.name;
                    break;
                }
            }
            if (! presetFollows.empty())
                add(s, Status::Info, "5", id,
                    "with default parameters, the output does not depend on the tempo; with preset \"" + presetFollows +
                        "\" it follows the tempo");
            else if (checkedPresets > 0)
                add(s, Status::Info, "5", id,
                    fmt("with default parameters and %d bundled preset(s) checked, the output does not depend on the tempo",
                        checkedPresets));
            else
                add(s, Status::Info, "5", id, "with default parameters, the output does not depend on the tempo");
        }
    }
}

// ---- 7: state -----------------------------------------------------------------------------------------------------

void groupState(Session& s, const std::string& id)
{
    s.out.stage("7");
    auto a = make(s, id);
    if (! a)
        return;
    const auto* state = a->ext<clap_plugin_state_t>(CLAP_EXT_STATE);
    const auto* params = a->ext<clap_plugin_params_t>(CLAP_EXT_PARAMS);
    if (! state && ! params)
    {
        add(s, Status::Skip, "7", id, "no clap.state and no clap.params: nothing for a host to save");
        return;
    }
    // Edit every writable parameter, before activation (SPEC 7.4, 10.3).
    Values edits;
    for (const auto& p : a->params())
        if (writable(p.info) && p.info.max_value > p.info.min_value)
            edits.emplace_back(p.info.id, edited(p.info));
    a->flushParams(edits);
    a->pump();
    int unseen = 0;
    std::string example;
    std::map<clap_id, std::string> names;
    for (const auto& p : a->params())
        names[p.info.id] = p.info.name;
    int sprung = 0;
    std::string sprungNames;
    std::map<clap_id, double> defaults;
    for (const auto& p : a->params())
        defaults[p.info.id] = p.info.default_value;
    for (const auto& [pid, v] : edits)
    {
        const double got = a->value(pid);
        if (std::fabs(got - v) <= 1e-6 * std::max(1.0, std::fabs(v)))
            continue;
        if (got == defaults[pid]) // back at its default by itself: a momentary trigger
        {
            if (sprung++ < 4)
                sprungNames += (sprungNames.empty() ? "" : ", ") + fmt("%u \"%s\"", pid, names[pid].c_str());
        }
        else if (unseen++ < 4)
            example += (example.empty() ? "" : "; ") + fmt("%u \"%s\": set %g, get_value %g", pid, names[pid].c_str(), v, got);
    }
    if (sprung)
        add(s, Status::Warn, "6.6", id,
            fmt("%d parameter(s) spring back to their default after an edit (%s): momentary triggers, which a host saves "
                "at rest (SPEC 6.6: SHOULD NOT)",
                sprung, sprungNames.c_str()));
    if (unseen)
        add(s, Status::Warn, "6.1", id,
            fmt("after params.flush (inactive, main thread) get_value of %d of %zu edited parameter(s) does not show the "
                "edit (%s)",
                unseen, edits.size(), example.c_str()));
    const Scenario sc = basic(*a, 1.5);
    // Another instance edited the same way: the reference again, for the determinism check of judgeSame.
    const auto sameEdits = [&](Instance& x) {
        x.flushParams(edits);
        x.pump();
        return true;
    };
    // A round trip proves something only when the edits change the output: else SKIP (unless it differs).
    const auto judgeTrip = [&](const char* section, const std::string& what, const Audio& ra, const Audio& rb,
                               const std::function<bool(Audio&)>& again) {
        Audio rd;
        if (renderFresh(s, id, sc, {}, rd, section) && compare(ra, rd).maxAbs <= kSameTolerance &&
            compare(ra, rb).maxAbs <= kSameTolerance)
            add(s, Status::Skip, section, id,
                what + ": not judged, the parameter edits do not change this scenario's output");
        else
            judgeSame(s, section, id, what, ra, rb, again);
    };

    if (state)
    {
        s.out.stage("7.1");
        if (! state->save || ! state->load)
        {
            add(s, Status::Fail, "7.1", id, "clap.state without save or load");
            return;
        }
        std::vector<uint8_t> saved, chunked;
        if (! saveState(*a, saved))
        {
            add(s, Status::Fail, "7.1", id, "state.save returned false");
            return;
        }
        if (saved.empty())
            add(s, Status::Warn, "7.1", id, "state.save wrote no bytes (SPEC 8.3: hosts refuse an empty state)");
        if (! saveState(*a, chunked, 5) || chunked != saved)
            add(s, Status::Warn, "7.1", id,
                "state.save into a stream that takes at most 5 bytes per call gives other bytes (CLAP lets a stream take fewer)");
        const Audio ra = render(*a, sc);
        if (ra.error || ra.nonFinite)
        {
            add(s, Status::Fail, "7.1", id, "the edited instance does not render: " + ra.errorText);
            return;
        }
        a.reset();
        const auto loadInto = [&](std::size_t chunk) {
            return [&, chunk](Instance& b) {
                if (! loadState(b, saved, chunk))
                {
                    add(s, chunk == SIZE_MAX ? Status::Fail : Status::Warn, "7.1", id,
                        chunk == SIZE_MAX ? "state.load of its own state returned false into a fresh instance"
                                          : fmt("state.load fails when the stream returns at most %zu bytes per read "
                                                "(CLAP stream.h allows it)",
                                                chunk));
                    return false;
                }
                return true;
            };
        };
        Audio rb;
        if (renderFresh(s, id, sc, {}, rb, "7.1", loadInto(SIZE_MAX)))
            judgeTrip("7.1", fmt("its state (%zu bytes) loaded into a fresh instance sounds the same", saved.size()), ra, rb,
                      [&](Audio& out) { return renderFresh(s, id, sc, {}, out, "7.1", sameEdits); });
        Audio rc;
        if (renderFresh(s, id, sc, {}, rc, "7.1", loadInto(3)) && compare(ra, rc).maxAbs > kSameTolerance)
            add(s, Status::Warn, "7.1", id, "a state read 3 bytes at a time sounds different (" + diffText(compare(ra, rc)) + ")");
        // The bytes after a round trip.
        if (auto b = make(s, id))
        {
            std::vector<uint8_t> again;
            if (loadState(*b, saved) && saveState(*b, again))
                add(s, Status::Info, "7.1", id,
                    again == saved ? "saving a loaded state gives the same bytes"
                                   : fmt("saving a loaded state gives other bytes (%zu, was %zu)", again.size(), saved.size()));
        }
        return;
    }

    // 7.2: params-v1
    s.out.stage("7.2");
    Values writableValues;
    for (const auto& p : a->params())
        if (! (p.info.flags & CLAP_PARAM_IS_READONLY))
            writableValues.emplace_back(p.info.id, p.value);
    const std::string text = kit::writeParamsV1(writableValues);
    Values parsed;
    std::string error;
    if (! kit::readParamsV1(text, parsed, error))
    {
        add(s, Status::Fail, "7.2", id, "the checker cannot read its own params-v1 text: " + error);
        return;
    }
    const Audio ra = render(*a, sc);
    a.reset();
    const auto apply = [&](Instance& b) {
        std::map<clap_id, clap_param_info_t> infos;
        for (const auto& p : b.params())
            infos[p.info.id] = p.info;
        Values v;
        for (const auto& [pid, value] : parsed)
        {
            const auto it = infos.find(pid);
            if (it == infos.end() || (it->second.flags & CLAP_PARAM_IS_READONLY))
                continue; // SPEC 7.2: skip unknown or read-only ids
            v.emplace_back(pid, std::min(it->second.max_value, std::max(it->second.min_value, value)));
        }
        b.flushParams(v); // before activation (SPEC 7.2)
        b.pump();
        return true;
    };
    Audio rb;
    if (! renderFresh(s, id, sc, {}, rb, "7.2", apply))
        return;
    judgeTrip("7.2", fmt("params-v1 text (%zu bytes) applied to a fresh instance sounds the same", text.size()), ra, rb,
              [&](Audio& out) { return renderFresh(s, id, sc, {}, out, "7.2", sameEdits); });
    if (auto b = make(s, id))
    {
        apply(*b);
        Values again;
        for (const auto& p : b->params())
            if (! (p.info.flags & CLAP_PARAM_IS_READONLY))
                again.emplace_back(p.info.id, p.value);
        const std::string text2 = kit::writeParamsV1(again);
        add(s, text2 == text ? Status::Pass : Status::Warn, "7.2", id,
            text2 == text ? "params-v1 text is byte for byte the same after a round trip"
                          : "params-v1 text differs after a round trip (get_value does not return what was set)");
    }
}

// ---- 8.1: bundled presets -----------------------------------------------------------------------------------------

void groupPresets(Session& s, const std::string& id)
{
    s.out.stage("8.1");
    auto in = make(s, id);
    if (! in)
        return;
    const auto* load = in->ext<clap_plugin_preset_load_t>(CLAP_EXT_PRESET_LOAD, CLAP_EXT_PRESET_LOAD_COMPAT);
    if (! s.lib.presetFactory())
    {
        add(s, load ? Status::Info : Status::Skip, "8.1", id,
            load ? "has clap.preset-load but the file has no preset discovery" : "no bundled presets");
        return;
    }
    const auto found = discoverPresets(s, id, [&](Status st, const std::string& text) { add(s, st, "8.1", id, text); });
    if (found.empty())
    {
        add(s, Status::Skip, "8.1", id, "no bundled presets in PLUGIN locations");
        return;
    }
    int named = 0, none = 0, other = 0;
    const auto list = listed(s, id, found, &named, &none, &other);
    const auto* plugins = s.lib.pluginFactory();
    const bool single = plugins && plugins->get_plugin_count && plugins->get_plugin_count(plugins) == 1;
    add(s, Status::Info, "8.1", id,
        fmt("%zu bundled preset(s) found; for this plug-in %d name it, %d name none (%s), %d name another plug-in (not "
            "listed)",
            found.size(), named, none, single ? "listed: the file has one plug-in" : "not listed: the file has several",
            other));
    if (! load)
    {
        if (! list.empty())
            add(s, Status::Fail, "8.1", id, fmt("%zu preset(s) are listed for it but it has no clap.preset-load", list.size()));
        return;
    }
    if (! load->from_location)
    {
        add(s, Status::Fail, "8.1", id, "clap.preset-load without from_location");
        return;
    }
    int failures = 0, tried = 0;
    const std::size_t cap = 64;
    for (const auto& p : list)
    {
        if (static_cast<std::size_t>(tried) >= cap)
            break;
        if (p.key.empty())
        {
            add(s, Status::Fail, "8.1", id, "preset \"" + p.name + "\" has an empty load key");
            ++failures;
            continue;
        }
        ++tried;
        std::string why;
        if (! loadPreset(*in, p.key, &why, false))
        {
            add(s, Status::Fail, "8.1", id, "could not load its own preset \"" + p.name + "\" (key " + p.key + "): " + why);
            ++failures;
        }
    }
    if (! failures)
        add(s, Status::Pass, "8.1", id,
            fmt("loaded %d listed preset(s) through clap.preset-load%s", tried, list.size() > cap ? " (the first 64)" : ""));
    // After the loads it still plays.
    const Audio a = render(*in, basic(*in, 0.5));
    if (a.error || a.nonFinite)
        add(s, Status::Fail, "8.1", id, "after loading presets it does not render: " + a.errorText);
    // The last preset's state round trip (SPEC 7.1, 8.4).
    if (in->ext<clap_plugin_state_t>(CLAP_EXT_STATE) && ! list.empty())
    {
        const auto& p = list[std::min(list.size(), cap) - 1];
        const Scenario sc = basic(*in, 1.0);
        const auto fromPreset = [&](Instance& b) { return loadPreset(b, p.key); };
        std::vector<uint8_t> bytes;
        auto src = make(s, id);
        Audio rb;
        if (src && fromPreset(*src) && saveState(*src, bytes))
        {
            const Audio ra = render(*src, sc);
            if (renderFresh(s, id, sc, {}, rb, "7.1", [&](Instance& b) { return loadState(b, bytes); }))
                judgeSame(s, "7.1", id, "the state of preset \"" + p.name + "\" loaded into a fresh instance sounds the same",
                          ra, rb, [&](Audio& o) { return renderFresh(s, id, sc, {}, o, "7.1", fromPreset); });
        }
    }
}

// ---- 9: the plug-in's screen --------------------------------------------------------------------------------------

namespace
{
bool inside(const sixteen_screen_rect_t& r, uint16_t w, uint16_t h)
{
    return r.x >= 0 && r.y >= 0 && r.x + r.width <= w && r.y + r.height <= h;
}

// Checks one version 2 render: rectangles in the canvas, no pixel changed outside them, nothing written outside it.
bool checkRender2(Session& s, const std::string& id, const std::string& what, Surface& sf,
                  const std::vector<uint32_t>& before, uint32_t n, const sixteen_screen_rect_t* rects, uint32_t maxDirty,
                  bool full, bool& paddingWarned)
{
    bool ok = true;
    if (n > maxDirty)
    {
        add(s, Status::Fail, "9.1", id, fmt("%s: render returned %u rectangles for room for %u", what.c_str(), n, maxDirty));
        ok = false;
        n = maxDirty;
    }
    for (uint32_t i = 0; i < n; ++i)
        if (! inside(rects[i], sf.w, sf.h))
        {
            add(s, Status::Fail, "9.1", id,
                fmt("%s: dirty rectangle %d,%d %ux%u lies outside the %ux%u canvas", what.c_str(), rects[i].x, rects[i].y,
                    rects[i].width, rects[i].height, sf.w, sf.h));
            ok = false;
        }
    if (full && (n != 1 || rects[0].x != 0 || rects[0].y != 0 || rects[0].width != sf.w || rects[0].height != sf.h))
    {
        add(s, Status::Fail, "9.1", id,
            fmt("%s: a force_full render reported %u rectangle(s)%s (screen.h: one rectangle covering the canvas)", what.c_str(),
                n, n ? fmt(", the first %d,%d %ux%u", rects[0].x, rects[0].y, rects[0].width, rects[0].height).c_str() : ""));
        ok = false;
    }
    if (full)
    {
        if (const auto u = sf.unpainted())
        {
            add(s, Status::Fail, "9.1", id, fmt("%s: a force_full render left %zu pixel(s) unpainted", what.c_str(), u));
            ok = false;
        }
    }
    else
    {
        std::size_t outsideRects = 0;
        for (int y = 0; y < sf.h; ++y)
            for (int x = 0; x < sf.w; ++x)
            {
                const std::size_t i = static_cast<std::size_t>(y) * sf.stride + static_cast<std::size_t>(x);
                if (sf.px[i] == before[i])
                    continue;
                bool covered = false;
                for (uint32_t k = 0; k < n && ! covered; ++k)
                    covered = x >= rects[k].x && y >= rects[k].y && x < rects[k].x + rects[k].width &&
                              y < rects[k].y + rects[k].height;
                outsideRects += covered ? 0 : 1;
            }
        if (outsideRects)
        {
            add(s, Status::Fail, "9.1", id,
                fmt("%s: render changed %zu pixel(s) outside the dirty rectangles it reported", what.c_str(), outsideRects));
            ok = false;
        }
    }
    return checkOutside(s, id, "9.1", what, sf, paddingWarned) && ok;
}

void screenV2(Session& s, const std::string& id, Instance& in, const sixteen_plugin_screen_t* scr)
{
    if (scr->struct_size < sizeof(sixteen_plugin_screen_t) || scr->version != SIXTEEN_SCREEN_VERSION || ! scr->render)
    {
        add(s, Status::Fail, "9.1", id,
            fmt("org.sixteen.screen/2 with struct_size %u, version %u, render %s", scr->struct_size, scr->version,
                scr->render ? "set" : "null"));
        return;
    }
    const void* p = in.plugin();
    uint16_t w = SIXTEEN_SCREEN_DEFAULT_WIDTH, h = SIXTEEN_SCREEN_DEFAULT_HEIGHT, pw = w, ph = h;
    if (scr->preferred_size && scr->preferred_size(p, &pw, &ph))
    {
        w = static_cast<uint16_t>(std::clamp<int>(pw, 32, SIXTEEN_SCREEN_DEFAULT_WIDTH));
        h = static_cast<uint16_t>(std::clamp<int>(ph, 32, SIXTEEN_SCREEN_DEFAULT_HEIGHT));
    }
    else
        pw = w, ph = h;
    Surface sf(w, h);
    sixteen_screen_surface_t surface{sizeof(sixteen_screen_surface_t), SIXTEEN_SCREEN_VERSION, sf.px.data(), w, h, sf.stride, 0,
                                     nowMs()};
    sixteen_screen_rect_t rects[SIXTEEN_SCREEN_MAX_DIRTY];
    int renders = 0;
    bool ok = true, paddingWarned = false;
    auto doRender = [&](bool full, const std::string& what) {
        const std::vector<uint32_t> before = sf.px;
        surface.now_ms = nowMs();
        std::fill(std::begin(rects), std::end(rects), sixteen_screen_rect_t{0, 0, 0, 0});
        const uint32_t n = scr->render(p, &surface, full, rects, SIXTEEN_SCREEN_MAX_DIRTY);
        ++renders;
        ok = checkRender2(s, id, what, sf, before, n, rects, SIXTEEN_SCREEN_MAX_DIRTY, full, paddingWarned) && ok;
    };
    // The host renders only when asked (SPEC 9.1): after request_redraw, a consumed input, or a new canvas. Between
    // inputs its main thread answers the plug-in's requests (on_main_thread, request_flush: SPEC 6.7).
    auto renderIfAsked = [&](bool consumed, const std::string& what) {
        in.pump();
        const bool asked = in.host().redrawPending.exchange(false);
        if (consumed || asked)
            doRender(false, what);
    };
    if (scr->on_open)
        scr->on_open(p, w, h);
    in.host().redrawPending = false;
    doRender(true, "first render");
    // Play while the page is open; the plug-in may ask for redraws from any thread.
    const int before = in.host().redrawRequests.load();
    render(in, basic(in, 0.3), {Blocks{}, false, true});
    renderIfAsked(false, "render after playing");
    const int requests = in.host().redrawRequests.load() - before;
    // Touch and the selector.
    bool consumed = false;
    if (scr->touch)
    {
        const int32_t x = w / 4, y = h * 3 / 4;
        consumed = scr->touch(p, SIXTEEN_TOUCH_DOWN, x, y);
        consumed = scr->touch(p, SIXTEEN_TOUCH_MOVE, std::min<int32_t>(x + 5, w - 1), y) || consumed;
        consumed = scr->touch(p, SIXTEEN_TOUCH_UP, std::min<int32_t>(x + 5, w - 1), y) || consumed;
        renderIfAsked(consumed, "render after a touch");
        bool corner = scr->touch(p, SIXTEEN_TOUCH_DOWN, 0, 0);
        corner = scr->touch(p, SIXTEEN_TOUCH_UP, 0, 0) || corner;
        corner = scr->touch(p, SIXTEEN_TOUCH_DOWN, w - 1, h - 1) || corner;
        corner = scr->touch(p, SIXTEEN_TOUCH_UP, w - 1, h - 1) || corner;
        renderIfAsked(corner, "render after touches in the corners");
    }
    if (scr->selector_turn)
    {
        bool c = scr->selector_turn(p, 1);
        c = scr->selector_turn(p, -1) || c;
        renderIfAsked(c, "render after selector turns");
    }
    if (scr->selector_push)
        renderIfAsked(scr->selector_push(p), "render after a selector push");
    if (scr->on_close)
        scr->on_close(p);
    // A new page: open again and render a full canvas.
    Surface sf2(w, h);
    sf = sf2;
    surface.pixels = sf.px.data();
    if (scr->on_open)
        scr->on_open(p, w, h);
    doRender(true, "first render after reopening");
    if (scr->on_close)
        scr->on_close(p);
    in.pump();
    in.deactivate();
    if (ok)
        add(s, Status::Pass, "9.1", id,
            fmt("version 2: %ux%u canvas (preferred %ux%u), %d render(s), dirty rectangles inside the canvas; %d redraw "
                "request(s) while playing",
                w, h, pw, ph, renders, requests));
}

// The page as the player's hands reach it, version 2 or 1.
struct Page
{
    int w, h;
    std::function<bool(int32_t phase, int32_t x, int32_t y)> touch; // empty: it takes none
    std::function<bool(int32_t delta)> turn;
    std::function<bool()> push;
    std::function<void()> draw;
    std::function<void()> reopen; // closes the page, also under a finger, and opens it again
};

// 7.6: a host saves what the player changed on the page only if it knows of it. Taps, drags and selector steps all over
// the page; when one leaves another state, the plug-in must have called clap_host_state.mark_dirty.
void pageEdits(Session& s, const std::string& id, Instance& in, const Page& page)
{
    if (! page.touch && ! page.turn && ! page.push)
        return;
    std::vector<uint8_t> before, after;
    if (! saveState(in, before)) // without clap.state the host saves the parameters itself (7.2)
        return;
    in.settle(); // a thread of the plug-in's own may still be loading
    // Two blocks after each input: a plug-in may take an edit over on the audio thread.
    Scenario blocks;
    blocks.length = 2 * kMaxBlock;
    blocks.playing = false;
    RenderOptions opt;
    opt.keepActive = true;
    const auto rest = [&](bool consumed) {
        render(in, blocks, opt);
        in.pump();
        if (in.host().redrawPending.exchange(false) || consumed)
            page.draw();
    };
    int inputs = 0, edits = 0, unmarked = 0, silent = 0;
    std::string what, first;
    bool saves = true;
    // Whether the state is another one now, which becomes the one to compare with. False too when it cannot be saved.
    const auto changed = [&] {
        saves = saveState(in, after);
        if (! saves || after == before)
            return false;
        before.swap(after);
        return true;
    };
    bool runs = false; // the state changes without an input
    for (int i = 0; i < 8 && saves && ! runs; ++i)
    {
        rest(false);
        runs = changed() && i > 0; // the first blocks may settle what the state holds
    }
    constexpr int kInputs = 160;
    for (int i = 0; i < kInputs && saves && ! runs; ++i)
    {
        // Points spread evenly over the page (steps of the plastic number), the same in every run.
        const auto at = [&](double step, int size) {
            const double v = 0.5 + step * (i + 1);
            return std::min(size - 1, static_cast<int>((v - std::floor(v)) * size));
        };
        const int32_t x = at(0.7548776662466927, page.w), y = at(0.5698402909980532, page.h);
        const int marks = in.host().stateMarks.load();
        const uint64_t values = in.valuesReported;
        bool consumed = false;
        if (i % 16 == 15 && (page.turn || page.push))
        {
            const bool push = page.push && (! page.turn || i % 32 == 31);
            consumed = push ? page.push() : page.turn(i % 64 == 15 ? 1 : -1);
            what = push ? "a push of the selector" : "a turn of the selector";
        }
        else if (page.touch)
        {
            const bool drag = i % 4 == 3, closes = i % 16 == 7;
            const int32_t toX = drag ? std::min(x + 40, page.w - 1) : x, toY = drag ? std::max(y - 30, 0) : y;
            consumed = page.touch(SIXTEEN_TOUCH_DOWN, x, y);
            if (drag)
                consumed = page.touch(SIXTEEN_TOUCH_MOVE, toX, toY) || consumed;
            if (closes)
            {
                page.reopen();
                consumed = false; // the opened page has been drawn
            }
            else
                consumed = page.touch(SIXTEEN_TOUCH_UP, toX, toY) || consumed;
            what = fmt("%s at %d,%d%s", drag ? "a drag" : "a tap", x, y, closes ? ", cut off by closing the page" : "");
        }
        else
            continue;
        ++inputs;
        rest(consumed);
        if (! changed())
            continue;
        const auto marked = [&] { return in.host().stateMarks.load() != marks; };
        if (! marked() && unmarked < 4)
            in.settle(); // the plug-in may finish the edit on a thread of its own, and mark it then
        if (marked())
        {
            ++edits;
            for (int k = 0; k < 8 && saves; ++k) // it may take a few blocks to get there
            {
                rest(false);
                if (! changed())
                    break;
            }
            continue;
        }
        // An edit, or what an earlier input set going, such as a recording?
        for (int k = 0; k < 8 && saves && ! runs; ++k)
        {
            rest(false);
            runs = changed();
        }
        if (runs || ! saves)
            break;
        ++edits;
        ++unmarked;
        silent += in.valuesReported == values;
        if (first.empty())
            first = what;
    }
    if (! saves)
        add(s, Status::Fail, "7.1", id,
            inputs ? fmt("state.save failed after %s on the page", what.c_str()) : "state.save failed with the page open");
    if (unmarked)
        add(s, Status::Warn, "7.6", id,
            fmt("%d of %d inputs on the page that changed the saved state came without clap_host_state.mark_dirty (first: "
                "%s)%s",
                unmarked, edits, first.c_str(),
                silent ? fmt("; %d of them reported no parameter either, so a host may not save them", silent).c_str()
                       : "; a host that saves only marked states loses them"));
    else if (runs)
        add(s, Status::Skip, "7.6", id,
            fmt("its saved state changes by itself%s, so edits on the page cannot be told apart",
                inputs ? fmt(" after %d input(s)", inputs).c_str() : ""));
    else if (saves && edits)
        add(s, Status::Pass, "7.6", id, fmt("%d inputs on the page changed the saved state, each marked unsaved", edits));
    else if (saves)
        add(s, Status::Skip, "7.6", id, fmt("none of %d inputs on the page changed the saved state", inputs));
}

void pageEditsV2(Session& s, const std::string& id)
{
    auto in = make(s, id);
    const auto* scr = in ? in->ext<sixteen_plugin_screen_t>(SIXTEEN_EXT_SCREEN) : nullptr;
    if (! scr || scr->struct_size < sizeof(sixteen_plugin_screen_t) || ! scr->render)
        return; // the group has reported it
    const void* p = in->plugin();
    uint16_t w = SIXTEEN_SCREEN_DEFAULT_WIDTH, h = SIXTEEN_SCREEN_DEFAULT_HEIGHT;
    if (scr->preferred_size && scr->preferred_size(p, &w, &h))
    {
        w = static_cast<uint16_t>(std::clamp<int>(w, 32, SIXTEEN_SCREEN_DEFAULT_WIDTH));
        h = static_cast<uint16_t>(std::clamp<int>(h, 32, SIXTEEN_SCREEN_DEFAULT_HEIGHT));
    }
    Surface sf(w, h);
    sixteen_screen_surface_t surface{sizeof surface, SIXTEEN_SCREEN_VERSION, sf.px.data(), w, h, sf.stride, 0, nowMs()};
    sixteen_screen_rect_t rects[SIXTEEN_SCREEN_MAX_DIRTY];
    const auto draw = [&](bool full) {
        surface.now_ms = nowMs();
        scr->render(p, &surface, full, rects, SIXTEEN_SCREEN_MAX_DIRTY);
    };
    Page page{w, h, {}, {}, {}, [&] { draw(false); }, {}};
    if (scr->touch)
        page.touch = [&](int32_t phase, int32_t x, int32_t y) { return scr->touch(p, phase, x, y); };
    if (scr->selector_turn)
        page.turn = [&](int32_t delta) { return scr->selector_turn(p, delta); };
    if (scr->selector_push)
        page.push = [&] { return scr->selector_push(p); };
    const auto open = [&] {
        if (scr->on_open)
            scr->on_open(p, w, h);
        draw(true);
    };
    page.reopen = [&] {
        if (scr->on_close)
            scr->on_close(p);
        open();
    };
    open();
    pageEdits(s, id, *in, page);
    if (scr->on_close)
        scr->on_close(p);
    in->pump();
    in->deactivate();
}

void pageEditsV1(Session& s, const std::string& id)
{
    auto in = make(s, id, kit::Host::Offer::ScreenV1);
    const auto* scr = in ? in->ext<sixteen_plugin_screen_v1_t>(SIXTEEN_EXT_SCREEN_V1) : nullptr;
    if (! scr || ! scr->render)
        return;
    const void* p = in->plugin();
    Surface sf(SIXTEEN_SCREEN_V1_WIDTH, SIXTEEN_SCREEN_V1_HEIGHT);
    sixteen_screen_surface_v1_t surface{sf.px.data(), sf.w, sf.h, sf.stride, nowMs()};
    const auto draw = [&](bool full) {
        surface.now_ms = nowMs();
        scr->render(p, &surface, full);
    };
    Page page{sf.w, sf.h, {}, {}, {}, [&] { draw(false); }, {}};
    if (scr->touch)
        page.touch = [&](int32_t phase, int32_t x, int32_t y) { return scr->touch(p, phase, x, y); };
    if (scr->selector_turn)
        page.turn = [&](int32_t delta) { return scr->selector_turn(p, delta); };
    if (scr->selector_push)
        page.push = [&] { return scr->selector_push(p); };
    const auto open = [&] {
        if (scr->on_open)
            scr->on_open(p);
        draw(true);
    };
    page.reopen = [&] {
        if (scr->on_close)
            scr->on_close(p);
        open();
    };
    open();
    pageEdits(s, id, *in, page);
    if (scr->on_close)
        scr->on_close(p);
    in->pump();
    in->deactivate();
}

void screenV1(Session& s, const std::string& id, Instance& in, const sixteen_plugin_screen_v1_t* scr)
{
    if (! scr->render)
    {
        add(s, Status::Fail, "9.2", id, "org.sixteen.screen/1 without render");
        return;
    }
    const void* p = in.plugin();
    Surface sf(SIXTEEN_SCREEN_V1_WIDTH, SIXTEEN_SCREEN_V1_HEIGHT);
    sixteen_screen_surface_v1_t surface{sf.px.data(), sf.w, sf.h, sf.stride, nowMs()};
    bool ok = true, paddingWarned = false;
    auto checkCanary = [&](const char* what) { ok = checkOutside(s, id, "9.2", what, sf, paddingWarned) && ok; };
    if (scr->on_open)
        scr->on_open(p);
    if (! scr->render(p, &surface, true))
        add(s, Status::Warn, "9.2", id, "a force_full render returned false (nothing changed?)");
    if (const auto u = sf.unpainted())
    {
        add(s, Status::Fail, "9.2", id, fmt("a force_full render left %zu pixel(s) unpainted (screen-v1.h: paint the complete surface)", u));
        ok = false;
    }
    checkCanary("first render");
    // The host calls render at its frame rate while the page is open; false must mean unchanged.
    auto frame = [&](const char* what) {
        in.pump();
        const std::vector<uint32_t> before = sf.px;
        surface.now_ms = nowMs();
        const bool changed = scr->render(p, &surface, false);
        if (! changed && sf.px != before)
        {
            add(s, Status::Fail, "9.2", id, std::string(what) + ": render returned false but changed pixels");
            ok = false;
        }
        checkCanary(what);
    };
    frame("an idle frame");
    render(in, basic(in, 0.3), {Blocks{}, false, true});
    frame("a frame after playing");
    if (scr->touch)
    {
        scr->touch(p, SIXTEEN_TOUCH_V1_DOWN, sf.w / 4, sf.h * 3 / 4);
        scr->touch(p, SIXTEEN_TOUCH_V1_UP, sf.w / 4, sf.h * 3 / 4);
        frame("a frame after a touch");
    }
    if (scr->selector_turn)
    {
        scr->selector_turn(p, 1);
        frame("a frame after a selector turn");
    }
    if (scr->selector_push)
    {
        scr->selector_push(p);
        frame("a frame after a selector push");
    }
    in.deactivate();
    // 6.3: the knob bank.
    if (scr->knobs)
    {
        uint32_t ids[SIXTEEN_SCREEN_V1_KNOB_COUNT];
        char tab[SIXTEEN_SCREEN_V1_TAB_NAME_SIZE];
        std::fill(std::begin(ids), std::end(ids), 0xDEADBEEFu);
        std::fill(std::begin(tab), std::end(tab), 'Z');
        if (scr->knobs(p, ids, tab))
        {
            std::set<clap_id> known;
            for (const auto& prm : in.params())
                known.insert(prm.info.id);
            std::string list;
            bool bank = true;
            for (const auto k : ids)
            {
                list += (list.empty() ? "" : " ") + (k == SIXTEEN_SCREEN_V1_INVALID_PARAM_ID ? std::string("-") : std::to_string(k));
                if (k != SIXTEEN_SCREEN_V1_INVALID_PARAM_ID && ! known.count(k))
                {
                    add(s, Status::Fail, "6.3", id, fmt("knobs() names parameter %u, which does not exist", k));
                    bank = false;
                }
            }
            const bool terminated = std::find(std::begin(tab), std::end(tab), '\0') != std::end(tab);
            if (! terminated)
            {
                add(s, Status::Fail, "6.3", id, "knobs() tab name is not NUL-terminated within 24 bytes");
                bank = false;
            }
            if (bank)
                add(s, Status::Pass, "6.3", id, fmt("version 1 knob bank \"%s\": %s", tab, list.c_str()));
        }
        else
            add(s, Status::Info, "6.3", id, "knobs() returns false: the host's own encoder pages");
    }
    if (scr->on_close)
        scr->on_close(p);
    in.pump();
    if (ok)
        add(s, Status::Pass, "9.2", id, "version 1: 780x285 canvas painted in full when forced, false only when unchanged");
}
} // namespace

void groupScreen(Session& s, const std::string& id)
{
    // Version 2, as a host that has it.
    s.out.stage("9.1");
    bool v2 = false, v1 = false, remote = false;
    if (auto a = make(s, id))
    {
        remote = a->ext<clap_plugin_remote_controls_t>(CLAP_EXT_REMOTE_CONTROLS, CLAP_EXT_REMOTE_CONTROLS_COMPAT) != nullptr;
        if (const auto* scr = a->ext<sixteen_plugin_screen_t>(SIXTEEN_EXT_SCREEN))
        {
            v2 = true;
            screenV2(s, id, *a, scr);
        }
    }
    // Version 1, as a host that has only version 1: it never asks for version 2 and offers no screen-host/2.
    s.out.stage("9.2");
    if (auto b = make(s, id, kit::Host::Offer::ScreenV1))
        if (const auto* scr = b->ext<sixteen_plugin_screen_v1_t>(SIXTEEN_EXT_SCREEN_V1))
        {
            v1 = true;
            screenV1(s, id, *b, scr);
        }
    // What the player changes on the page is saved, on the version a host with both uses.
    s.out.stage("7.6");
    if (v2)
        pageEditsV2(s, id);
    else if (v1)
        pageEditsV1(s, id);
    if (! v1 && ! v2)
        add(s, Status::Skip, "9.6", id, "no org.sixteen.screen: hosts show their own parameter page");
    if (v1 && v2)
        add(s, Status::Info, "9.3", id, "offers versions 2 and 1: a host that has version 2 uses it");
    if (v2 && ! remote)
        add(s, Status::Warn, "9.3", id, "version 2 without clap.remote-controls (SPEC 9.3: SHOULD have both)");
    if (v1 && ! v2)
        add(s, Status::Info, "9.3", id, "version 1 only (SPEC 9.3: a plug-in SHOULD implement version 2)");
}

// ---- 11: sleep ----------------------------------------------------------------------------------------------------

void groupSleep(Session& s, const std::string& id)
{
    s.out.stage("11.6");
    auto probe = make(s, id);
    if (! probe)
        return;
    Scenario sc;
    sc.length = frames(7.5);
    if (probe->role == Role::Instrument)
        sc.on(0.1, 60, 1).off(0.4, 60, 1).on(0.15, 64, 2, 0.6).off(0.5, 64, 2).on(6.5, 67, 3, 0.9).off(6.8, 67, 3);
    if (probe->role == Role::Effect || probe->liveInput)
    {
        sc.signal(0.1, 0.6).signal(6.5, 6.9);
        sc.input.emplace_back(frames(5.0) + 5, frames(5.0) + 25); // a burst shorter than a block
    }
    sc.play(2.0, false).play(4.0, true); // a wake for the transport starting
    if (const auto p = editable(probe->params()))
        sc.param(3.0, p->id, edited(*p)); // a wake for a parameter edit
    probe.reset();
    Audio n, z;
    RenderOptions sleepy;
    sleepy.sleep = true;
    if (! renderFresh(s, id, sc, {}, n, "11") || ! renderFresh(s, id, sc, sleepy, z, "11"))
        return;
    if (z.asleep.empty())
    {
        add(s, Status::Info, "11", id, "never slept: no SLEEP, and never quiet long enough for its status");
        return;
    }
    // SPEC 11.6: a plug-in returns a sleeping status only when its output would stay quiet (peak at most 1e-6) until the
    // next wake. Under CONTINUE the host stops it after 3450 quiet blocks; a plug-in that must keep running asks with
    // request_process (11.4).
    static const char* const why[] = {"ERROR", "CONTINUE (3450 quiet blocks)", "CONTINUE_IF_NOT_QUIET (a quiet block)",
                                      "TAIL (its tail of quiet)", "SLEEP"};
    bool bad = false, warned = false;
    for (const auto& span : z.asleep)
    {
        const double p = peak(n, span.from, span.to);
        if (p <= kSilence)
            continue;
        const bool known = span.why >= 0 && span.why <= 4;
        const char* section = span.why == CLAP_PROCESS_CONTINUE ? "11.4" : "11.6";
        const Diff d = compare(n, z, span.from, span.to);
        const std::string text = fmt("asleep from %s (after %s) but processing on gives peak %.3g at %s",
                                     seconds(span.from).c_str(), known ? why[span.why] : "?", p, seconds(d.at).c_str());
        if (p > kSounding)
        {
            add(s, Status::Fail, section, id, text);
            bad = true;
            break;
        }
        if (! warned)
            add(s, Status::Warn, section, id, text + " (SPEC 11: quiet is a peak of at most 1e-6)");
        warned = true;
    }
    if (bad)
        return;
    const Diff d = compare(n, z);
    std::string spans;
    for (const auto& span : z.asleep)
        if (span.to - span.from >= frames(0.01))
            spans += (spans.empty() ? "" : ", ") + fmt("%.2f-%.2f s", span.from / kRate, span.to / kRate);
    if (d.maxAbs <= kSameTolerance)
        add(s, Status::Pass, "11.6", id,
            fmt("slept %zu time(s) (%s) and woke %u time(s); the output equals processing every block (%s)", z.asleep.size(),
                spans.c_str(), z.wakes, diffText(d).c_str()));
    else
    {
        // A free-running modulation whose phase a sleep shifts changes the waveform after the wake but not what is heard
        // (SPEC 11.6): only a clear change of level fails.
        const Diff level = compareLevels(n, z);
        const bool heard = level.maxAbs > kClearDifference;
        add(s, heard ? Status::Fail : Status::Warn, "11.6", id,
            fmt(heard ? "slept and woke (%s), and after a wake the output's level differs from processing every block (%s, "
                        "level %s; SPEC 11.6: sleeping must not change what is heard)"
                      : "slept and woke (%s); after a wake the waveform differs from processing every block but its level "
                        "does not (%s, level %s): a free-running modulation's phase, which SPEC 11.6 allows",
                spans.c_str(), diffText(d).c_str(), diffText(level).c_str()));
    }
}

} // namespace sp16plugins::check
