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

## The six encoders: remote-controls pages

The host puts slots 1 to 6 of the plug-in's `clap.remote-controls` pages on the six encoders, one page at a time;
it may offer slots 7 and 8 with SHIFT. The template's synth has two pages:

```cpp
const RemotePage kSynthPages[] = {
    {"Sound", {kWave, kCutoff, kResonance, kFilterEnv, kVibrato, kLevel, kNone, kNone}},
    {"Envelope", {kAttack, kDecay, kSustain, kRelease, kNone, kNone, kNone, kNone}},
};
```

- Put the six most useful controls of a page in slots 1 to 6, in the order they sit on the hardware.
- Name pages with short words; the host shows the name.
- A host without remote-controls support pages through the automatable parameters six at a time, in the plug-in's
  order. The template orders its parameters so that both ways give the same two pages.
- Version 1 of the screen extension can also name the encoders (`knobs()` in `screen-v1.h`), for hosts that have only
  version 1. The template leaves it out and relies on the order instead ([screen.md](screen.md)).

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

The queue drains in `process` or `flush`. Its fixed size lets the screen decline edits when it fills, and it
reserves room to finish every admitted drag. If `try_push` returns false, the plug-in resumes at that event
on a later call. After a refusal in `flush`, the template asks for a main-thread callback to request another
flush. In `process`, it stays awake while reports are pending.

State and preset loads supersede queued values. The template also skips queued values when host edits target
the same parameter. It still finishes gestures whose `BEGIN` reached the host. For reported values from
internal MIDI mapping, use `CLAP_EVENT_DONT_RECORD` to avoid recording the same movement as both MIDI and
parameter automation ([SPEC 6.7](../SPEC.md#6-parameters-and-the-encoders)).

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
