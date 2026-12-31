# Notes, voices and the transport

How an instrument receives notes and the tempo, with the template's synth (`template/src/synth.cpp`) as the example.
The rules are in SPEC 4 (Notes) and SPEC 5 (Transport).

## The note port

An instrument offers `clap.note-ports` with one input port that takes the CLAP dialect. The host then sends
`CLAP_EVENT_NOTE_ON`, `NOTE_OFF` and `NOTE_CHOKE` events to it.

```cpp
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
```

List `CLAP_PLUGIN_FEATURE_INSTRUMENT` in the descriptor's features as well: the checker tells instruments from
effects by it, and a host's plug-in list may too.

## Live audio and notes

A harmonizer can play notes from the pads while shifting a microphone on LINE IN. Declare the ordinary
instrument feature, a note input and a mono or stereo main audio input and output. Return the following
extension from the plug-in's `get_extension` for `SIXTEEN_EXT_AUDIO_INPUT` (SPEC 3.9).

```cpp
#include <sixteen/audio-input.h>

// Each instance owns its route. Initialize it to SIXTEEN_INPUT_NONE.
static void CLAP_ABI setSource(const clap_plugin_t* p, uint32_t source)
{
    static_cast<MyPlugin*>(p->plugin_data)->source = source;
}

static const sixteen_plugin_audio_input_t audioInput = {
    sizeof(sixteen_plugin_audio_input_t), SIXTEEN_AUDIO_INPUT_VERSION, setSource
};
```

A supporting host calls this on the main thread while the instance is inactive. With
`SIXTEEN_INPUT_EXTERNAL`, read the main input in `process` and apply notes at their frame offsets.
If audio stops, keep held keys until their matching release or reset. If the player is silent between
words, the next audible input wakes the plug-in. A host without the extension may supply only silence.

To offer the same plug-in as an insert, also advertise `CLAP_PLUGIN_FEATURE_AUDIO_EFFECT`.
With `SIXTEEN_INPUT_TRACK`, use the track audio and make the effect usable without notes, for example
at a stored target pitch. Keep the routing decision out of saved state so two instances can share a
preset while listening to different sources. Keep ordinary CLAP operation available to hosts that never
call `set_source`.

## The sound of other tracks

A vocoder on one track can take its voice from another. Declare a second audio input beside the main one, without the
main flag, and return the following extension for `SIXTEEN_EXT_TRACK_INPUT` (SPEC 3.10). `voiceTrack` is the player's
choice: a parameter of the plug-in, from 0 (none) up, saved in its state.

```cpp
#include <sixteen/track-input.h>

static void CLAP_ABI setTracks(const clap_plugin_t* p, uint32_t count, uint32_t own)
{
    auto& plugin = *static_cast<MyPlugin*>(p->plugin_data); // main thread, inactive; never saved
    plugin.trackCount = count;
    plugin.ownTrack = own;
}

static uint32_t CLAP_ABI wanted(const clap_plugin_t* p, uint32_t inputPort)
{
    const auto& plugin = *static_cast<const MyPlugin*>(p->plugin_data); // audio thread
    return inputPort == kVoicePort && plugin.voiceTrack <= plugin.trackCount ? plugin.voiceTrack : 0;
}

static const sixteen_plugin_track_input_t trackInput = {
    sizeof(sixteen_plugin_track_input_t), SIXTEEN_TRACK_INPUT_VERSION, setTracks, wanted
};
```

Read the port in `process` like any other input. It is silent until the host has the track's sound, for the plug-in's
own track and for a track that makes no sound, so never wait for it. The sound comes before the track's fader: the
player turns the fader down to hear the track through the plug-in alone. Show `ownTrack` and tracks above `trackCount`
as unavailable, and say so when `setTracks` was never called: that host offers no tracks.

## Track transpose

A host's track transpose is part of the key of its steps: with the track at +2, a step at pitch 0 arrives as key 62.
Live keys may arrive with or without it (SPEC 4.3). An instrument that plays every key at its own pitch needs nothing
more. When keys pick something else, the added semitones pick the wrong thing: another chord, another step, another
drum. An instrument whose own sequencer runs without notes does not hear the transpose at all.

If a transposition makes sense for such an instrument, offer `org.sixteen.transpose/1` (SPEC 4.10). The host then
leaves its transpose out of every key it sends you, live keys included, and passes the number of semitones here. It
records a key as it sent it, so the step it makes sounds as the live key did. Return the extension from the plug-in's
`get_extension` for `SIXTEEN_EXT_TRANSPOSE`:

```cpp
#include <sixteen/transpose.h>

// Each instance owns its value: int32_t transpose = 0. It is not a parameter and not part of the state.
static void CLAP_ABI setTranspose(const clap_plugin_t* p, int32_t semitones)
{
    static_cast<MyPlugin*>(p->plugin_data)->transpose = std::clamp(semitones, -127, 127);
}

static const sixteen_plugin_transpose_t transposeExt = {
    sizeof(sixteen_plugin_transpose_t), SIXTEEN_TRANSPOSE_VERSION, setTranspose
};
```

Add the value where a pitch is made, once for each note, chord or step you start:

```cpp
void MyPlugin::noteOn(const clap_event_note_t& n)
{
    const Chord& chord = chords[chordOfKey(n.key)]; // the key picks the chord, transposed or not
    for (int k = 0; k < chord.size; ++k)
        startVoice(chord.pitch[k] + transpose, n); // the voice keeps n.key, which its off will name
}

void MyPlugin::startStep(const Step& step) // a step of the plug-in's own sequence
{
    startVoice(step.pitch + transpose, step);
}
```

- The host calls it on the audio thread while the plug-in is active and on the main thread while it is not, never
  during `process`. A plain member is enough; do not allocate or wait in it.
- The value counts from frame 0 of the next `process`. A host should split its block where the transpose changes, so
  one value holds for the whole block.
- A change is heard from the next note. Voices already sounding keep their pitch, and an off still names the key its
  note-on had, so match voices by key and note id as below and leave the value out of it.
- A transposed pitch can leave your range. Moving it by octaves keeps a chord recognizable; limiting every pitch to
  the highest one does not.
- Do not save the value, show it as a parameter or call `clap_host_state.mark_dirty` for it: it belongs to the track.
- In a host without the extension, `setTranspose` is never called and the keys of steps arrive transposed. Nothing else
  changes.

Leave the extension out when a transposition means nothing to your plug-in. A drum plug-in can use it to tune the whole
kit.

## The host's steps on your page

An instrument with a step page of its own can show the notes that the player has put on the step keys, and change them
(SPEC 9.11). Return this for `SIXTEEN_EXT_STEPS`, and ask the host for its side in `init`:

```cpp
#include <sixteen/steps.h>

steps = static_cast<const sixteen_host_steps_t*>(host->get_extension(host, SIXTEEN_EXT_STEPS_HOST));

static void CLAP_ABI changed(const clap_plugin_t* p) // main thread: other steps, or another one plays
{
    static_cast<MyPlugin*>(p->plugin_data)->redraw();
}
static bool CLAP_ABI keeps(const clap_plugin_t*, int32_t played, int32_t held) // drums below key 36, a bass above
{
    return (played < 36) != (held < 36); // recording one leaves the other on the step
}
static const sixteen_plugin_steps_t stepsExtension = {sizeof(sixteen_plugin_steps_t), SIXTEEN_STEPS_VERSION, changed,
                                                      keeps};
```

Show the sixteen steps from `info.first`, which are the ones on the step keys. Change a step the way the player changed
it on your page, and write back everything else as you read it:

```cpp
void MyPlugin::raise(uint32_t step, int semitones, uint32_t edit) // one number for all of a drag, never 0
{
    sixteen_steps_info_t info = {sizeof info};
    sixteen_step_t value;
    if (! steps || ! steps->info(host, &info) || step >= info.length || ! steps->read(host, step, &value) ||
        value.count == 0)
        return; // no steps here, or no notes on this one
    for (uint32_t i = 0; i < value.count; ++i)
        value.notes[i].key = std::clamp(value.notes[i].key + semitones, 0, 127);
    steps->write(host, step, 1, &value, edit); // false when two notes have met on one key
}
```

`first` can move on to the next bar while a finger is down. Keep the number of the step where the drag began. The
pattern can change under the finger, too: a host then answers `false` to the rest of the drag. Forget the drag, or let
its last movements do nothing.

## Every event at its own frame

Each event has a `time`: the frame of the block it falls on. A block has 1 to 64 frames, and the host may split the
audio differently from one run to the next (SPEC 3, Audio). If you start a note at the beginning of the block, or
step an envelope once per block, the sound changes with the block size. Render up to each event, handle it, and go
on. The template's `PluginBase::slices` does this for both plug-ins:

```cpp
slices(
    p, [&](uint32_t from, uint32_t to) { render(left + from, right + from, to - from, from, p->out_events); },
    [&](const clap_event_header_t* e) { handle(e, p->out_events); });
```

Everything that changes over time then counts frames, never blocks: the envelope steps once per frame, and the
filter and vibrato are updated every 16 frames of each voice's own life (`kControlFrames`). The checker renders the
same notes with blocks of 64, 37, 1 and random sizes and expects the same output to within -80 dB; the template is
bit-identical.

## Note on

```cpp
v->port = n.port_index;
v->channel = n.channel;
v->key = n.key;
v->noteId = n.note_id;
v->velocity = static_cast<float>(n.velocity);
```

- **Key** 60 is the pad or step at its track's pitch 0; each semitone of pitch moves it by one. A drum plug-in can
  map keys to sounds ([below](#drum-pads)); a melodic one plays the key's pitch. A recorded or scale note arrives as
  the key the pad sent, so a step sounds like the pad it was recorded from.
- **Velocity** is 0 to 1. A note-on with velocity 0 is a quiet note, not a note-off.
- **Several note-ons for one key** can arrive before their offs, for example a pad hit twice quickly. Give each its
  own voice. A monophonic plug-in has one voice to give: let the second note-on strike it again, with its envelopes
  from the start, even when the plug-in slides between different keys. A repeated key is a new hit, never a slide.
- Keep the port, channel, key and note id of every voice: offs and chokes find voices by them.

When all voices are busy, the template steals the oldest released voice, else the oldest one, and reports the
stolen voice's end to the host (below). The stolen voice fades out over 64 frames, like a choke, so that stealing
does not click.

### Keys that select steps

An instrument with a sequencer of its own can let keys pick its steps or chords instead of a pitch (SPEC 4.3).
Three things then keep the player from getting lost:

- **Offer pitched keys too.** Keep a stored setting in which every key plays its own pitch, show on your screen which
  of the two is on, and print the key map in your manual. Pads, recorded steps, arpeggios and MIDI keyboards all send
  keys, and a player who expects a melody hears a jumble of steps. A plug-in with a different sound on each key, such as
  a drum machine, needs no such setting: name its pads instead ([below](#drum-pads)).
- **Put the first step or chord at key 60**, so that an untransposed track plays it. Drum pads use keys 36 to 51.
  Choose the map before your first release: moving it later makes saved projects play other steps.
- **Let the change end with the note.** When a key moves a pattern to another root, go back when that note is released
  or choked. A shift that stays behind after the last note is a fault the player cannot see or undo. A latch the player
  switched on may hold it until a choke, a `reset` or the player ends it; anything longer must be shown on your screen
  and saved in your state. A glide from the last note, the next sample of a round robin and an LFO that runs freely are
  not meant.

If velocity switches something, such as an accent above 100, say so in the manual and give the player a setting for
it. Hosts often send full or 100/127 velocity for steps that have none of their own.

### Drum pads

A plug-in with a different sound on each key puts its sixteen pads on keys 36 to 51 and names them through
`clap.note-name` (SPEC 4.11). Pad 1 is the bottom left pad; count to the right, then up. A host that reads the names can
put the sounds on its pads and label them, without knowing your plug-in.

```cpp
#include <clap/ext/note-name.h>

static const char* const kPads[16] = {"Kick", "Snare", "Clap", "Rim", /* ... all sixteen */};

static uint32_t CLAP_ABI noteNameCount(const clap_plugin_t*) { return 16; }

static bool CLAP_ABI noteName(const clap_plugin_t*, uint32_t index, clap_note_name_t* name)
{
    if (index >= 16)
        return false;
    *name = {};
    std::snprintf(name->name, sizeof name->name, "%s", kPads[index]);
    name->port = -1; // every port and channel
    name->channel = -1;
    name->key = static_cast<int16_t>(36 + index);
    return true;
}

static const clap_plugin_note_name_t noteNames = {noteNameCount, noteName};
```

List the pads in pad order, one name for each key. Keep names short enough for a pad. When a kit or preset renames
them, call the host's `clap_host_note_name.changed` on the main thread. Keep playing keys 36 to 51 in hosts that never
ask for the names.

## Host-generated rolls

When a host turns a touchstrip gesture into a roll, the instrument receives ordinary notes (SPEC 4.7). The host
chooses the targets, grid, rate and HOLD behaviour. Handle each strike on the note port even when the editor is
closed. The screen's touch callbacks cover the plug-in canvas.

In this example two pads play keys 37 and 39 on the same port and channel. At 120 bpm and 44,100 Hz the roll
speeds up from 1/16 to 1/32. Frames count from the start of the example. Read each row from left to right.
The numbers in parentheses are CLAP note ids.

| Frame | Events in order |
|---|---|
| 0 | On 37 (10), On 39 (11) |
| 5512 | Off 37 (10), Off 39 (11), On 37 (12), On 39 (13) |
| 8268 | Off 37 (12), Off 39 (13), On 39 (14) |
| 11025 | Off 39 (14) |

Use each event's offset within its block. At frame 8268 the first pad stops and the second strikes again.
Where notes meet, the off comes first, as in this table (SPEC 4.7). That order matters most to a monophonic
instrument, which reads an overlap as a slide: an off that arrives before the next on means a new strike, and an on
while another key is held means a slide, if your plug-in slides. Decide it from the order of the events, not from how
close they are.

Release only the matching voices. An off for a drum that has already decayed can be harmlessly ignored.
With CLAP id -1, apply the wildcard rules below. With MIDI 1.0 the host sends one note-off per note-on.
The instrument can still apply its own flam or repeat settings to each strike.

Run `sp16plugins-check --only blocks,notes your-plugin.clap` to exercise timing and releases. For a host's
controller support, see [the host notes](hosts.md#driftos).

## Note off and choke: matching voices

A note-off or choke names a port, channel, key and note id. Any of them may be -1, which matches every voice (CLAP's
wildcards):

```cpp
if (v.stage == Stage::Off || (n.port_index >= 0 && v.port != n.port_index) ||
    (n.channel >= 0 && v.channel != n.channel) || (n.key >= 0 && v.key != n.key) ||
    (n.note_id >= 0 && v.noteId != n.note_id))
    continue;
```

What that means in practice:

| The event names | It means |
|---|---|
| a note id | that one note; note ids are unique among held notes |
| key, note id -1 | every held note of that key (on that port and channel) |
| port, channel, key and note id all -1, `NOTE_OFF` | all notes off: release everything |
| port, channel, key and note id all -1, `NOTE_CHOKE` | silence everything at once |

**Off** starts the release: the note fades as its envelope says. **Choke** stops the note at once, within about
20 ms (SPEC 4.5); a cut to zero clicks, so the template fades over 64 frames (1.5 ms). Hosts choke for choke groups,
for a track or instance they stop, and when they bypass or remove your plug-in. An effect stage inside your
instrument, such as its reverb, may still ring out after a choke.

## Telling the host a voice ended

When a voice falls silent, the template sends `CLAP_EVENT_NOTE_END` with the note's own port, channel, key and id.
CLAP hosts that modulate per voice use it; others ignore it. Output events must be in frame order (CLAP's
`process.h`); the voices of one block end in any order, so the template collects their ends and sends them sorted.

```cpp
clap_event_note_t end{};
end.header = {sizeof end, time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_END, 0};
end.port_index = v.port;
end.channel = v.channel;
end.key = v.key;
end.note_id = v.noteId;
out->try_push(out, &end.header);
```

## The transport

The host passes the transport for frame 0 of the block in `process->transport`, with at least the tempo, the beat
timeline, the time signature and whether the sequencer plays. Read only the fields whose flag is set:

```cpp
if (p->transport && (p->transport->flags & CLAP_TRANSPORT_HAS_TEMPO))
    tempo_ = p->transport->tempo;
```

sp16plugins hosts always pass a transport; check the pointer anyway, since desktop CLAP hosts may pass none. A change
inside the block (a tempo change, the sequencer starting) may arrive as a `CLAP_EVENT_TRANSPORT` event at its frame
(SPEC 5); handle it like any other event:

```cpp
case CLAP_EVENT_TRANSPORT: // a change of tempo inside the block
{
    const auto* t = reinterpret_cast<const clap_event_transport_t*>(e);
    if (t->flags & CLAP_TRANSPORT_HAS_TEMPO)
        tempo_ = t->tempo;
    break;
}
```

The template uses the tempo for its vibrato: one cycle per eighth note, starting at each note-on.

| Field | Flag | Use |
|---|---|---|
| `tempo` (beats per minute) | `CLAP_TRANSPORT_HAS_TEMPO` | tempo-locked LFOs, delays, arpeggios |
| `song_pos_beats`, `bar_start`, `bar_number` | `CLAP_TRANSPORT_HAS_BEATS_TIMELINE` | where the sequencer is; divide `song_pos_beats` and `bar_start` by `CLAP_BEATTIME_FACTOR` for beats (`bar_number` counts bars) |
| `tsig_num`, `tsig_denom` | `CLAP_TRANSPORT_HAS_TIME_SIGNATURE` | bar lengths |
| (none) | `CLAP_TRANSPORT_IS_PLAYING` | whether the sequencer runs |

An LFO that follows the song position must still sound the same however the blocks fall: compute its phase from the
beat position at frame 0 plus the frames since, not by adding one step per block.

A sequence of your own takes its place from `song_pos_beats` too, when the transport starts or moves (SPEC 5). One that
counts from the moment it began to play drifts away from the host's steps after a jump, a loop or a late start.

A **track mute** is not something you hear about (SPEC 12.4). The host silences your output and may keep sending notes
and the transport, so a drone or a sequence is in the right place when the track is unmuted. Do not try to detect it.

## Notes and sleep

When no voice sounds, the template returns `CLAP_PROCESS_SLEEP` and the host stops calling `process` until the next
note, parameter edit or transport start (SPEC 11, Sleep). Anything that free-runs between notes, such as an LFO that
keeps its phase, would then sound different after a sleep; restart such things at note-on, or follow the song
position. An instrument that must keep running without notes calls the host's `request_process`.

## Checking

Run the checker's groups for this guide ([what they
check](../conformance/README.md#sp16plugins-check-for-plug-in-authors)):

```sh
sp16plugins-check --only notes,transport my-synth/build/template-plugins.clap
```

With `org.sixteen.transpose/1`, the `notes` group also checks that a value of 0 changes nothing, that +7 or -5 changes
the next note (only a warning for a sound that is noise), that a sounding note goes on and still ends at its off, and
that the saved state stays the same. It warns when a second note-on for a held key changes nothing. When key 60 makes no
sound, it plays the first of your named pads that does, or key 36.
