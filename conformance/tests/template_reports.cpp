// SPDX-License-Identifier: MIT
#include "plugin_base.h"

#include <cstdio>
#include <cstring>
#include <vector>

namespace
{
constexpr clap_plugin_descriptor_t kDescriptor{};
constexpr tpl::ParamInfo kParams[] = {
    {7, "Cutoff", 0.0, 1.0, 0.0, CLAP_PARAM_IS_AUTOMATABLE, nullptr, nullptr},
    {8, "Resonance", 0.0, 1.0, 0.0, CLAP_PARAM_IS_AUTOMATABLE, nullptr, nullptr},
};
constexpr tpl::PluginDef kDef{&kDescriptor, kParams, tpl::paramCountOf(kParams), nullptr, 0, false, 1};
using Gesture = tpl::PluginBase::Gesture;
constexpr uint16_t kBegin = CLAP_EVENT_PARAM_GESTURE_BEGIN;
constexpr uint16_t kValue = CLAP_EVENT_PARAM_VALUE;
constexpr uint16_t kEnd = CLAP_EVENT_PARAM_GESTURE_END;

int failures = 0;
void expect(bool condition, const char* label)
{
    if (! condition)
    {
        std::fprintf(stderr, "FAIL: %s\n", label);
        ++failures;
    }
}

struct Host
{
    int callbacks = 0, flushes = 0, marks = 0;
    bool keepsStates = true; // false: a host without clap.state (SPEC 14.2)
    clap_host_t api{};

    explicit Host(bool states = true) : keepsStates(states)
    {
        api.clap_version = CLAP_VERSION;
        api.host_data = this;
        api.request_callback = [](const clap_host_t* host) { ++static_cast<Host*>(host->host_data)->callbacks; };
        api.get_extension = [](const clap_host_t* host, const char* id) -> const void* {
            static const clap_host_state_t state{[](const clap_host_t* h) { ++static_cast<Host*>(h->host_data)->marks; }};
            if (std::strcmp(id, CLAP_EXT_STATE) == 0)
                return static_cast<Host*>(host->host_data)->keepsStates ? &state : nullptr;
            static const clap_host_params_t params{nullptr, nullptr, [](const clap_host_t* host) {
                ++static_cast<Host*>(host->host_data)->flushes;
            }};
            return std::strcmp(id, CLAP_EXT_PARAMS) == 0 ? &params : nullptr;
        };
    }
};

struct Report
{
    uint16_t type;
    clap_id id;
    double value;

    bool operator==(const Report& other) const
    {
        return type == other.type && id == other.id && value == other.value;
    }
};

struct Output
{
    size_t limit;
    size_t refused = 0;
    std::vector<Report> reports;
    clap_output_events_t api{this, [](const clap_output_events_t* list, const clap_event_header_t* event) {
        auto& self = *static_cast<Output*>(list->ctx);
        if (self.reports.size() >= self.limit)
        {
            ++self.refused;
            return false;
        }
        if (event->type == kValue)
        {
            const auto& value = *reinterpret_cast<const clap_event_param_value_t*>(event);
            self.reports.push_back({event->type, value.param_id, value.value});
        }
        else
        {
            const auto& gesture = *reinterpret_cast<const clap_event_param_gesture_t*>(event);
            self.reports.push_back({event->type, gesture.param_id, 0.0});
        }
        return true;
    }};

    explicit Output(size_t capacity) : limit(capacity) { reports.reserve(capacity); }
};

struct HostEdit
{
    clap_event_param_value_t event{};
    clap_input_events_t api{&event, [](const clap_input_events_t*) { return 1u; },
                            [](const clap_input_events_t* list, uint32_t) -> const clap_event_header_t* {
                                return &static_cast<const clap_event_param_value_t*>(list->ctx)->header;
                            }};

    HostEdit(double value, uint32_t time = 0)
    {
        event.header = {sizeof event, time, CLAP_CORE_EVENT_SPACE_ID, kValue, 0};
        event.param_id = 7;
        event.note_id = event.port_index = event.channel = event.key = -1;
        event.value = value;
    }
};

class Plugin final : public tpl::PluginBase
{
  public:
    explicit Plugin(Host& host) : PluginBase(&host.api, kDef) { clapPlugin()->init(clapPlugin()); }

    void flush(Output& out, const clap_input_events_t* in = nullptr)
    {
        const auto* p = clapPlugin();
        static_cast<const clap_plugin_params_t*>(p->get_extension(p, CLAP_EXT_PARAMS))->flush(p, in, &out.api);
    }

    void load()
    {
        const double values[] = {0.25, 0.125};
        setAllFromMain(values);
    }

  private:
    clap_process_status onProcess(const clap_process_t* p) override
    {
        slices(p, [](uint32_t, uint32_t) {}, [this](const clap_event_header_t* e) { paramEvent(e); });
        return CLAP_PROCESS_SLEEP;
    }
};

void flushResumes()
{
    Host host;
    Plugin plugin(host);
    plugin.editFromScreen(0, 0.5, Gesture::Single);
    Output begin(1);
    plugin.flush(begin);
    expect(begin.reports == std::vector<Report>{{kBegin, 7, 0.0}} && begin.refused == 1,
           "flush stops at the first refusal");
    expect(host.callbacks == 1, "a refused flush requests a main-thread callback");
    const auto* p = plugin.clapPlugin();
    p->on_main_thread(p);
    expect(host.flushes == 2, "the main-thread callback asks for a new flush");

    Output value(1);
    plugin.flush(value);
    Output end(1);
    plugin.flush(end);
    expect(value.reports == std::vector<Report>{{kValue, 7, 0.5}} &&
               end.reports == std::vector<Report>{{kEnd, 7, 0.0}},
           "a one-event output list receives BEGIN, VALUE and END in separate calls");
}

void newerHostEditWins()
{
    Host host;
    Plugin plugin(host);
    const auto* p = plugin.clapPlugin();
    expect(p->activate(p, 44100.0, 1, 64) && p->start_processing(p), "start processing");

    plugin.editFromScreen(0, 0.5, Gesture::Single);
    plugin.editFromScreen(1, 0.375, Gesture::Single);
    Output begin(1);
    clap_process_t block{};
    block.frames_count = 8;
    block.out_events = &begin.api;
    expect(p->process(p, &block) == CLAP_PROCESS_CONTINUE, "process stays awake after a refusal");

    HostEdit automation(0.75, 4);
    block.in_events = &automation.api;
    Output retry(0);
    block.out_events = &retry.api;
    expect(p->process(p, &block) == CLAP_PROCESS_CONTINUE && plugin.value(0) == 0.75,
           "host automation applies even if reports are still blocked");

    Output remaining(8);
    block.in_events = nullptr;
    block.out_events = &remaining.api;
    expect(p->process(p, &block) == CLAP_PROCESS_SLEEP && remaining.reports == std::vector<Report>{
               {kEnd, 7, 0.0}, {kBegin, 8, 0.0}, {kValue, 8, 0.375}, {kEnd, 8, 0.0}},
           "a retried value cannot overwrite automation from the preceding block or suppress another parameter");

    plugin.editFromScreen(0, 0.625, Gesture::Single);
    Output sameBlock(8);
    block.in_events = &automation.api;
    block.out_events = &sameBlock.api;
    p->process(p, &block);
    expect(sameBlock.reports == std::vector<Report>{{kBegin, 7, 0.0}, {kEnd, 7, 0.0}} &&
               plugin.value(0) == 0.75, "a queued value cannot overwrite automation in the same block");
    p->stop_processing(p);
    p->deactivate(p);
}

void loadCancelsDrag()
{
    Host host;
    Plugin plugin(host);
    plugin.editFromScreen(0, 0.75, Gesture::Begin);
    plugin.editFromScreen(1, 0.875, Gesture::Begin);
    Output begin(1);
    plugin.flush(begin);
    plugin.load();
    plugin.editFromScreen(0, 1.0, Gesture::None);
    plugin.editFromScreen(1, 1.0, Gesture::End);

    Output remaining(8);
    plugin.flush(remaining);
    expect(begin.reports == std::vector<Report>{{kBegin, 7, 0.0}} &&
               remaining.reports == std::vector<Report>{{kEnd, 7, 0.0}} &&
               plugin.value(0) == 0.25 && plugin.value(1) == 0.125,
           "a load replaces stale values and finishes only the gestures that reached the host");
}

void fullQueueKeepsDragPaired()
{
    Host host;
    Plugin plugin(host);
    plugin.editFromScreen(0, 0.5, Gesture::Begin);
    for (int i = 0; i < 600; ++i)
        plugin.editFromScreen(0, 0.625, Gesture::None);
    plugin.editFromScreen(1, 0.75, Gesture::Single);
    plugin.editFromScreen(0, 1.0, Gesture::End);

    Output remaining(610);
    plugin.flush(remaining);
    const auto& reports = remaining.reports;
    expect(reports.size() >= 4 && reports.front() == Report{kBegin, 7, 0.0} &&
               reports[reports.size() - 2] == Report{kValue, 7, 1.0} &&
               reports.back() == Report{kEnd, 7, 0.0} && plugin.value(0) == 1.0 && plugin.value(1) == 0.0,
           "a full queue reserves the final value and END, and declines a new gesture whole");
}

void editsMarkTheState()
{
    Host host;
    Plugin plugin(host);
    plugin.editFromScreen(0, 0.5, Gesture::Single);
    expect(host.marks == 1, "a tap that changed a value marks the state unsaved");
    plugin.editFromScreen(0, 0.5, Gesture::Single);
    expect(host.marks == 1, "a tap that changed nothing does not");

    plugin.editFromScreen(0, 0.5, Gesture::Begin);
    plugin.editFromScreen(1, 0.25, Gesture::Begin);
    plugin.editFromScreen(0, 0.625, Gesture::None);
    plugin.editFromScreen(1, 0.375, Gesture::None);
    plugin.editFromScreen(0, 0.75, Gesture::End);
    expect(host.marks == 1, "a drag of two parameters does not mark the state while one is still held");
    plugin.editFromScreen(1, 0.375, Gesture::End);
    expect(host.marks == 2, "the end of the drag marks it once");

    plugin.editFromScreen(0, 0.875, Gesture::Begin);
    plugin.endScreenGesture(0);
    expect(host.marks == 3, "a page that closes during a drag marks it");

    plugin.editFromScreen(0, 1.0, Gesture::Begin);
    plugin.load();
    plugin.editFromScreen(0, plugin.value(0), Gesture::Single);
    expect(host.marks == 3, "a load ends a drag without a mark");

    HostEdit turn(0.125);
    Output out(16);
    plugin.flush(out, &turn.api);
    expect(plugin.value(0) == 0.125 && host.marks == 3, "the host's own edit needs no mark");

    for (int i = 0; i < 600; ++i)
        plugin.editFromScreen(0, 0.5 + (i % 2) * 0.25, Gesture::Single);
    const int full = host.marks;
    const double kept = plugin.value(0);
    plugin.editFromScreen(0, 1.0 - kept, Gesture::Single);
    expect(plugin.value(0) == kept && host.marks == full, "an edit a full queue declines does not mark it");

    Host plain(false);
    Plugin alone(plain);
    alone.editFromScreen(0, 0.5, Gesture::Single);
    expect(alone.value(0) == 0.5 && plain.marks == 0, "a host without clap.state is no trouble");
}
} // namespace

int main()
{
    flushResumes();
    newerHostEditWins();
    loadCancelsDrag();
    fullQueueKeepsDragPaired();
    editsMarkTheState();
    return failures != 0;
}
