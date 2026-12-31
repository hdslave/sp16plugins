# The hosts and this standard

Host support against [SPEC.md](../SPEC.md) version 0.2, pinned to the revisions below. Corrections are welcome by pull
request.

## What the latest rules ask of a host

SPEC 0.2 has gained rules about notes, pitch, parameters and files since most hosts below were checked. In short:

| SPEC | A host |
|---|---|
| 2.2 | ignores hidden files such as macOS's `._Synth.clap` |
| 2.3, 2.4 | finds a renamed plug-in file again by its id, and may rank a file it knows was replaced after the others |
| 2.8, 2.9 | keeps `Samples/` for the player's files; its installer removes a replaced plug-in file only when it knows the exact file, and keeps a copy |
| 4.3 | replays a recorded step at the pitch that was heard: a host that leaves the track transpose out of live keys takes it off the key it stores, because playback adds it again |
| 4.5, 4.7 | ends every note it started, also when the step, its length or its track's settings change while the note sounds; places an off no later than the next note's on where the two meet |
| 4.10 | may support `org.sixteen.transpose/1`. For a plug-in that offers it, the host leaves its track transpose out of every key, live keys included, and stores a recorded key as it sent it. It passes the value with `set_transpose`, on the audio thread while the plug-in is active, and splits its block where the transpose changes. Without support nothing changes: the transpose stays part of the key of its steps |
| 4.11 | reads `clap.note-name` and puts the first sixteen names on its pads, instead of knowing drum plug-ins by their ids |
| 4.12 | marks the CLAP notes of pads, keyboards and note repeats as live, and not those of its steps |
| 6.2 | puts the page of `suggest_page` on its encoders each time, also when the plug-in names the page it suggested last |
| 6.7 | records the values a plug-in reports, except `CLAP_EVENT_DONT_RECORD`, if it records motion; takes a value inside a gesture, a tap's included, as the player's edit, and may ignore one outside a gesture for a parameter it is automating; keeps its automation, locks and modulation off a parameter between the plug-in's `BEGIN` and `END`, and ends such a gesture itself when it closes the plug-in's screen |
| 6.8 | sends the parameter's own value when automation or a lock ends, and saves that value and not the automated one |
| 7.5 | saves and restores a state whose files are missing like any other |
| 9.10 | opens its own sample menu when a plug-in asks through `org.sixteen.sample-menu-host/1`, lets the player load only the types the plug-in named, and hands each loaded file to the plug-in and to nothing else |
| 9.11 | gives the open page of an instrument the steps of the pattern on screen through `org.sixteen.steps-host/1`, keeps the locks of the steps it writes, and lets the player undo each edit. Before a recorded key replaces the notes of a step, the host asks the plug-in which of them stay |
| 11.5 | wakes a sleeping plug-in for a value sent by automation or a step lock, as for an edit |
| 12.3 to 12.5 | mutes a track at its output, before the sends, keeps the plug-in running, and tells it nothing. A host may offer a mute of the steps alone: it should show the instrument a stopped transport, without a wildcard release, so held notes go on |

Of these rules, the conformance plug-in reports events out of time order, wrong ids and wildcards, notes still held when
the host stops using an instance, and calls on the wrong thread, and in its `transpose` variant a wrong or missing
`set_transpose`. Two short sessions look for stuck notes:
[rolls](../conformance/README.md#testing-a-host-that-generates-rolls) and [a step that is switched off while it
plays](../conformance/README.md#testing-that-a-hosts-steps-end). Only the host's own tests can show the rest: where the
off of one note meets the next note, automation during a plug-in's gesture, the parameter's own value after automation,
what the host records, saves, puts on its pads or on its encoders, what its sample menu does with a file, which notes it
marks as live (4.12), what it does with the steps a plug-in reads and writes (9.11), and what a mute silences.

## DriftOS

At [`b7a419b8`](https://github.com/hdslave/DriftOS/commit/b7a419b8b5700136f8aabdd84d8534d232e061ae), the
standalone host searches the stick's `Plugins/` first and keeps `PluginDocs/` outside discovery. The shared root is
`BOOTMENU_STICK` when provided and `/root/data` otherwise. The user preset library sits in `Presets/Plugins/`.
The stick packager accepts current and legacy plug-in ZIP layouts. Project saves collect the plug-in states
referenced by that project from a content-addressed session store. The host can reuse state already captured
for an unchanged plug-in.
[Bundle manifest](https://github.com/hdslave/DriftOS/blob/b7a419b8b5700136f8aabdd84d8534d232e061ae/tools/bundled-plugins.tsv) ·
[State store](https://github.com/hdslave/DriftOS/blob/b7a419b8b5700136f8aabdd84d8534d232e061ae/src/app/PluginHost.h)

The Device Rack in **TRACK MENU** lets the user place and replace effects. The effect picker stays reachable
from a custom editor through the **FX** header key or the **SHIFT + push** editor menu. Moving through presets
with the selector auditions each preset before confirmation. A new `suggest_page` request can select a page
again after the user has switched pages manually. The pickers also list LV2 effects and instruments.
[Remote-controls implementation](https://github.com/hdslave/DriftOS/blob/b7a419b8b5700136f8aabdd84d8534d232e061ae/src/plugin/clap/RemoteControls.cpp#L147-L188) ·
[Effects commands](https://github.com/hdslave/DriftOS/blob/b7a419b8b5700136f8aabdd84d8534d232e061ae/src/gui/screens/effects/Commands.md) ·
[Preset browser](https://github.com/hdslave/DriftOS/blob/b7a419b8b5700136f8aabdd84d8534d232e061ae/src/gui/widgets/PresetBrowser.cpp)

With adaptive DSP enabled, track instances that share a plug-in binary are scheduled together. A send or master
insert that uses the same binary runs after the tracks have joined. The helper takes a group only when the
scheduler estimates a block time saving greater than 0.1 ms.
[Adaptive DSP scheduler](https://github.com/hdslave/DriftOS/blob/b7a419b8b5700136f8aabdd84d8534d232e061ae/src/engine/mix/TrackSlot.h)

DriftOS requests offline mode via the plug-in's optional `clap.render` extension before activating instances
for an offline render. On the active processing path, it updates displayed values from plug-in reports, and
uses `CLAP_EVENT_DONT_RECORD` to distinguish derived changes from edits when checking whether a freeze is current.
[Offline mode setup](https://github.com/hdslave/DriftOS/blob/b7a419b8b5700136f8aabdd84d8534d232e061ae/src/plugin/host/OfflinePlugins.cpp#L89-L95) ·
[Parameter reports](https://github.com/hdslave/DriftOS/blob/b7a419b8b5700136f8aabdd84d8534d232e061ae/src/plugin/clap/Instance.cpp#L545-L559)

The transport adapter substitutes 120 BPM when the input fails its positive comparison. Positive infinity
passes that comparison, so this boundary alone does not enforce the finite BPM rule in SPEC 5.
[Transport adapter](https://github.com/hdslave/DriftOS/blob/b7a419b8b5700136f8aabdd84d8534d232e061ae/src/plugin/clap/InstanceProcess.cpp#L21-L37)

**Touchstrip REPEAT.** At [`baa564c0`](https://github.com/hdslave/DriftOS/blob/baa564c06139b8902172d889ca2927c479408c66/src/engine/mod/Ribbon.cpp#L77-L120),
each held SCALE pad on a plug-in track repeats its own note on a shared grid. The player can change the rate
or lift one pad while the others keep rolling. DriftOS handles the
[rate zones, targets and HOLD](https://github.com/hdslave/DriftOS/blob/b7a419b8b5700136f8aabdd84d8534d232e061ae/README.md#L449-L457).
The instrument receives [ordinary timed notes](notes.md#host-generated-rolls) on its existing note port (SPEC 4).

**Notes, mutes and motion.** At [`7e69a32a`](https://github.com/hdslave/DriftOS/commit/7e69a32aebe421d6654023e8dd1f2cbf9ee842a2)
(December 23, 2026), the revision this paragraph describes:

- An instrument that offers `org.sixteen.transpose/1` gets the track's TRANSPOSE through it, and every key without it,
  live ones and recorded steps included (SPEC 4.10). For any other plug-in TRANSPOSE is added to the key of sequencer
  steps and retriggers. Keys from pads and MIDI arrive without it, and a recorded one is stored less the TRANSPOSE, so
  that its step replays the pitch that was heard.
  [Extension check](https://github.com/hdslave/DriftOS/blob/7e69a32aebe421d6654023e8dd1f2cbf9ee842a2/src/plugin/clap/Instance.cpp#L262-L269) ·
  [Recorded key](https://github.com/hdslave/DriftOS/blob/7e69a32aebe421d6654023e8dd1f2cbf9ee842a2/src/domain/NoteSteps.cpp#L78-L81)
- A plug-in can ask for the BROWSE page through `org.sixteen.sample-menu-host/1` while its own page is open. The files
  it cannot read are grey, and a refusal's reason shows on the page.
  [Sample menu](https://github.com/hdslave/DriftOS/blob/7e69a32aebe421d6654023e8dd1f2cbf9ee842a2/src/plugin/clap/SampleMenu.cpp#L49-L60)
- It does not read `clap.note-name`. It sets a drum map from key 36 for one drum plug-in that it knows by its id, when
  the player chooses it on a track with an untouched scale.
- A step key pressed after a SCALE pad, or held while one is hit, stores the pitch REC stores for that pad.
  [Pitches on steps](https://github.com/hdslave/DriftOS/blob/7e69a32aebe421d6654023e8dd1f2cbf9ee842a2/src/domain/StepEdits.cpp#L740-L752)
- The last step before a new note ends no later than that note begins, and its note-off comes first in the block. A
  track switched to a plug-in while the sequencer plays gives its steps note-offs from the next step on.
- MUTE MODE chooses between STOP SOUND, which silences the track's output, and STOP STEPS, which withholds the
  sequencer's steps. In STOP STEPS a muted plug-in also sees a stopped transport, so a sequence of its own stops too.
- MOTION RECORD writes a lane for each parameter of the track's instrument and rack effects that the player moves, from
  the plug-in's screen, the encoders, HOME or a mapped MIDI control, and plays it back as parameter events. From a
  plug-in's own screen this needs its gestures and reported values (SPEC 6.7). Plug-ins in SEND and MASTER do not record.

## EMBER16

This section is the EMBER16 contributor's own report for revision `07522a1` (branch `plugin-multitrack`), checked
against SPEC.md at `76ab178`. That revision was not in the public
[spember16/ember16](https://github.com/spember16/ember16) repository on December 22, 2026, so its source and test
results have not been confirmed here. The CLAP host in the public 1.1.3 source differs: it searches each plug-in
folder one level deep, activates with up to 256 frames and logs a restart request without acting on it.
[1.1.3 host](https://github.com/spember16/ember16/blob/db559bf25ce1407f2240fcb746043cbebe84a133/juce/app/plugin/ClapHost.h) ·
[1.1.3 folder search](https://github.com/spember16/ember16/blob/db559bf25ce1407f2240fcb746043cbebe84a133/juce/app/plugin/PluginRack.h)

At `07522a1`, the host checks a file's ELF header before loading it and tries every new file in a child process first.
It searches `<shared>/Plugins/` first (`BOOTMENU_STICK` when provided, `/root/data` otherwise), then its older stick
folders and its app folder, each up to four levels deep and in byte order. The first file that offers an id wins, and
the id is the fallback when the stored path is gone. It calls `activate(44100, 1, 64)` and splits longer engine pieces
into calls of at most 64 frames. The first STOP sends a wildcard release and a STOP while stopped a wildcard choke;
when the host lets go of a plug-in it calls `stop_processing` and `reset`. It honours `request_restart` and reads the
latency after each activation, but does not compensate it (by design, for live playing). SPEC 3.6 asks a host to
compensate the latency an effect reports, so this is a known difference. A plug-in without `clap.state` is saved as
`params-v1:`, and a saved state is restored before activation. A version 2 screen gets its preferred canvas, centred
1:1 on the plug-in page; a version 1 `knobs()` bank drives the encoders. BYPASS chokes an instrument and sends it no
notes, and crossfades an effect to its input over one block. Presets, parameter gestures and sleep are not implemented
yet. The host's Mac tests drive the conformance plug-in through its real plug-in rack, engine and screen code and read
back zero violations. Its Linux 6.12 hard-float build refuses softfp plug-ins and says why.

The check predates later SPEC 0.2 changes, so it does not cover parameter cookies (6.1), non-finite and
`CLAP_EVENT_DONT_RECORD` values (6.7), live audio input (3.9), track inputs (3.10) or multiple audio threads (10.2).
The conformance plug-in has since gained a cookie check as well.

## Other hosts awaiting a conformance review

- **LiveSP16 / SP16:LIVE** has CLAP screen adapters for versions 1 and 2 on both checked branches.
  [`main` at `506e3fca`](https://github.com/labestiaroot/livesp16/blob/506e3fcab274fd28136abea13f8e9ef5a6ad1f51/src/plugin/clap/ScreenExt.cpp) ·
  [`two-layer` at `a5f0ad9`](https://github.com/labestiaroot/livesp16/blob/a5f0ad9d25b2b7e195886c3949370d9dffe8d22c/src/plugin/clap/ScreenExt.cpp)

## Earlier host revisions

The comparison below records source observations from November 28, 2026.

| Short | Host | Commit |
|---|---|---|
| **v2** | freesp16 `main`, the v2 rewrite (its own CLAP host, `src/plugin`) | `af37701` |
| **v2+plugins** | freesp16 `feat/plugin-tracks` (v2 with plug-in tracks, FX slots, screens, presets and CLAP rule fixes) | `d02e739` |
| **hdslaveOS (v1)** | hdslaveOS-16 tag `hdslaveOS-v1-final` (v1 plug-in host from PR #16; `main` moved to v2 at `478002a` on the `v2+plugins` plug-in host) | `d2b2d0d` |

## At a glance

| Section | v2 (`main`) | v2+plugins (`feat/plugin-tracks`) | hdslaveOS (v1) |
|---|---|---|---|
| 1.4 refuse bad binaries without crashing | yes: ELF check, then a probe in a child process | yes: ELF check, then a probe in a child process | no: loads in-process at scan and mount |
| 2.1 shared folders | no: `<data>/Plugins` (freesp16 PR #41 open) | yes (PR #41 merged in `e2dc00e`) | yes |
| 2.3 search order, duplicates | partly: sorts paths of every folder together | partly: sorts paths of every folder together | partly: keeps duplicates |
| 2.4 fall back to the id | yes | yes | no: the stored path always wins |
| 3.2 `activate(rate, 1, 64)` | yes | yes | no: `activate(rate, 64, 64)` |
| 3.3 plug-ins without `clap.audio-ports` | stereo fallback, also for effects | stereo fallback, also for effects | stereo fallback for instruments; effects refused |
| 3.3 ports beyond one in, one out | main port used, others silent | main port used, others silent | refused |
| 3.6 `request_restart`, latency | yes, compensated up to 8192 frames (effects not yet in FX slots) | yes, compensated up to 8192 frames, effects in FX slots too | no: `request_restart` does nothing, latency read once, not compensated |
| 4.1 note port and dialect | follows the port's preferred dialect (MIDI when preferred); no notes to MIDI2/MPE-only ports | follows the port's preferred dialect (MIDI when preferred); no notes to MIDI2/MPE-only ports | CLAP events, port 0; note ports not read |
| 4.4 note ids | unique ids; 0 sent on events that name no note | unique ids; 0 sent on events that name no note | always -1; a second note-on for a held key |
| 4.5 stop, choke group | wildcard off on stop and scene change; chokes by id | wildcard off on stop and scene change; chokes by id | wildcard choke on stop, choke, mode change, swap; `reset()` on a full stop |
| 4.8 expression, CCs | pitch bend as tuning or MIDI ±2, pressure, CCs to MIDI ports | pitch bend as tuning or MIDI ±2, pressure, CCs to MIDI ports | none |
| 5 transport | `clap_process.transport`, all four flags | `clap_process.transport`, all four flags | `clap_process.transport`, time-signature flag since `737c5a9` |
| 6.1 events at any frame, `PARAM_MOD` | yes (automation, modulation) | yes (automation, modulation) | edits at frame 0 only |
| 6.2 remote-controls | yes (not yet on a page); fallback skips hidden and read-only | yes, on PLUGIN and FX pages; fallback skips hidden and read-only | no: six per page, every parameter |
| 6.4 gestures | yes | yes | no |
| 7.2 `params-v1:` | no | yes; refuses a state whose ids are all unknown | yes; non-finite values written as `null` |
| 7.3 edits still queued at save | keeps none: saves and clears the dirty flag | yes, saves with queued edits applied | temporary copy with the queued values |
| 7.4 state before activation | yes | yes | no: after |
| 8.1 bundled presets | PLUGIN and FILE locations | PLUGIN and FILE locations; lists unnamed presets even in multi-plug-in files | PLUGIN locations; drops presets that name no plug-in |
| 8.3 user presets | no: its own format, not yet used | yes (ASCII case, CRLF JSON, folder lock; `params-v1:` all-unknown refused) | yes, except as listed below |
| 9 screen | version 2 (not yet on a page) | versions 2 and 1, on PLUGIN and FX EDITOR pages (FX EDITOR preserves aspect ratio) | version 1 |
| 10.1 init once per library | no: once per registry and path | yes, ref-counted per `clap_entry` (`8612f01`) | yes since `737c5a9` |
| 10.2 stop before sleep, BYPASS | yes before sleep | yes before sleep, destroy and deactivate (`8612f01`) | no: a sleeping, bypassed or failed plug-in stops getting `process` without `stop_processing` |
| 10.4 failed `start_processing` | retried on each wake, not reported | yes: stops retrying until reactivated, logs once, flushes edits (`8612f01`) | yes since `737c5a9` |
| 10.5 `CLAP_PROCESS_ERROR` | stops until the next wake | stops until the next wake | `process` again next block |
| 11 sleep | follows the process status; does not wake on transport start or a preset load | follows the process status; does not wake on transport start or a preset load | instruments: TAIL treated as CONTINUE; effects never sleep; processes every block while playing |
| 12 BYPASS | flag stored, not used by the instrument adapter | yes: instruments silent with one choke, effects crossfaded over one block | yes, one choke since `737c5a9` |
| 14.1 host extensions | log, thread-check, params, state, latency, tail, audio-ports, note-ports, timer-support, preset-load, remote-controls, screen-host/2 | same as v2 | log and params; `rescan` and `clear` do nothing |

## User presets in v2+plugins and hdslaveOS against 8.3

The folder, file names, members, base64 form, name rules, atomic write and refusals match. The differences:

- Both v2+plugins and hdslaveOS refuse a `params-v1:` state whose ids are all unknown instead of applying nothing;
  both write multi-line JSON with CRLF line ends (readers of 8.3 accept that) and hold an advisory lock on the folder
  while saving.
- In hdslaveOS (v1) only: a `params-v1:` state with a non-finite value is written with `null` (which its own reader
  refuses), an id written as `1.0` is refused, and names are compared with a locale-dependent case-insensitive match
  rather than ASCII only (v2+plugins compares ASCII only).

## Release ZIPs in the earlier hdslaveOS-16 packager against 2.5

`tools/bundle-plugins.py` refuses anything in `Presets/` and files at the stick's root, and requires exactly one
`.clap` under `Plugins/`. It also keeps other top-level folders as they are, accepts a `.clap` and other files at any
depth under `Plugins/`, matches `Plugins` case-sensitively, and rewrites the older `<app>-data/<app>/Plugins/`
layout into `Plugins/`.
