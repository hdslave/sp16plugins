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
  map keys to sounds; a melodic one plays the key's pitch.
- **Velocity** is 0 to 1. A note-on with velocity 0 is a quiet note, not a note-off.
- **Several note-ons for one key** can arrive before their offs, for example a pad hit twice quickly. Give each its
  own voice.
- Keep the port, channel, key and note id of every voice: offs and chokes find voices by them.

When all voices are busy, the template steals the oldest released voice, else the oldest one, and reports the
stolen voice's end to the host (below). The stolen voice fades out over 64 frames, like a choke, so that stealing
does not click.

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
