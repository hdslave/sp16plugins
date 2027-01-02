# Parameters and the six encoders

Parameters are what the host saves, automates and puts on the unit's six encoders. The rules are in SPEC 6
(Parameters and the encoders); the template's shared code is `template/src/plugin_base.h` and `.cpp`.

## Describing parameters

Each plug-in describes its parameters in a table; `PluginBase` serves it through `clap.params`:

```cpp
const ParamInfo kSynthParams[kSynthParamCount] = {
    {kWave, "Wave", 0, 1, 0, kAuto | CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM, waveText, waveFromText},
    {kCutoff, "Cutoff", 0, 1, 0.6, kAuto, units::hzText, units::hzFromText},
    {kResonance, "Resonance", 0, 1, 0.2, kAuto, units::percentText, units::percentFromText},
    // ...
    {kLevel, "Level", -48, 6, -12, kAuto, units::dbText, nullptr},
```

- **Ids** are stored in projects, automation and presets. Number them yourself, never reuse or renumber one, and add
  new parameters with new ids.
- **Ranges.** The host steps a value in a straight line between minimum and maximum, and step sizes, acceleration
  and fine adjustment are its own. Choose the range so that a straight line feels even: the template stores cutoff
  and envelope times as 0 to 1 and maps them through a curve (`units.h`), so one encoder detent is the same musical
  step anywhere on the dial. A level in decibels is already even.
- **Choices** (a waveform, a filter mode) are `CLAP_PARAM_IS_STEPPED` with integer values, plus
  `CLAP_PARAM_IS_ENUM` so hosts show names rather than numbers.
- **Text.** `value_to_text` is what the host shows on the encoder strip and its own pages; `text_to_value` reads what
  a user types. Short texts read best on the unit: "1.26 kHz", "320 ms", "60 %".
- Mark parameters `CLAP_PARAM_IS_AUTOMATABLE` when the host may record and play them back. Hosts offer automatable
  parameters on the encoders when a plug-in has no remote-controls pages.

## Where values live, and on which thread

The template keeps each value in one `std::atomic<double>`, read by everyone:

- The host's edits reach the audio thread: as `CLAP_EVENT_PARAM_VALUE` events inside `process`, at any frame of
  the block, or through `clap.params` `flush` when the plug-in is not processing. `flush` runs on the audio thread
  while the plug-in is active and on the main thread while it is not (SPEC 10, Threads and lifecycle).
- `get_value`, the saved state and the screen read the same atomics from the main thread.
- The plug-in's own edits (its screen, a state or preset load) store into the atomics on the main thread; the audio
  thread picks them up at the start of the next block (`PluginBase::syncParams`).

Handle a `PARAM_VALUE` at its frame, like a note, so the result does not depend on where the host cut the block.
The template's `slices` loop passes every event to the plug-in at its frame; `paramEvent` stores it and calls
`onParamChanged`:

```cpp
void Synth::onParamChanged(uint32_t index, double v)
{
    switch (PluginBase::param(index).id)
    {
    case kCutoff:
        cutoff_.setTarget(static_cast<float>(v));
        break;
    // ...
```

### Glide, don't jump

A value that jumps makes a click or a "zipper" as the encoder turns. The template glides cutoff, resonance and level
to each new value in a straight line over 10 ms (`Ramp` in `dsp.h`), one step per frame. Because the line ends
exactly on the target, the plug-in knows when nothing moves any more, which it needs before it may sleep
(SPEC 11, Sleep). When the plug-in is activated it jumps straight to the current values, so a state loaded before
activation sounds at once.

A finger, an encoder, automation or a step lock can move a value from one end to the other in a single event, so test
the jump and not only a slow turn (SPEC 6.9). A glide of 3 to 30 ms, counted in frames, removes the click and still
feels immediate.

Check mixes and delay times too, not only levels and cutoffs: a delay time that is held for a control period and then
jumps clicks at every period, and feedback repeats each click. Move a delay time or read position a little on every
sample, and read between samples; a fast move is then heard as a bend in pitch, as on a tape. A wet/dry mix or a pan
needs the same care as a level. Choices (`CLAP_PARAM_IS_STEPPED`) cannot glide: where switching one clicks, fade the
old setting out and the new one in.

## The six encoders: remote-controls pages

The host puts slots 1 to 6 of the plug-in's `clap.remote-controls` pages on the six encoders, one page at a time;
it may offer slots 7 and 8 with SHIFT. The template's synth has two pages:

```cpp
const RemotePage kSynthPages[] = {
    {"Sound", {kWave, kCutoff, kResonance, kFilterEnv, kVibrato, kLevel, kNone, kNone}},
    {"Envelope", {kAttack, kDecay, kSustain, kRelease, kNone, kNone, kNone, kNone}},
};
```

- Put the six most useful controls of a page in slots 1 to 6, in the order they sit on the hardware. Leave slots 7
  and 8 at `CLAP_INVALID_ID`, since a host need not offer them.
- When your own screen draws the controls, order the slots as the player reads that section (SPEC 6.2). Encoder 1 is
  then its first control and the last encoder in use its last, and a glance at the screen tells which encoder to turn.
  Read left to right, then down. Controls stacked in a column or group of their own are read top to bottom before the
  group to their right; an even grid is one group, read row by row.
- Put controls that several pages share, such as attack and decay, on the same encoders of each. Where that conflicts
  with the reading order, the shared encoders win.
- Name pages with short words; the host shows the name.
- When your screen has tabs or sections, call `suggest_page` with the matching page every time the screen opens and
  every time a tab is tapped ([below](#keep-the-encoders-on-the-page-you-show)).
- When the slots of a page change, for example with a mode, call `clap_host_remote_controls.changed`.
- A host without remote-controls support pages through the automatable parameters six at a time, in the plug-in's
  order. The template orders its parameters so that both ways give the same two pages.
- Version 1 of the screen extension can also name the encoders (`knobs()` in `screen-v1.h`), for hosts that have only
  version 1. The template leaves it out and relies on the order instead ([screen.md](screen.md)).

### Keep the encoders on the page you show

A page of encoders and a tab of your screen that disagree are worse than no pages: the player turns "Cutoff" and hears
the attack change. The host's page can move without you, with its own page keys or when another track was open, so
suggest the page each time, also when you believe it is the current one:

```cpp
// Main thread. hostRemote_ is the host's clap.remote-controls, or null.
void MyScreen::showTab(int tab)
{
    tab_ = tab;
    if (hostRemote_ && hostRemote_->suggest_page)
        hostRemote_->suggest_page(host_, kTabPages[tab]); // the page's id, the same tab included
}
```

Call `showTab(tab_)` from `on_open` and on every tap on a tab, the first one and the one already shown included. Do not
call it while the player only turns encoders: a host's own page keys must keep working.

## Gestures

A host can wrap an encoder turn in `CLAP_EVENT_PARAM_GESTURE_BEGIN` and `END`, so it can record one movement as one
automation pass. You do not need to act on them.

When your own page changes a parameter, tell the host the same way: the template's touch pad begins a gesture on
finger down, sends values while it moves, and ends the gesture on finger up.

```cpp
const G g = phase == SIXTEEN_TOUCH_DOWN ? G::Begin : phase == SIXTEEN_TOUCH_UP ? G::End : G::None;
synth_.editFromScreen(synthIndex(kCutoff), cutoff, g);
synth_.editFromScreen(synthIndex(kResonance), resonance, g);
```

The pad moves two parameters, so each axis has a gesture of its own: a `BEGIN` for both when the finger goes down,
before the first value, and an `END` for both when it lifts, even if the finger moved along one axis only (SPEC 6.7).
A host treats a parameter between its `BEGIN` and `END` as held by the player. An axis without a gesture is pulled
back by its automation while the finger is on it, and one without an `END` may stay held.

Every edit the player makes on your screen needs a gesture, not only a drag. For a tap on a button or a step of the
selector, send `BEGIN`, the value and `END` at once; the template's selector does it with `Gesture::Single`. A host takes
a value without a gesture as a change the player did not make, and may ignore it while it automates that parameter (SPEC
6.7).

`editFromScreen` runs on the main thread. It stores the value (heard from the next block), queues a notice for the
host, and asks the host to flush. While the plug-in is active it also asks to process: `flush` sends the notice but
does not apply the value to the sound, so a sleeping plug-in would hear it only at its next wake, and glide to it
then (SPEC 11.6).

```cpp
if (hostParams_ && hostParams_->request_flush)
    hostParams_->request_flush(host_); // the host then calls process or flush, which sends the queue
if (active_ && host_->request_process)
    host_->request_process(host_); // any thread (CLAP)
```

When the gesture ends and a value changed, `editFromScreen` also marks the state unsaved, once for the whole drag
(SPEC 7.6). For what your page changes without `editFromScreen`, call `stateChanged()` yourself
([State and presets](state-and-presets.md#tell-the-host-what-your-page-changed)).

The queue drains in `process` or `flush`. Its fixed size lets the screen decline edits when it fills, and it
reserves room to finish every admitted drag. If `try_push` returns false, the plug-in resumes at that event
on a later call. After a refusal in `flush`, the template asks for a main-thread callback to request another
flush. In `process`, it stays awake while reports are pending.

State and preset loads supersede queued values. The template also skips queued values when host edits target
the same parameter. It still finishes gestures whose `BEGIN` reached the host. For reported values from
internal MIDI mapping, use `CLAP_EVENT_DONT_RECORD` to avoid recording the same movement as both MIDI and
parameter automation ([SPEC 6.7](../SPEC.md#6-parameters-and-the-encoders)).

### When a host records motion

A host that records knob movements can record your screen's the same way (SPEC 6.7):

- It records the values you report, except those marked `CLAP_EVENT_DONT_RECORD`. Report every value of a drag, not
  only the last, and use the mark for values that follow from something the host already recorded.
- From your `BEGIN` to your `END` it uses your values and keeps automation, step locks and modulation of that
  parameter away.
- When automation ends, it sends the parameter's own value again (SPEC 6.8). That is an ordinary `PARAM_VALUE`: glide
  to it like any other.
- Do not report a value back that you received from the host. The echo would be recorded as a movement of its own, or
  overwrite the value the player set.

## What not to do

- Do not change a parameter's value inside `process` on your own (for example, to follow an LFO). Parameters are the
  user's settings; modulate a copy.
- Do not block the main thread waiting for the audio thread, or the other way round.
- Do not require any host extension besides `clap.log` and `clap.params` (SPEC 14.2), and check every pointer
  `get_extension` returns. The checker runs every plug-in once with a host that offers only those two.

## Checking

Run the checker's groups for this guide ([what they
check](../conformance/README.md#sp16plugins-check-for-plug-in-authors)):

```sh
sp16plugins-check --only basics,blocks,state my-synth/build/template-plugins.clap
```
