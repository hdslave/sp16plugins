// SPDX-License-Identifier: MIT
//
// The checks, one group per SPEC topic. Each group makes its own instances, so a group can run in its own process.
#include "check.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <optional>
#include <set>

namespace sixteen::check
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

// PASS when b matches a; `mismatch` (FAIL) when not, unless two fresh renders of the reference differ too (then WARN).
void judgeSame(Session& s, const char* section, const std::string& id, const std::string& what, const Audio& a,
               const Audio& b, const std::function<bool(Audio&)>& again, Status mismatch = Status::Fail)
{
    const Diff d = compare(a, b);
    if (d.maxAbs <= kSameTolerance)
    {
        add(s, Status::Pass, section, id, what + ": " + diffText(d));
        return;
    }
    Audio a2;
    if (again && again(a2) && compare(a, a2).maxAbs > kSameTolerance)
    {
        add(s, Status::Warn, section, id,
            what + ": not judged, two fresh instances given the same input already differ (" +
                diffText(compare(a, a2)) + ")");
        return;
    }
    add(s, mismatch, section, id, what + ": " + diffText(d) + fmt(" (tolerance %g)", kSameTolerance));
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

    // 6.1 parameters
    const auto* pext = in->ext<clap_plugin_params_t>(CLAP_EXT_PARAMS);
    std::vector<Instance::Param> params;
    std::set<clap_id> ids;
    if (! pext)
        add(s, Status::Info, "6.1", id, "no clap.params");
    else
    {
        const uint32_t n = pext->count ? pext->count(in->plugin()) : 0;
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
            if (! pext->get_value || ! pext->get_value(in->plugin(), info.id, &v))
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
    Audio a;
    if (auto i2 = make(s, id))
    {
        a = render(*i2, basic(*i2, 1.0));
        if (a.error)
            add(s, Status::Fail, "3.2", id, a.errorText);
        else if (a.nonFinite)
            add(s, Status::Fail, "3", id, "output is not finite (NaN or infinity) at " + seconds(a.nonFiniteAt));
        else
            add(s, Status::Info, "3", id, fmt("1 s render: %llu process calls, peak %.3g", static_cast<unsigned long long>(a.calls), peak(a)));
    }

    // 14.2: a host that offers only clap.log and clap.params; 14.3: other host name, vendor, url and version strings.
    const Scenario plain = in2Scenario(s, id);
    Audio full, bare, strings;
    if (renderFresh(s, id, plain, {}, full, "14.2"))
    {
        const auto again = [&](Audio& o) { return renderFresh(s, id, plain, {}, o, "14.2"); };
        if (renderFresh(s, id, plain, {}, bare, "14.2", {}, kit::Host::Offer::LogAndParams))
            judgeSame(s, "14.2", id, "with a host that offers only clap.log and clap.params it sounds the same", full,
                      bare, again);
        if (renderFresh(s, id, plain, {}, strings, "14.3", {}, kit::Host::Offer::OtherStrings))
            judgeSame(s, "14.3", id, "with other host name, vendor, url and version strings it sounds the same", full,
                      strings, again);
    }

    // 3.7: any number of instances, never activated, state-only, destroyed and made again from state at any time.
    {
        std::vector<std::unique_ptr<Instance>> many;
        for (int i = 0; i < 6; ++i)
            if (auto x = make(s, id))
                many.push_back(std::move(x));
        bool ok = many.size() == 6;
        std::vector<uint8_t> saved;
        if (ok)
        {
            const Scenario sc = basic(*many[0], 0.3);
            ok = ! render(*many[0], sc, {Blocks{}, false, true}).error; // stays active while the others come and go
            if (const auto* st = many[1]->ext<clap_plugin_state_t>(CLAP_EXT_STATE)) // a state-only instance
            {
                kit::OStream o;
                ok = st->save(many[1]->plugin(), o.clap()) && ok;
                saved = o.data;
                kit::IStream i(saved);
                ok = st->load(many[1]->plugin(), i.clap()) && ok;
            }
            many[2].reset(); // destroyed, never activated
            if (auto again = make(s, id))
            {
                if (const auto* st = again->ext<clap_plugin_state_t>(CLAP_EXT_STATE))
                {
                    kit::IStream i(saved);
                    ok = st->load(again->plugin(), i.clap()) && ok;
                }
                ok = ! render(*again, sc, {}).error && ok;
            }
            else
                ok = false;
            ok = ! render(*many[3], sc, {}).error && ok;
            many[0]->deactivate();
        }
        many.clear();
        add(s, ok ? Status::Pass : Status::Fail, "3.7", id,
            ok ? "six instances at once: one playing, one state-only, one destroyed unused, one made again from state"
               : "fails with several instances (never activated, state-only, or made again from state)");
    }
}

// ---- 3.2: the same output whatever the block sizes ---------------------------------------------------------------

void groupBlocks(Session& s, const std::string& id)
{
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
        sc.events.push_back({15001, Ev::NoteOn, 67, 3, 0.9});
        sc.events.push_back({20000, Ev::NoteOff, 64, -1});
        sc.events.push_back({30000, Ev::NoteOff, -1, -1});
    }
    else
        sc.signal(0, 0.8);
    if (const auto p = editable(probe->params()))
    {
        // A host edit at a block start, inside a gesture (SPEC 6.1, 6.4).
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
        // SPEC 3.2: a plug-in MUST accept 1 to 64 frames and time by frames; a different output is a warning.
        judgeSame(s, "3.2", id, v.name() + " blocks against 64-frame blocks", a, b, again, Status::Warn);
    }
}

// ---- 4: notes -----------------------------------------------------------------------------------------------------

void groupNotes(Session& s, const std::string& id)
{
    auto probe = make(s, id);
    if (! probe)
        return;
    if (probe->role != Role::Instrument || ! probe->dialect)
    {
        add(s, Status::Skip, "4", id, "not an instrument with a note port");
        return;
    }
    const bool clap = probe->dialect == CLAP_NOTE_DIALECT_CLAP;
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

    Scenario one;
    one.playing = false;
    one.length = frames(11.05);
    one.on(0.05, 60, clap ? 1 : -1).off(1.05, 60, clap ? 1 : -1);
    Audio a;
    if (! renderFresh(s, id, one, {}, a, "4.4"))
        return;
    const bool sustains = peak(a, frames(0.95), frames(1.05)) > thr;
    const uint64_t q = quietFrom(a, thr, frames(1.05));
    if (q >= a.l.size())
    {
        add(s, Status::Warn, "4.4", id,
            "a single note is not quiet within 10 s of its off (a long tail or a stuck note?): release checks skipped");
        return;
    }
    const double release = static_cast<double>(q - frames(1.05)) / kRate;
    add(s, Status::Info, "4", id,
        fmt("a single note %s while held and is quiet %.3f s after its off%s", sustains ? "sounds" : "has died away", release,
            dialect));
    const double slack = release + 0.5;

    // 4.4: an off with -1 releases by key just as an off with the note's id does.
    if (clap)
    {
        Scenario b = one;
        b.events.clear();
        b.on(0.05, 60, -1).off(1.05, 60, -1);
        Audio bb;
        if (renderFresh(s, id, b, {}, bb, "4.4"))
            judgeSame(s, "4.4", id, "a note with id -1 released by key sounds like one released by its id", a, bb,
                      [&](Audio& out) { return renderFresh(s, id, one, {}, out, "4.4"); });

        // Two notes of one key, released by id.
        const double off11 = 0.8 + release + 0.4;
        Scenario two;
        two.playing = false;
        two.length = frames(off11 + release + 1.0);
        two.on(0.05, 60, 10).on(0.30, 60, 11).off(0.80, 60, 10).off(off11, 60, 11);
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

    // Two notes of one key with -1, one off each.
    {
        const double off2 = 0.8 + release + 0.4;
        Scenario two;
        two.playing = false;
        two.length = frames(off2 + release + 1.0);
        two.on(0.05, 60, -1).on(0.30, 60, -1).off(0.80, 60, -1).off(off2, 60, -1);
        Audio t;
        if (renderFresh(s, id, two, {}, t, "4.4"))
        {
            const uint64_t tq = quietFrom(t, thr, frames(off2));
            if (tq > frames(off2 + slack))
                add(s, Status::Fail, "4.4", id, std::string("two notes of one key without ids") + dialect +
                                                    ": still sounding after an off for each");
            else if (sustains && peak(t, frames(off2 - 0.2), frames(off2)) > thr)
                add(s, Status::Fail, "4.4", id,
                    std::string("two notes of one key without ids") + dialect +
                        ": the first off released only one (SPEC 4.4: -1 applies to every held note of the key)");
            else
                add(s, Status::Pass, "4.4", id, std::string("two notes of one key without ids") + dialect + ": handled");
        }
    }

    // 4.5: all-notes-off and the wildcard choke.
    Scenario chord;
    chord.playing = false;
    chord.length = frames(0.8 + slack + 1.0);
    chord.on(0.05, 60, clap ? 1 : -1).on(0.10, 64, clap ? 2 : -1).on(0.15, 67, -1);
    Scenario wild = chord, each = chord, choke = chord;
    wild.off(0.8, -1, -1);
    each.off(0.8, 60, clap ? 1 : -1).off(0.8, 64, clap ? 2 : -1).off(0.8, 67, -1);
    choke.choke(0.8, -1, -1);
    Audio w, e, c;
    if (renderFresh(s, id, wild, {}, w, "4.5") && renderFresh(s, id, each, {}, e, "4.5"))
    {
        const Diff d = compare(w, e);
        const uint64_t wq = quietFrom(w, thr, frames(0.8));
        const std::string what = clap ? "NOTE_OFF with key -1" : "CC 123";
        if (d.maxAbs <= kSameTolerance)
            add(s, Status::Pass, "4.5", id, what + " releases every note, like an off for each (" + diffText(d) + ")");
        else if (wq <= frames(0.8 + slack))
            add(s, Status::Warn, "4.5", id, what + " ends every note but not like an off for each (" + diffText(d) + ")");
        else
            add(s, Status::Fail, "4.5", id, what + " (all-notes-off) left notes sounding");
    }
    // A choke stops the voices at once, though an effect stage inside the plug-in (its reverb) may ring on (SPEC 4.5).
    // From 4 blocks (256 frames) after the choke, over the next 1024 frames, the voices count as stopped when the
    // level is 12 dB below the level just before the choke, or when the output differs from a release of the same
    // notes by at least half the release's level (a choke handled like a release does not differ at all).
    const auto judgeChoke = [&](const Audio& ch, const Audio& rel, double at, const char* section, const std::string& what) {
        const uint64_t f = frames(at);
        const double before = peak(ch, f > 1024 ? f - 1024 : 0, f);
        const double after = peak(ch, f + 256, f + 256 + 1024), afterRelease = peak(rel, f + 256, f + 256 + 1024);
        const double gap = compare(ch, rel, f + 256, f + 256 + 1024).maxAbs;
        const uint64_t cq = quietFrom(ch, thr, f);
        const double ms = static_cast<double>(cq - f) * 1000.0 / kRate;
        if (before <= thr)
            add(s, Status::Skip, section, id, what + ": nothing sounds when the choke comes");
        else if (cq <= f + frames(0.02))
            add(s, Status::Pass, section, id, what + fmt(" silences at once (quiet after %.1f ms)", ms));
        else if (cq > frames(at + slack))
            add(s, Status::Fail, section, id, what + " left notes sounding");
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
        Scenario ch, rel;
        ch.playing = rel.playing = false;
        ch.length = rel.length = frames(0.5 + slack + 1.0);
        ch.on(0.05, 60, 5).choke(0.5, 60, 5);
        rel.on(0.05, 60, 5).off(0.5, 60, 5);
        Audio cc, rr;
        if (renderFresh(s, id, ch, {}, cc, "4.4") && renderFresh(s, id, rel, {}, rr, "4.4"))
            judgeChoke(cc, rr, 0.5, "4.4", "a NOTE_CHOKE with the note's id");
    }

    // 4.3: the edges of the key and velocity ranges.
    Scenario edge;
    edge.playing = false;
    edge.length = frames(1.0);
    edge.on(0.05, 0, clap ? 20 : -1, 0.0).on(0.06, 127, clap ? 21 : -1, 1.0).off(0.5, 0, clap ? 20 : -1).off(0.5, 127, clap ? 21 : -1);
    Audio ed;
    if (renderFresh(s, id, edge, {}, ed, "4.3"))
        add(s, Status::Pass, "4.3", id, "keys 0 and 127 with velocities 0 and 1 play without error");
}

// ---- 5: the transport ---------------------------------------------------------------------------------------------

void groupTransport(Session& s, const std::string& id)
{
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
        add(s, Status::Info, "5", id,
            compare(x, z).maxAbs > kSameTolerance ? "the output follows the tempo" : "the output does not depend on the tempo");
}

// ---- 7: state -----------------------------------------------------------------------------------------------------

void groupState(Session& s, const std::string& id)
{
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

    if (state)
    {
        kit::OStream saved;
        if (! state->save(a->plugin(), saved.clap()))
        {
            add(s, Status::Fail, "7.1", id, "state.save returned false");
            return;
        }
        if (saved.data.empty())
            add(s, Status::Warn, "7.1", id, "state.save wrote no bytes (SPEC 8.3: hosts refuse an empty state)");
        kit::OStream chunkedSave(5);
        const bool chunkOk = state->save(a->plugin(), chunkedSave.clap());
        if (! chunkOk || chunkedSave.data != saved.data)
            add(s, Status::Warn, "7.1", id,
                "state.save into a stream that takes at most 5 bytes per call gives other bytes (CLAP lets a stream take fewer)");
        const Audio ra = render(*a, sc);
        if (ra.error || ra.nonFinite)
        {
            add(s, Status::Fail, "7.1", id, "the edited instance does not render: " + ra.errorText);
            return;
        }
        a.reset();
        Audio rb;
        const auto loadInto = [&](std::size_t chunk) {
            return [&, chunk](Instance& b) {
                kit::IStream stream(saved.data, chunk);
                const auto* st = b.ext<clap_plugin_state_t>(CLAP_EXT_STATE);
                if (! st || ! st->load(b.plugin(), stream.clap()))
                {
                    add(s, chunk == SIZE_MAX ? Status::Fail : Status::Warn, "7.1", id,
                        chunk == SIZE_MAX ? "state.load of its own state returned false into a fresh instance"
                                          : fmt("state.load fails when the stream returns at most %zu bytes per read "
                                                "(CLAP stream.h allows it)",
                                                chunk));
                    return false;
                }
                b.pump();
                return true;
            };
        };
        if (renderFresh(s, id, sc, {}, rb, "7.1", loadInto(SIZE_MAX)))
        {
            judgeSame(s, "7.1", id, fmt("its state (%zu bytes) loaded into a fresh instance sounds the same", saved.data.size()),
                      ra, rb, [&](Audio& out) { return renderFresh(s, id, sc, {}, out, "7.1", sameEdits); });
            Audio rd;
            if (renderFresh(s, id, sc, {}, rd, "7.1") && compare(ra, rd).maxAbs <= kSameTolerance)
                add(s, Status::Info, "7.1", id, "the parameter edits do not change this scenario's output: the round trip proves little");
        }
        Audio rc;
        if (renderFresh(s, id, sc, {}, rc, "7.1", loadInto(3)) && compare(ra, rc).maxAbs > kSameTolerance)
            add(s, Status::Warn, "7.1", id, "a state read 3 bytes at a time sounds different (" + diffText(compare(ra, rc)) + ")");
        // The bytes after a round trip.
        if (auto b = make(s, id))
        {
            kit::IStream stream(saved.data);
            const auto* st = b->ext<clap_plugin_state_t>(CLAP_EXT_STATE);
            kit::OStream again;
            if (st && st->load(b->plugin(), stream.clap()) && st->save(b->plugin(), again.clap()))
                add(s, Status::Info, "7.1", id,
                    again.data == saved.data ? "saving a loaded state gives the same bytes"
                                             : fmt("saving a loaded state gives other bytes (%zu, was %zu)",
                                                   again.data.size(), saved.data.size()));
        }
        return;
    }

    // 7.2: params-v1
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
            if (it == infos.end() || (it->second.flags & CLAP_PARAM_IS_READONLY) || ! std::isfinite(value))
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
    judgeSame(s, "7.2", id, fmt("params-v1 text (%zu bytes) applied to a fresh instance sounds the same", text.size()), ra,
              rb, [&](Audio& out) { return renderFresh(s, id, sc, {}, out, "7.2", sameEdits); });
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
    Audio rd;
    if (renderFresh(s, id, sc, {}, rd, "7.2") && compare(ra, rd).maxAbs <= kSameTolerance)
        add(s, Status::Info, "7.2", id, "the parameter edits do not change this scenario's output: the round trip proves little");
}

// ---- 8.1: bundled presets -----------------------------------------------------------------------------------------

namespace
{
struct FoundPreset
{
    std::string name, key;
    std::vector<std::string> pluginIds; // clap ids only
    bool namesAny = false;
};

struct Indexer
{
    std::vector<clap_preset_discovery_location_t> locations;
    std::vector<std::string> names, paths;
    std::vector<bool> hasPath;
};

struct Receiver
{
    std::vector<FoundPreset> presets;
    std::string error;
};
} // namespace

void groupPresets(Session& s, const std::string& id)
{
    auto in = make(s, id);
    if (! in)
        return;
    const auto* load = in->ext<clap_plugin_preset_load_t>(CLAP_EXT_PRESET_LOAD, CLAP_EXT_PRESET_LOAD_COMPAT);
    const auto* factory = s.lib.presetFactory();
    if (! factory)
    {
        add(s, load ? Status::Info : Status::Skip, "8.1", id,
            load ? "has clap.preset-load but the file has no preset discovery" : "no bundled presets");
        return;
    }
    std::vector<FoundPreset> found;
    const uint32_t providers = factory->count ? factory->count(factory) : 0;
    for (uint32_t i = 0; i < providers; ++i)
    {
        const auto* d = factory->get_descriptor ? factory->get_descriptor(factory, i) : nullptr;
        if (! d || ! d->id)
        {
            add(s, Status::Fail, "8.1", id, fmt("preset provider %u has no descriptor", i));
            continue;
        }
        Indexer idx;
        clap_preset_discovery_indexer_t indexer{};
        indexer.clap_version = CLAP_VERSION;
        indexer.name = "sixteen-check";
        indexer.vendor = "sixteen-clap";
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
            x.paths.push_back(l->location ? l->location : "");
            return true;
        };
        indexer.declare_soundpack = [](const clap_preset_discovery_indexer_t*, const clap_preset_discovery_soundpack_t* p) {
            return p != nullptr;
        };
        indexer.get_extension = [](const clap_preset_discovery_indexer_t*, const char*) -> const void* { return nullptr; };
        const auto* provider = factory->create ? factory->create(factory, &indexer, d->id) : nullptr;
        if (! provider)
        {
            add(s, Status::Fail, "8.1", id, fmt("preset provider %s could not be created", d->id));
            continue;
        }
        if (! provider->init || ! provider->init(provider))
        {
            add(s, Status::Fail, "8.1", id, fmt("preset provider %s: init returned false", d->id));
            provider->destroy(provider);
            continue;
        }
        for (std::size_t k = 0; k < idx.locations.size(); ++k)
        {
            const auto& l = idx.locations[k];
            if (l.kind == CLAP_PRESET_DISCOVERY_LOCATION_FILE)
            {
                add(s, Status::Info, "8.1", id,
                    fmt("provider %s declares a FILE location \"%s\" (SPEC 8.1: a host MAY support it; not checked)", d->id,
                        idx.names[k].c_str()));
                continue;
            }
            if (l.kind != CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN)
                continue;
            if (idx.hasPath[k])
                add(s, Status::Fail, "8.1", id,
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
                add(s, Status::Fail, "8.1", id, fmt("provider %s: get_metadata(PLUGIN) returned false", d->id));
            if (! r.error.empty())
                add(s, Status::Warn, "8.1", id, fmt("provider %s reported an error: %s", d->id, r.error.c_str()));
            found.insert(found.end(), r.presets.begin(), r.presets.end());
        }
        provider->destroy(provider);
    }

    // SPEC 8.1: list the presets that name this plug-in, and in a file with a single plug-in those that name none.
    const auto* plugins = s.lib.pluginFactory();
    const bool single = plugins && plugins->get_plugin_count && plugins->get_plugin_count(plugins) == 1;
    std::vector<FoundPreset> listed;
    int named = 0, none = 0, other = 0;
    for (const auto& p : found)
    {
        const bool names = std::find(p.pluginIds.begin(), p.pluginIds.end(), id) != p.pluginIds.end();
        if (names)
            ++named;
        else if (! p.namesAny)
        {
            ++none;
            if (! single)
                continue;
        }
        else
        {
            ++other;
            continue;
        }
        listed.push_back(p);
    }
    if (found.empty())
    {
        add(s, Status::Skip, "8.1", id, "no bundled presets in PLUGIN locations");
        return;
    }
    add(s, Status::Info, "8.1", id,
        fmt("%zu bundled preset(s) found; for this plug-in %d name it, %d name none (%s), %d name another plug-in (not "
            "listed)",
            found.size(), named, none, single ? "listed: the file has one plug-in" : "not listed: the file has several",
            other));
    if (! load)
    {
        if (! listed.empty())
            add(s, Status::Fail, "8.1", id, fmt("%zu preset(s) are listed for it but it has no clap.preset-load", listed.size()));
        return;
    }
    int failures = 0, tried = 0;
    const std::size_t cap = 64;
    for (const auto& p : listed)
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
        if (! load->from_location(in->plugin(), CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, p.key.c_str()))
        {
            add(s, Status::Fail, "8.1", id, "could not load its own preset \"" + p.name + "\" (key " + p.key + ")");
            ++failures;
        }
        in->pump();
    }
    if (! failures)
        add(s, Status::Pass, "8.1", id,
            fmt("loaded %d listed preset(s) through clap.preset-load%s", tried, listed.size() > cap ? " (the first 64)" : ""));
    // After the loads it still plays.
    const Audio a = render(*in, basic(*in, 0.5));
    if (a.error || a.nonFinite)
        add(s, Status::Fail, "8.1", id, "after loading presets it does not render: " + a.errorText);
    // The last preset's state round trip (SPEC 7.1, 8.4).
    const auto* state = in->ext<clap_plugin_state_t>(CLAP_EXT_STATE);
    if (state && ! listed.empty())
    {
        const auto& p = listed[std::min(listed.size(), cap) - 1];
        const Scenario sc = basic(*in, 1.0);
        const auto loadPreset = [&](Instance& b) {
            const auto* l = b.ext<clap_plugin_preset_load_t>(CLAP_EXT_PRESET_LOAD, CLAP_EXT_PRESET_LOAD_COMPAT);
            return l && l->from_location(b.plugin(), CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, p.key.c_str());
        };
        Audio ra, rb;
        std::vector<uint8_t> bytes;
        const auto loadState = [&](Instance& b) {
            kit::IStream st(bytes);
            const auto* x = b.ext<clap_plugin_state_t>(CLAP_EXT_STATE);
            return x && x->load(b.plugin(), st.clap());
        };
        auto src = make(s, id);
        if (src && loadPreset(*src))
        {
            kit::OStream out;
            if (state->save(src->plugin(), out.clap()))
            {
                bytes = out.data;
                ra = render(*src, sc);
                if (renderFresh(s, id, sc, {}, rb, "7.1", loadState))
                    judgeSame(s, "7.1", id, "the state of preset \"" + p.name + "\" loaded into a fresh instance sounds the same",
                              ra, rb, [&](Audio& o) { return renderFresh(s, id, sc, {}, o, "7.1", loadPreset); });
            }
        }
    }
}

// ---- 9: the plug-in's screen --------------------------------------------------------------------------------------

namespace
{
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
    bool canaryIntact() const
    {
        for (std::size_t i = 0; i < px.size(); ++i)
        {
            const std::size_t x = i % stride, y = i / stride;
            if ((x >= w || y >= h) && px[i] != kCanary)
                return false;
        }
        return true;
    }
};

bool inside(const sixteen_screen_rect_t& r, uint16_t w, uint16_t h)
{
    return r.x >= 0 && r.y >= 0 && r.x + r.width <= w && r.y + r.height <= h;
}

// Checks one version 2 render: rectangles in the canvas, no pixel changed outside them, nothing written outside it.
bool checkRender2(Session& s, const std::string& id, const std::string& what, Surface& sf,
                  const std::vector<uint32_t>& before, uint32_t n, const sixteen_screen_rect_t* rects, uint32_t maxDirty,
                  bool full)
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
        std::size_t outside = 0;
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
                outside += covered ? 0 : 1;
            }
        if (outside)
        {
            add(s, Status::Fail, "9.1", id,
                fmt("%s: render changed %zu pixel(s) outside the dirty rectangles it reported", what.c_str(), outside));
            ok = false;
        }
    }
    if (! sf.canaryIntact())
    {
        add(s, Status::Fail, "9.1", id, what + ": render wrote outside the canvas (row padding or past the last row)");
        ok = false;
    }
    return ok;
}

uint32_t nowMs()
{
    using namespace std::chrono;
    return static_cast<uint32_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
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
    bool ok = true;
    auto doRender = [&](bool full, const std::string& what) {
        const std::vector<uint32_t> before = sf.px;
        surface.now_ms = nowMs();
        std::fill(std::begin(rects), std::end(rects), sixteen_screen_rect_t{0, 0, 0, 0});
        const uint32_t n = scr->render(p, &surface, full, rects, SIXTEEN_SCREEN_MAX_DIRTY);
        ++renders;
        ok = checkRender2(s, id, what, sf, before, n, rects, SIXTEEN_SCREEN_MAX_DIRTY, full) && ok;
    };
    // The host renders only when asked (SPEC 9.1): after request_redraw, a consumed input, or a new canvas.
    auto renderIfAsked = [&](bool consumed, const std::string& what) {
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
    in.deactivate();
    if (ok)
        add(s, Status::Pass, "9.1", id,
            fmt("version 2: %ux%u canvas (preferred %ux%u), %d render(s), dirty rectangles inside the canvas; %d redraw "
                "request(s) while playing",
                w, h, pw, ph, renders, requests));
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
    bool ok = true;
    auto checkCanary = [&](const char* what) {
        if (! sf.canaryIntact())
        {
            add(s, Status::Fail, "9.2", id, std::string(what) + ": render wrote outside the 780x285 canvas");
            ok = false;
        }
    };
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
    if (ok)
        add(s, Status::Pass, "9.2", id, "version 1: 780x285 canvas painted in full when forced, false only when unchanged");
}
} // namespace

void groupScreen(Session& s, const std::string& id)
{
    // Version 2, as a host that has it.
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
    // Version 1, as a host that has only version 1 (it never asks for version 2).
    if (auto b = make(s, id))
        if (const auto* scr = b->ext<sixteen_plugin_screen_v1_t>(SIXTEEN_EXT_SCREEN_V1))
        {
            v1 = true;
            screenV1(s, id, *b, scr);
        }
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
    auto probe = make(s, id);
    if (! probe)
        return;
    Scenario sc;
    sc.length = frames(7.5);
    if (probe->role == Role::Instrument)
        sc.on(0.1, 60, 1).off(0.4, 60, 1).on(0.15, 64, 2, 0.6).off(0.5, 64, 2).on(6.5, 67, 3, 0.9).off(6.8, 67, 3);
    else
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
    static const char* const why[] = {"ERROR", "CONTINUE (3450 quiet blocks)", "CONTINUE_IF_NOT_QUIET (a quiet block)",
                                      "TAIL (its tail of quiet)", "SLEEP"};
    static const char* const section[] = {"11", "11.4", "11.2", "11.3", "11.1"};
    bool bad = false;
    for (const auto& span : z.asleep)
    {
        const double p = peak(n, span.from, span.to);
        if (p > kSounding)
        {
            Diff d = compare(n, z, span.from, span.to);
            const bool known = span.why >= 0 && span.why <= 4;
            add(s, Status::Fail, known ? section[span.why] : "11", id,
                fmt("asleep from %s (after %s) but processing on gives peak %.3g at %s", seconds(span.from).c_str(),
                    known ? why[span.why] : "?", p, seconds(d.at).c_str()));
            bad = true;
            break;
        }
    }
    if (bad)
        return;
    const Diff d = compare(n, z);
    std::string spans;
    for (const auto& span : z.asleep)
        if (span.to - span.from >= frames(0.01))
            spans += (spans.empty() ? "" : ", ") + fmt("%.2f-%.2f s", span.from / kRate, span.to / kRate);
    if (d.maxAbs <= kSameTolerance)
        add(s, Status::Pass, "11", id,
            fmt("slept %zu time(s) (%s) and woke %u time(s); the output equals processing every block (%s)", z.asleep.size(),
                spans.c_str(), z.wakes, diffText(d).c_str()));
    else
        add(s, Status::Warn, "11.5", id,
            fmt("slept and woke (%s), but after a wake the output differs from processing every block (%s; free-running "
                "modulation?)",
                spans.c_str(), diffText(d).c_str()));
}

} // namespace sixteen::check
