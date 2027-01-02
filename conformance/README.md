# The sp16plugins conformance kit (0.2)

Two tools that test the two sides of [SPEC.md](../SPEC.md):

- **The conformance plug-in** (`plugin/`) is a strict CLAP plug-in for **hosts**. A host's test suite loads it like any
  plug-in, drives it, and reads back every rule the host broke, with its SPEC section.
- **sp16plugins-check** (`check/`) is a strict host for **plug-ins**. It loads a `.clap`, drives each plug-in in it the
  way the SPEC says a host does, and reports what the plug-in got wrong, by SPEC section. It also checks a release ZIP.

The kit checks SPEC.md version 0.2. Every result names the section it checks.

Instruments can opt into live input under [SPEC 3.9](../SPEC.md#3-audio). The checker validates
`org.sixteen.audio-input/1`, assigns the instance its source before activation, then supplies the main
input alongside note events in the block, note and sleep checks. Unconnected inputs stay silent.
The `audio-input` fixture gates a stereo source with notes. The `audio-input-size` variant checks rejection
of a short extension struct.

Plug-ins can listen to other tracks under [SPEC 3.10](../SPEC.md#3-audio). The checker validates
`org.sixteen.track-input/1`, says that it has 16 tracks and that the instance is on track 1 before every activation,
asks before each block which track each auxiliary input wants, and supplies a signal there from the second block on,
or silence for no track and for the instance's own. A number above 16 fails. The `track-input` fixture gates track 2
with notes and reports a host that asks for the main input or that calls out of turn. The `track-input-size` and
`track-input-range` variants offer a short struct and ask for track 17.

| Folder | What it is |
|---|---|
| `include/sp16plugins/conformance.h` | The conformance plug-in's report: one test-only C function and its structs |
| `plugin/` | The conformance plug-in, C++17 with a C ABI, and the export lists that keep it to its two symbols |
| `host/` | A small CLAP host core (loading, `clap_host_t`, an audio thread, events, buffers, streams, `params-v1:`) |
| `check/` | `sp16plugins-check`, its reader of the unit's ELF rules (SPEC 1.2, 1.3) and of release ZIPs (2.5) |
| `tests/` | The self-tests: a deliberately broken host, and unit tests of the kit's own parts |
| `../template/cmake/sp16plugins-unit.cmake` | The CMake toolchain file for the unit, shared with the template |
| `../third_party/clap/` | The CLAP 1.2.9 headers without the draft extensions and `all.h` (free-audio/clap tag 1.2.9, MIT) |

## Building

From the repository root, on macOS (Apple clang) or Linux (gcc or clang), CMake 3.16 or newer:

```sh
cmake -S . -B build
```

```sh
cmake --build build
```

```sh
ctest --test-dir build
```

This builds `build/conformance/sp16plugins-check`, `build/conformance/sp16plugins-conformance.clap` (a loadable module;
no macOS bundle is made, the checker opens the file directly), its variants, `sp16plugins-bad-host` and the unit tests.

For the unit, in the toolchain image that `toolchain/Dockerfile` builds (an `arm-linux-gnueabi` GCC in
`/opt/sp16/toolchain`, the glibc 2.13 sysroot in `/opt/sp16/sysroot`, `qemu-arm`). Build the image once:

```sh
docker build -t sp16plugins-toolchain toolchain
```

Then, from the repository root (Docker must be able to see this folder):

```sh
docker run --rm -v "$PWD":/work -w /work sp16plugins-toolchain sh -c 'cmake -S . -B build-unit -G Ninja -DCMAKE_TOOLCHAIN_FILE=template/cmake/sp16plugins-unit.cmake && cmake --build build-unit -j3 && ctest --test-dir build-unit'
```

The toolchain file links the C++ runtime statically into programs too and makes CTest run them under
`qemu-arm -L /opt/sp16/sysroot`; the self-tests then add `--unit` to every check. `SP16PLUGINS_CHECK_JOBS` (default 3)
sets how many check processes each `sp16plugins-check` in the self-tests runs at once.

## sp16plugins-check, for plug-in authors

```sh
sp16plugins-check [--unit] [options] <file.clap>
```

```sh
sp16plugins-check --zip <release.zip>
```

It prints one line per check, `PASS`, `FAIL`, `WARN`, `SKIP` or `INFO` with the SPEC section, grouped by plug-in, and
a summary with the failing sections. `SKIP` means the check could not be judged (nothing to compare, nothing
sounding). It exits 0 when nothing failed, 1 when something did, 2 on a usage error.

| Option | |
|---|---|
| `--unit` | Also the binary rules of SPEC 1.2 and 1.3: 32-bit little-endian ARM ELF shared object, EABI 5, no hard-float flag and no hard-float build attribute, code for ARMv7-A with VFPv3 and NEON (a FAIL when the build attributes allow VFPv4, NEONv2, ARMv7VE integer divide or ARMv8; the instructions themselves are not scanned, so a file without build attributes gets a warning that this cannot be told), glibc symbol versions up to 2.13, no undefined global symbol without a version, only the listed libraries (`libc`, `libm`, `libpthread`, `libdl`, `librt`, `ld-linux.so.3`), only `clap_entry` exported. Read from the file's own headers, on any platform |
| `--elf-only` | Only the binary rules, for a desktop that cannot load an ARM `.clap` |
| `--zip FILE` | The release ZIP rules of SPEC 2.5, read from the ZIP's central directory. It checks for one `.clap` and `LICENSES.txt` at the top and at most one folder beside them. ZIPs of the older forms pass with a warning: documents in `<Folder>/docs/`, or one `.clap` and at most one support folder under `Plugins/` and at most one `PluginDocs/<Name>-docs/`. It refuses the stick's own folders, such as `Presets/` and `Samples/`, by name. It checks relative paths, filename characters, regular files and directories (Unix mode bits), and ASCII case collisions. The checker supports ZIP32. |
| `--plugin ID` | Only this plug-in of the file (repeatable); an id the file lacks fails 1.1 |
| `--only basics,blocks,...` | Only these groups of checks (below) |
| `-j N` | N check processes at once (default 1) |
| `--timeout S` | Seconds per check process (default 600). Under qemu, heavy plug-ins need more |
| `--no-fork` | Everything in one process: one `clap_entry.init`, and a crash ends the run |
| `--verbose` / `--quiet` | Print the plug-in's log / only `FAIL` and `WARN` lines |
| `--expect-fail S,...`, `--expect-warn S,...` | For the kit's self-tests: succeed only if exactly these sections fail and at least these have warnings |

Each group runs in its own child process that loads the library, calls `clap_entry.init` once, runs the group, calls
`deinit` and closes the library. A plug-in that crashes, hangs or exits (even with status 0) during a group fails the
section being checked (with the signal, the timeout or the early exit), one that does so in `deinit` or while the
library unloads fails 10.1, and the other groups still run. The child's standard output goes to standard error, so a
plug-in's own prints do not mix with the report.

The checker is a host as the SPEC describes one: a main thread and a separate audio thread, `activate(44100, 1, 64)`,
`start_processing` before `process` and `stop_processing` before it stops calling it, `clap_process.transport` on
every block (the transport changes only at a block start), notes and host edits at the frame they fall on (6.1
allows any frame), a wildcard `NOTE_OFF` when the transport stops (4.5), a wildcard choke in the last block it
processes, a channel's first sample for an output whose `constant_mask` bit is set, and one `clap_host_t` per
instance, which offers `clap.log`, `clap.params` and the other extensions of SPEC 14.1. Every 4096 frames (93 ms) of a
render, at the same frames whatever the block sizes, its main thread answers the plug-in: `on_main_thread` after
`request_callback`, `params.flush` after `request_flush` when the plug-in is not processing (6.7), a parameter or
note-ports rescan, and `request_restart` (3.6: the last block chokes held notes, then deactivate, re-read the audio
ports, note ports, latency and parameters, activate). The latency and the tail are read after each activation, the
tail again after `clap_host_tail.changed`; `steady_time` counts frames; `request_process` wakes a sleeping plug-in.
After a state or preset load it lets the plug-in finish: `on_main_thread` until no callback is pending, 100 ms for
the plug-in's own threads.

| Group | SPEC | What it does |
|---|---|---|
| (library) | 1.1, 1.5 | `clap_entry` and every descriptor built for CLAP 1.2, a factory with plug-ins, unique reverse-domain ids |
| `basics` | 3.2 to 3.7, 3.9, 3.10, 4.1, 6.1, 6.2, 11.3, 14.2, 14.3 | `clap.audio-ports` (3.3, a MUST; a legacy stereo fallback is used without it), the main ports (IS_MAIN, else port 0) with 1 or 2 channels (3.4, 3.5); the note port the notes go to (4.1: the first with the CLAP dialect, else the first with MIDI, else CLAP on port 0 without `clap.note-ports`); every parameter's info and value; the remote-controls pages name existing parameters (or the 6.2 fallback pager over the automatable, visible, writable parameters); `activate(44100, 1, 64)`, the latency (3.6) and the tail (11.3); six instances at once (3.7: one playing, one state-only, one destroyed without ever being activated, one made again from state), and two processed block by block in turn on the audio thread, each sounding as one does alone; with a host that offers only `clap.log` and `clap.params` (14.2) the same output (or, when the plug-in then offers other ports or another note dialect, only that it renders), and its screen, a state round trip and a preset load working as with a full host; the same output with other host name, vendor, url and version strings (14.3) |
| `blocks` | 3.2 | The same notes (including an off and retrigger at the same frame), input and a host edit inside a block, with 1-frame, 37-frame, random 1..64-frame and 1, 2, ... 64-frame blocks against 64-frame blocks. A difference above 1e-2 fails, a smaller one is a warning; an error or a crash with small blocks fails |
| `notes` | 4.3, 4.4, 4.5, 4.10 | With the transport stopped (so a plug-in's own sequencer stays silent): a note's off ends it; an off with -1 releases by key in about the time an off with the note's id takes; two notes of one key, released by id (the other keeps sounding) and without ids (in CLAP the first -1 off releases both; in MIDI both end after the second note-off, SPEC 4.4); a two-key roll with rate changes and staggered releases (below); all-notes-off (`NOTE_OFF` all -1, or CC 123) ends every note like an off for each; the wildcard choke (`NOTE_CHOKE` all -1, or CC 120) and a choke by id stop the voices at once (below); keys 0 and 127 at full velocity (a warning when they make no sound where key 60 does), and in CLAP a note of velocity 0; where key 60 itself is silent, another key takes its place in all of these (below); a second note-on for a held key strikes again (a 4.4 warning when it changes nothing, below); for an instrument that offers `org.sixteen.transpose/1`, what the host's track transpose changes and what it leaves alone (below) |
| `transport` | 5 | The output does not change when the seconds timeline and the loop fields hold values while their flags are clear; and whether the output follows the tempo with default parameters (or, if not, with a bundled preset) (a note) |
| `state` | 6.1, 6.6, 7.1, 7.2 | Every writable parameter edited by `params.flush` before activation; a parameter whose value springs back to its default is a 6.6 warning (a momentary trigger), one that otherwise does not show the edit a 6.1 warning; then `state.save`, `state.load` into a fresh instance and the same output (also when the stream reads 3 bytes at a time and writes 5); without `clap.state`, the `params-v1:` text written with 17 significant digits, read back and applied to a fresh instance, the same output, and the same text again after the round trip. When the edits do not change the output at all, a round trip is not judged (SKIP) |
| `presets` | 7.1, 8.1 | The preset-discovery factory's providers, their PLUGIN locations (with a null location string), the presets that name the plug-in (and in a file with a single plug-in those that name none), each loaded through `clap.preset-load` (a load that reports an error through `clap_host_preset_load.on_error` fails, even when it returns true); the state of a loaded preset round-trips |
| `screen` | 6.3, 6.7, 7.6, 9.1, 9.2, 9.3, 9.4, 9.6 | Version 2 as a host that has it: the clamped preferred canvas, a full render with one rectangle covering the canvas and every pixel painted, renders only when asked, dirty rectangles inside the canvas and no pixel changed outside them, nothing written past the last row (row padding up to the stride is a 9.4 warning), touch and selector, close and reopen; the plug-in's requests answered between inputs. Version 1 on a second instance, as a host that has only version 1 (no `org.sixteen.screen-host/2`): a forced render paints the whole 780 x 285 canvas, `false` only when unchanged, the `knobs()` bank names existing parameters and a terminated tab name. Then, on version 2 or else version 1, 160 taps, drags and selector steps spread over the page, the same in every run: one that changed what `state.save` writes without a call of `clap_host_state.mark_dirty` is a 7.6 warning, which also counts those that reported no parameter. Ten of the drags end with the page closing under the finger. A `state.save` that fails there is a 7.1 failure. Not judged for a plug-in whose state changes by itself, also when an input set that going |
| `sleep` | 11.4, 11.6 | The same scenario processed on every block, and with sleep as SPEC 11 allows it (11.1 SLEEP: until a wake; 11.2 CONTINUE_IF_NOT_QUIET: after one quiet block; 11.3 TAIL: after `clap.tail` frames of quiet, never for an infinite tail; 11.4 CONTINUE: after 3450 blocks of 64 frames of quiet; quiet means an output peak of at most 1e-6, no note held and input samples of at most 1e-6), waking (11.5) for notes, an edit, the transport starting, input, and `request_process`. Where it slept, processing on must stay quiet (11.6; 11.4 for CONTINUE): above 1e-4 it fails, above 1e-6 it is a warning. After the wakes the output must be the same (11.6): above 1e-2 it fails, above 1e-4 it is a warning |

In every group, the plug-in's own output events (SPEC 6.7, from `process` or `flush`) must name its parameters and
stay in their ranges (else FAIL 6.7); unpaired gestures are a 6.7 warning (CLAP pairs them).

"The same output" means that no sample differs by more than 1e-4 (-80 dBFS). Float rounding that depends on how a
loop is split (vectorised loops and their tails, summation order) stays far below that, while a real dependence on
block size (events moved to a block start, smoothing or control-rate work per block) shows far above it. When two
outputs differ, the checker renders the reference again on a fresh instance. If two fresh instances given the same
input already differ (randomness per instance), the comparison still fails when it differs clearly more than they
do (more than 4 times as much and more than 1e-2, sample by sample or in level over 1024 frames), and is reported as
not judged otherwise.

The release checks of `notes` first measure how long a single note takes to become quiet after its off (below 1e-4,
or four times the plug-in's own idle level). Renders of several notes allow twice that time plus 0.5 s, since a louder
sum takes longer to fall below the threshold and an internal reverb rings with it. A note that dies away while held (a
one-shot) skips the checks that need a sustained note. A note that is not quiet within 10 s of its off fails when its
level 0.5 to 1 s after the off is not below its level before it; with a long tail only the all-notes-off and choke
checks run.

The [roll](../docs/notes.md#host-generated-rolls) uses the instrument's note dialect. At 120 bpm it moves from
sixteenths to sixteenth-note triplets to sixty-fourths. Offs precede new ons at the same frame. One key stops
while the other continues. The checker looks for sound during the roll and silence after the individual offs.
If sound persists, it repeats the render with an extra all-notes-off at the end of the roll. It fails 4.4 only
when both renders agree up to that event and the extra off leaves at least 0.5 s of silence. Silent rolls and
inconclusive tails are skipped. This checks for stuck voices. It cannot verify individual drum sounds, the number
of voices or a host's physical touchstrip mapping.

These checks play key 60, the track's pitch 0. A drum plug-in may have no sound there. Where key 60 is silent, the
checker takes the first of the plug-in's first sixteen `clap.note-name` keys that sounds (4.11), or else key 36, and
says which in an `INFO` line.

A second note-on for a held key is a new note (4.4). The checker plays one key twice without an off between, and
compares with the same render without the second note-on. When nothing changes, although the sound was dying away and
two fresh instances agree, the plug-in ignored the strike: a warning, since 4.4 says SHOULD. A plug-in with several
voices always changes its output here. A steady sound is skipped, because a new strike of it can sound the same as no
strike.

For an instrument that offers [`org.sixteen.transpose/1`](../include/sixteen/transpose.h), the checker calls
`set_transpose` as SPEC 4.10 says a host does: after each activation, before the next `process`, on the audio thread,
and once on the main thread before activation. It fails 4.10 when a value of 0 does not match, bit for bit, a host that
never calls it; when neither +7 nor -5 changes the next note; when a change silences a sounding note, or that note no
longer ends at its off (by id, and by key); and when the saved state changes, which it checks for a silent plug-in too.
It tries a fifth and a fourth because an instrument that keeps its notes in range by octaves can answer +12 with the
same note. A next note that does not change is only a warning when the sound is noise, without a tone that repeats or
stays in place in its spectrum; a chord counts as a tone. The checker also warns when a change alters a note that
already sounds, which a held arpeggio may do. A host changes the value between two blocks, so each of these renders is
compared with one that splits its block at the same frame: otherwise work done once per block (3.2) would look like an
effect of the transpose. A wrong version, a short `struct_size` or a null callback fails in `basics`.

A choke (4.4, 4.5) must stop the voices at once, but an effect stage inside the plug-in, such as its reverb, may ring
on (4.5). So the check does not wait for silence: it passes when the output is quiet within 20 ms, or when, from 4
blocks (256 frames, about 6 ms) after the choke and over the next 1024 frames, the level is at least 12 dB below the
level just before the choke, or the output differs from a release of the same notes by at least half the release's
level. A choke handled like a release does not differ from the release at all and fails; so does a choke that rings
more than 0.5 s longer than the release of the same notes. The kit's self-tests include an instrument with its own
echo, longer when louder (it passes), and one that handles a choke like a release (it fails).

Not checked: SPEC 2 other than the release ZIP (folders, scanning, duplicates) and 8.3 (user preset files) are host
matters outside a single `.clap`; 7.3 and 7.4 are about when a host saves; 10.6 (blocking or allocating in `process`)
cannot be seen from outside; 12 (BYPASS) and the latency compensation itself are host behaviour; 9.5 (where the canvas
appears) is the host's page; 4.8 (expression events and MIDI CCs, which a plug-in must not require) and 14.4 cannot be
tested from outside beyond 14.2. Nor are these: two instances with two main threads called at the same time (10.2), the
calls of 10.7 arriving while the plug-in processes, the optional events of 4.8, `PARAM_MOD` and transport changes inside
a block, and a state's bytes (7.1: only its sound). The conformance plug-in does not check a host's own stop decisions
of 11.2 to 11.4, its release when the sequencer stops (4.5), that it reads the audio ports, note ports and parameters
again after a restart (3.6: only the latency read is checked), or that it keeps the surface's pixels between renders
(9.1). For the newest rules: what keys do in a plug-in's own sequencer (4.3); the pitch a transposed note has (only that
it changed), and the plug-in's own sequence under a transpose, since `notes` runs with the transport stopped (4.10);
whether the note names and their keys are the right ones (4.11: `notes` only plays them where key 60 is silent); the
order of a page's slots and when `suggest_page` is called (6.2); whether a tap or a step of the selector is reported in
a gesture (6.7); an edit on a page that none of the 160 inputs reached, one made while the plug-in plays, and a
`mark_dirty` for nothing or for each step of a drag (7.6); clicks from a jumping value (6.9); a state that names a
missing file (7.5); the tolerance of a tap (9.9); what a plug-in does with a file from the host's sample menu (9.10:
only the extension's struct is checked, in `basics`); what a plug-in's page does with the host's steps (9.11: only the
struct, and that `keeps` answers the same twice, once for each plug-in); and cost (10.8). For a host, the conformance
plug-in cannot see whether a transpose is left in the keys, live ones included, or missing from a recorded step (4.3,
4.10); whether the block was split where the transpose changed (4.10); an off that comes later than the on of the note
it meets (4.7); which notes are marked as live (4.12); whether the encoders follow `suggest_page` (6.2); automation that
goes on during a plug-in's gesture, or what the host records (6.7); whether it saves a state after `mark_dirty` or after
a reported parameter alone, which its `page-state` build shows (6.7, 7.6); whether the parameter's own value comes back
after automation, or what is saved (6.8); what its sample menu offers and loads (9.10); how it reads, writes and undoes
its steps for a page, and whether it asks `keeps` (9.11); or what a mute silences (12.3).

The checker's unit build under qemu, as a plug-in's CI runs it, is in
[testing-and-release.md](../docs/testing-and-release.md#the-unit-build-under-qemu).

## The conformance plug-in, for host authors

`sp16plugins-conformance.clap` holds four plug-ins that together use what SPEC.md lets a plug-in use:

| Id | What it has |
|---|---|
| `org.sp16plugins.conformance.instrument` | `clap.state`, `clap.params` (9, one of them `CLAP_PARAM_IS_MODULATABLE`), `clap.remote-controls` (2 pages), a note port that supports CLAP and MIDI and prefers MIDI (a host still sends CLAP events), a stereo output, a stereo side input (SPEC 3.4: fed silence with `constant_mask` set), bundled presets through the preset-discovery factory (PLUGIN location; two name it, one names none, which a host must not list in this file of several plug-ins, one names a plug-in the file does not have), `clap.preset-load`, `org.sixteen.screen/2` (prefers a 640 x 240 canvas; a touch on its lower left sets Depth from the plug-in's side, and calls `mark_dirty` and `request_flush`: SPEC 6.7, 7.6) and `/1` with a `knobs()` bank |
| `org.sp16plugins.conformance.params-only` | `clap.params` without `clap.state` (SPEC 7.2), one read-only parameter, a MIDI-only note port, a mono output, `org.sixteen.screen/1` only with a `knobs()` bank, no remote controls; returns CONTINUE |
| `org.sp16plugins.conformance.stereo-fx` | A stereo effect with `clap.state` and a BYPASS parameter; returns CONTINUE_IF_NOT_QUIET |
| `org.sp16plugins.conformance.mono-fx` | A mono effect, a delay with `clap.latency` and `clap.tail` of 37 frames, or 74 after its Delay parameter is set (a change while active calls `request_restart`); returns TAIL |

It records every host call and checks it against the SPEC:

- threads (10.2): each instance's main thread is the thread of its `plugin->init`; main-thread calls must come from
  it; audio-thread calls never two at once, and the host's `clap.thread-check` must agree. An audio-thread call on
  the instance's main thread is a warning, not a violation, because CLAP lets a host make its main thread the audio
  thread;
- the `clap_entry` init and deinit pairing with the live instances (10.1), the lifecycle order (10.2), the
  `activate` arguments (3.1, 3.2), the frame counts (3.2), the audio buffers (3.3 to 3.5);
- every event: order and time (4.2), the note dialect and port (4.1; an off or choke for a key may name port and
  channel -1, CLAP's wildcard rules), key and velocity (4.3), ids (4.4), wildcards with port, channel, key and id all
  -1 (4.5), `PARAM_VALUE` for writable parameters in range and `PARAM_MOD` only to modulatable ones (6.1), gestures
  that CLAP pairs (6.4);
- the transport, its flags and `steady_time` (5; the transport as a frame-0 event instead of `clap_process.transport`
  has its own code; a transport struct without an event header is only a warning); `params.flush` on the right thread
  (10.3); notes still held when the host stops using an instance (4.6: a stop without SLEEP that leaves notes held
  counts when it is not followed by `reset` before the next start, deactivate or destroy); `request_restart`
  honoured within about a second and the latency read after each activation (3.6); the host offering `clap.log` and
  `clap.params` (14.1);
- preset loads (8.1: only presets that name the plug-in in this file of several), and every screen call (9.1 canvas
  size and render requests, 9.3 version 1 after version 2 was asked for, 9.4 the main thread, 9.5 touches inside the
  canvas, 9.7 no render or input after `on_close`, and `on_close` before destroying an open page).

A host's test suite reads the results with the one extra exported function of `include/sp16plugins/conformance.h`:

```c
#include <dlfcn.h>
#include <sp16plugins/conformance.h>

void* lib = dlopen(path_of_the_clap, RTLD_NOW | RTLD_LOCAL); /* the library the host loaded: same file, same state */
sp16plugins_conformance_report_fn report = (sp16plugins_conformance_report_fn)dlsym(lib, SP16PLUGINS_CONFORMANCE_REPORT_SYMBOL);
/* ... drive the host: load the plug-ins, play, open their pages, save and load, tear down ... */
const sp16plugins_conformance_report_t* r = report(SP16PLUGINS_CONFORMANCE_FINAL);
for (uint32_t i = 0; i < r->violation_count; ++i)
    printf("SPEC %s [%s] %s: %s (%u times)\n", r->violations[i].section, r->violations[i].code,
           r->violations[i].plugin_id, r->violations[i].message, r->violations[i].count);
/* the test passes when r->violation_total == 0 */
```

Open your own handle before the host closes its own, so the library and its report stay loaded. `FINAL` also reports
what is still open when the host says it is done (`clap_entry` not deinitialised, instances not destroyed, notes held);
`RESET` clears the counters and the lists after the snapshot, for several cases in one process. `warnings[]` lists what
CLAP allows but is worth knowing (an audio-thread call on the main thread); a host passes with warnings. The report
also counts the calls (instances, activations, blocks and frames, notes, edits, flushes on each thread, state and
preset loads, renders, redraw requests, sleeps), the last `activate` arguments, and the last transport as a plug-in
that reads only flagged fields sees it. Each violation has a stable `code` a test can assert. If the host offers
`clap.log`, the plug-in also logs each new violation with `CLAP_LOG_HOST_MISBEHAVING`.

The report function is for tests only: SPEC 1.2's one exported symbol is the rule for real plug-ins, and
`sp16plugins-check --unit` allows `sp16plugins_conformance_report` only in a file whose plug-in ids all start with
`org.sp16plugins.conformance.`.

Built for the unit (`__arm__`), the plug-in also holds the host to the unit's fixed values: 44100 Hz (SPEC 3.1) and a
4/4 time signature (SPEC 5).

### Testing a host that generates rolls

Drive the host's repeat controls with the editor closed. Change rate during a held note and release the pad.
If the host supports several pads on one track, add a second pad and lift the first while the second rolls.
Check the intended keys, frame positions and release order in the host's event trace. After the last release,
check that `report(SP16PLUGINS_CONFORMANCE_READ)->held_notes` is zero before a stop or reset can clear it.
Run each instrument in isolation because the report counts notes across instances. Try both the CLAP instrument
and the MIDI-only instrument. The report checks the events it receives. Only the host's test knows which
strikes the gesture should have produced.

### Testing that a host's steps end

A step sends its off at the end of its length, whatever happens to the step or its track meanwhile (SPEC 4.7). A host
that decides the length while the step plays can lose the off when a setting changes:

1. Take a track that plays samples, switch it to the conformance instrument and put one step with a short length on it.
   The switch matters: the track's old type may have needed no offs.
2. Play the pattern. While the step sounds, switch it off.
3. Let the pattern run on for longer than the step's length and, without a stop, check that
   `report(SP16PLUGINS_CONFORMANCE_READ)->held_notes` is zero.

A stop sends all-notes-off and hides the fault, so read the report before STOP. Do the same while you shorten the
step's length, clear the pattern, change the pattern and change the track's own length setting. Then play two steps
that meet, on different keys, and look at the host's event trace: the off of the first comes no later than the on of
the second, and before it when both fall on one frame.

### Testing a host's track transpose

The conformance instrument itself does not offer `org.sixteen.transpose/1`, so a host sends it transposed keys. The
build also makes `sp16plugins-conformance-broken-transpose.clap`, a variant that offers it and breaks no rule. In it
the report has a 4.10 violation when the host calls `set_transpose` on the wrong thread or together with `process`, or
when, having called it once, it processes after an activation or `reset` without a new call. A host whose main thread
is its audio thread gets a 10.2 warning for the call instead, as for its other audio-thread calls. The plug-in knows
such a host by `clap.thread-check` or, without that, by its `process` calls on the main thread.

Set the track's transpose and play a step, then play the same pad live: check in the host's event trace that neither key
moved. Record the pad and play the pattern back: the step's key is the key of the live note. Then do the same with the
conformance instrument, which does not offer the extension. The step's key now carries the transpose, and the recorded
step must play the key that was heard live (SPEC 4.3). Last, change the transpose while a pattern plays, and check that
each `set_transpose` comes before the first note of the new pitch and after the last of the old one.

## The self-tests

`ctest` runs:

- `kit-unit-tests`: the `params-v1:` writer (17 significant digits, every double reads back as itself, non-finite
  values left out, a dot whatever locale is set) and reader (any JSON whitespace and number form; malformed arrays
  refused), the ELF reader's refusals, and the release ZIP check on ZIPs it builds (good layouts, and each rule of
  2.5 broken);
- `check-strict-plugin` (and `-no-fork`): `sp16plugins-check` passes the conformance plug-in, and the plug-in's own
  report shows no rule the checker broke as a host;
- `check-broken-*`: each variant of the plug-in (built from the same source with `CONF_BROKEN`) fails exactly the
  sections it breaks, some with only the group concerned (`--only`): block size (3.2), state (7.1), state of a plug-in
  that is random per instance (7.1), edits by flush ignored (no round trip judged), a dirty rectangle that misses
  painted rows, one past the canvas and a full render's rectangle short of it (9.1), edits from the plug-in with an
  unknown id and an unpaired gesture (6.7), edits on its page that it does not mark with `mark_dirty`, reported or not,
  or only when the page closes during a drag (7.6, warnings), a state that can no longer be saved then (7.1), release by
  id and a retrigger that cancels the previous voice's release (4.4), all-notes-off (4.5), offs ignored (4.4, 4.5, with
  a 4.3 warning for silent keys 0 and 127), choke ignored and choke handled like a release (4.4, 4.5), transport flags
  (5), sleep with a note still sounding and a tremolo that a sleep shifts (11.6), remote controls (6.2), `get_value`
  against `params-v1:` (7.2), presets that fail or report an error (8.1), the `knobs()` bank (6.3), version 1 painting
  (9.2), two instances sharing a filter (3.7), a host extension used without a null check (14.2), a plug-in that exits,
  aborts in `deinit` and hangs (8.1, 9.1, 10.1); and, for the unit only, one exported symbol too many (1.2), code built
  for VFPv4 (1.3), code built for ARMv7VE integer divide (1.3, `--elf-only`), and no `clap_entry` with a symbol without
  a version (1.2, 1.3, `--elf-only`). Of the `transpose-*` variants, twelve break one rule of 4.10 each: a short struct,
  a value that is ignored (also with a gain that moves once per block, by a chord, and in a drum plug-in that is silent
  at key 60), one that changes the sound at 0, one that bends or cuts the sounding note (bending is a warning), one that
  loses its off, one that ends up in the state (also in the drum plug-in, and in one that makes no sound).
  `transpose-noise` has no pitch to move and gets a 4.10 warning; `retrigger` ignores a second note-on for a held key (a
  4.4 warning). Twelve variants are not broken and must pass: `transpose-range` (keeps a transposed pitch in its range),
  `transpose-block-gain` (a gain that moves once per block must not look like an effect of the transpose),
  `transpose-pads` (sixteen pads, found by their names or at key 36), `echo` (its own echo rings on after a choke,
  longer when louder), `allowed` (a note id that sets the phase, a MIDI-only note port with a minimal host, a MIDI
  note-off that ends one note, a state load finished on a worker thread, per-thread data with a destructor on the audio
  thread, which the checker's thread must run before it unloads the library, row padding written: a 9.4 warning),
  `audio-input`, `track-input`, `transpose`, `sample-menu` and `steps` (the optional extensions of 3.9, 3.10, 4.10, 9.10
  and 9.11; `sample-menu-size`, `steps-size`, `audio-input-size` and `track-input-size` offer a short struct and fail,
  `steps-keeps` changes its answer, and `track-input-range` asks for a track the host does not have), `page-runs` (a tap
  that sets something going which keeps changing the state) and `host-paths` (a restart while it plays, a tail that
  grows with `clap_host_tail.changed`, `request_process` from `on_main_thread`);
- `check-template`: builds `template/` and checks `template-plugins.clap` with zero failures and zero warnings (adding
  `--unit` for the ARM build);
- `check-plugin-option`, `check-zip-option`, `check-elf-only`: the options of the same names;
- `bad-host-*`: `sp16plugins-bad-host` breaks one rule per mode, and the plug-in's report must show it (`good`,
  `reset-after-stop` and `off-key-wildcard` break none and must show none; `process-main` and `transport-no-header`
  must show a warning). The `transpose-*` modes do the same with the `transpose` variant and SPEC 4.10;
  `transpose-good` and the two `transpose-one-thread` modes break nothing. The `tracks-*` modes do it with the
  `track-input` variant and SPEC 3.10; `tracks-good` breaks nothing. The good session also sends an edit inside
  a block and a `PARAM_MOD` to the modulatable parameter, which 6.1 allows. `sp16plugins-bad-host <clap> --list` lists
  the modes.

## Licence

MIT; the CLAP headers keep their own licence.
