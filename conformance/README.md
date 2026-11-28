# The SIXTEEN conformance kit (0.2)

Two tools that test the two sides of [SPEC.md](../SPEC.md):

- **The conformance plug-in** (`plugin/`) is a strict CLAP plug-in for **hosts**. A host's test suite loads it like any
  plug-in, drives it, and reads back every rule the host broke, with its SPEC section.
- **sixteen-check** (`check/`) is a strict host for **plug-ins**. It loads a `.clap`, drives each plug-in in it the way
  the SPEC says a host does, and reports what the plug-in got wrong, by SPEC section.

The kit checks the rules of SPEC 0.2 where they differ from 0.1 (the transport, sleep, note ports and wildcards, audio
ports, block sizes, presets, latency and restarts, threads, instances, `params-v1:`, exports and libraries).

| Folder | What it is |
|---|---|
| `include/sixteen/conformance.h` | The conformance plug-in's report: one test-only C function and its structs |
| `plugin/` | The conformance plug-in, C++17 with a C ABI, and the export lists that keep it to its two symbols |
| `host/` | A small CLAP host core (loading, `clap_host_t`, an audio thread, events, buffers, streams, `params-v1:`) |
| `check/` | `sixteen-check`, and its reader of the unit's ELF rules (SPEC 1.2, 1.3) |
| `tests/` | The self-tests: a deliberately broken host, and unit tests of the kit's own parts |
| `../cmake/sp16-unit.cmake` | The CMake toolchain file for the unit |
| `../third_party/clap/` | The CLAP 1.2.9 headers (free-audio/clap tag 1.2.9, unmodified, MIT) |

## Building

On macOS (Apple clang) or Linux (gcc or clang), CMake 3.16 or newer:

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build
```

This builds `build/conformance/sixteen-conformance.clap` (a loadable module; no macOS bundle is made, the checker opens
the file directly), its broken variants, `sixteen-check`, `sixteen-bad-host` and the unit tests.

For the unit, in the `sp16-toolchain:gcc11-egl` image (an `arm-linux-gnueabi` GCC, the glibc 2.13 sysroot in
`/opt/sp16/sysroot`, `qemu-arm`). CTest then runs the ARM programs under `qemu-arm -L /opt/sp16/sysroot` and adds
`--unit` to every check:

```sh
docker run --rm -v "$PWD":/work -w /work sp16-toolchain:gcc11-egl sh -c 'cmake -S . -B build-unit -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/sp16-unit.cmake && cmake --build build-unit -j3 && ctest --test-dir build-unit'
```

`SIXTEEN_CHECK_JOBS` (default 3) sets how many check processes each `sixteen-check` in the self-tests runs at once.

## sixteen-check, for plug-in authors

```sh
sixteen-check [--unit] [options] <file.clap>
```

It prints one line per check, `PASS`, `FAIL`, `WARN`, `SKIP` or `INFO` with the SPEC section, grouped by plug-in, and
a summary with the failing sections. It exits 0 when nothing failed, 1 when something did, 2 on a usage error.

| Option | |
|---|---|
| `--unit` | Also the binary rules for the unit: 32-bit little-endian ARM ELF shared object, EABI 5, no hard-float flag and no hard-float build attribute, glibc symbol versions up to 2.13, only the listed libraries (`libc`, `libm`, `libpthread`, `libdl`, `librt`, `ld-linux.so.3`), only `clap_entry` exported. Read from the file's own headers, on any platform. It also notes the CPU the binary was built for (the unit has Cortex-A9 cores: ARMv7-A, VFPv3 and NEON) |
| `--elf-only` | Only the binary rules, for a desktop that cannot load an ARM `.clap` |
| `--plugin ID` | Only this plug-in of the file (repeatable) |
| `--only basics,blocks,...` | Only these groups of checks (below) |
| `-j N` | N check processes at once (default 1) |
| `--timeout S` | Seconds per check process (default 600). Under qemu, heavy plug-ins need more |
| `--no-fork` | Everything in one process: one `clap_entry.init`, and a crash ends the run |
| `--verbose` / `--quiet` | Print the plug-in's log / only `FAIL` and `WARN` lines |
| `--expect-fail S,...`, `--expect-warn S,...` | For the kit's self-tests: succeed only if exactly these sections fail and these have warnings |

Each group runs in its own child process that loads the library, calls `clap_entry.init` once, runs the group and calls
`deinit`. A plug-in that crashes or hangs fails that group (with the signal or the timeout) and the other groups still
run. The child's standard output goes to standard error, so a plug-in's own prints do not mix with the report.

The checker is a host as the SPEC describes one: a main thread and a separate audio thread, `activate(44100, 1, 64)`,
`start_processing` before `process` and `stop_processing` before it stops calling it, `clap_process.transport` on
every block, notes at their frames, host edits at frame 0 of a block, a wildcard choke in the last block it
processes, `request_restart` honoured, the latency and the tail read after each activation, and one `clap_host_t` per
instance.

| Group | SPEC | What it does |
|---|---|---|
| (library) | 1.1, 1.5 | `clap_entry` and every descriptor built for CLAP 1.2, a factory with plug-ins, unique reverse-domain ids |
| `basics` | 3.2, 3.3, 3.4, 3.5, 3.6, 3.7, 4.1, 6.1, 6.2, 13.3 | `clap.audio-ports` (a MUST; a legacy stereo fallback is used without it), the main ports (IS_MAIN, else port 0) with 1 or 2 channels; the note port the notes go to (the first with the CLAP dialect, else the first with MIDI, else CLAP on port 0 without `clap.note-ports`); every parameter's info and value; the remote-controls pages name existing parameters (or the fallback pager); `activate(44100, 1, 64)`, the latency and the tail; six instances at once (one playing, one state-only, one destroyed without ever being activated, one made again from state); and the same output with a host that offers only `clap.log` and `clap.params` and other host strings |
| `blocks` | 3.2 | The same notes, input and a host edit with 1-frame, 37-frame, random 1..64-frame and 1, 2, ... 64-frame blocks against 64-frame blocks. A difference is a warning (SPEC 3.2 makes block-size independence a warning); an error or a crash with small blocks fails |
| `notes` | 4.3, 4.4, 4.5 | With the transport stopped (so a plug-in's own sequencer stays silent): an off with -1 releases by key like an off with the note's id; two notes of one key, released by id (the other keeps sounding) and without ids (-1 releases every held note of the key); all-notes-off (`NOTE_OFF` all -1, or CC 123) is like an off for each note; the wildcard choke (`NOTE_CHOKE` all -1, or CC 120) and a choke by id silence at once; keys 0 and 127, velocities 0 and 1 |
| `transport` | 5 | The output does not change when the seconds timeline and the loop fields hold values while their flags are clear; and whether the output follows the tempo (a note) |
| `state` | 6.1, 7.1, 7.2 | Every writable parameter edited by `params.flush` before activation; then `state.save`, `state.load` into a fresh instance and the same output (also when the stream reads 3 bytes at a time and writes 5); without `clap.state`, the `params-v1:` text written with 17 significant digits, read back and applied to a fresh instance, the same output, and the same text again after the round trip |
| `presets` | 7.1, 8.1 | The preset-discovery factory's providers, their PLUGIN locations (with a null location), the presets that name the plug-in or none, each loaded through `clap.preset-load`; the state of a loaded preset round-trips |
| `screen` | 6.3, 9.1, 9.2, 9.3 | Version 2 as a host that has it: the clamped preferred canvas, a full render with one rectangle covering the canvas and every pixel painted, renders only when asked, dirty rectangles inside the canvas and no pixel changed outside them, nothing written into the row padding or past the last row, touch and selector, close and reopen. Version 1 on a second instance, as a host that has only version 1: a forced render paints the whole 780 x 285 canvas, `false` only when unchanged, the `knobs()` bank names existing parameters and a terminated tab name |
| `sleep` | 11.1, 11.2 | The same scenario processed on every block, and with sleep as SPEC 11.1 allows it (SLEEP: until a wake; CONTINUE_IF_NOT_QUIET: after one quiet block; TAIL: after `clap.tail` frames of quiet, never for an infinite tail; CONTINUE: after 3450 blocks of 64 frames of quiet; quiet means an output peak of at most 1e-6, no note held and silent input), waking for notes, an edit, the transport starting, input, and `request_process`. It fails when the plug-in slept where processing on would have sounded (peak above 1e-4), and warns when the output after a wake differs |

"The same output" means that no sample differs by more than 1e-4 (-80 dBFS). Float rounding that depends on how a
loop is split (vectorised loops and their tails, summation order) stays far below that, while a real dependence on
block size (events moved to a block start, smoothing or control-rate work per block) shows far above it. When two
outputs differ, the checker renders the reference again on a fresh instance: if two fresh instances given the same
input already differ (randomness per instance), the comparison is reported as not judged instead of failed.

The release checks of `notes` first measure how long a single note takes to become quiet after its off (below 1e-4,
or four times the plug-in's own idle level) and allow that time plus 0.5 s. A note that dies away while held (a
one-shot) skips the checks that need a sustained note. A slow choke is a warning that compares the level 20 to 200 ms after the
choke with the level after an off for each note, to tell an effect tail inside the plug-in from a choke handled like a
release.

Not checked: SPEC 2 (folders, scanning, release ZIPs) and 8.3 (user preset files) are host matters outside a single
`.clap`; 7.3 and 7.4 are about when a host saves; 10.5 (blocking or allocating in `process`) cannot be seen from
outside; 12 (BYPASS) and the latency compensation itself are host behaviour; 9.5 (where the canvas appears) is the
host's page.

### In a plug-in's CI

Build the `.clap` for the unit, build `sixteen-check` with `cmake/sp16-unit.cmake`, and run it under qemu in the same
image; a non-zero exit fails the job:

```sh
qemu-arm -L /opt/sp16/sysroot build-unit/conformance/sixteen-check --unit -j 3 --timeout 1800 Plugins/MyPlugin.clap
```

On a desktop runner, check the unit binary with `sixteen-check --elf-only Plugins/MyPlugin.clap`, and the plug-in's
behaviour with a desktop build of the same plug-in: `sixteen-check MyPlugin.clap`.

## The conformance plug-in, for host authors

`sixteen-conformance.clap` holds four plug-ins that together use what SPEC.md lets a plug-in use:

| Id | What it has |
|---|---|
| `org.sixteen.conformance.instrument` | `clap.state`, `clap.params` (9), `clap.remote-controls` (2 pages), a note port that supports CLAP and MIDI and prefers MIDI (a host still sends CLAP events), a stereo output, a stereo side input (SPEC 3.4: fed silence with `constant_mask` set), bundled presets through the preset-discovery factory (PLUGIN location; one preset names it, one names none, one names a plug-in the file does not have), `clap.preset-load`, `org.sixteen.screen/2` (prefers a 640 x 240 canvas) and `/1` with a `knobs()` bank |
| `org.sixteen.conformance.params-only` | `clap.params` without `clap.state` (SPEC 7.2), one read-only parameter, a MIDI-only note port, a mono output, `org.sixteen.screen/1` only with a `knobs()` bank, no remote controls; returns CONTINUE |
| `org.sixteen.conformance.stereo-fx` | A stereo effect with `clap.state` and a BYPASS parameter; returns CONTINUE_IF_NOT_QUIET |
| `org.sixteen.conformance.mono-fx` | A mono effect, a delay with `clap.latency` and `clap.tail` of 37 frames, or 74 after its Delay parameter is set (a change while active calls `request_restart`); returns TAIL |

It records every host call and checks it against the SPEC: the thread of each call (each instance's main thread is
the thread of its `plugin->init`; `process` and the other audio-thread calls must come from another thread and never
two at once; the host's `clap.thread-check` must agree), the `clap_entry` init and deinit pairing with the live
instances, the lifecycle order, the `activate` arguments, the frame counts, the audio buffers, the order, time, kind,
port, channel, key, velocity and id of every event, the note dialect, wildcards, host edits at frame 0, gestures, the
transport and its flags, `params.flush` on the right thread, notes still held when the host stops using an instance,
the restart and latency rules, preset loads, and every screen call (canvas size, render requests, renders after
`on_close`, touches inside the canvas, version 1 after version 2 was asked for).

A host's test suite reads the results with the one extra exported function of `include/sixteen/conformance.h`:

```c
#include <dlfcn.h>
#include <sixteen/conformance.h>

void* lib = dlopen(path_of_the_clap, RTLD_NOW | RTLD_LOCAL); /* the library the host loaded: same file, same state */
sixteen_conformance_report_fn report = (sixteen_conformance_report_fn)dlsym(lib, SIXTEEN_CONFORMANCE_REPORT_SYMBOL);
/* ... drive the host: load the plug-ins, play, open their pages, save and load, tear down ... */
const sixteen_conformance_report_t* r = report(SIXTEEN_CONFORMANCE_FINAL);
for (uint32_t i = 0; i < r->violation_count; ++i)
    printf("SPEC %s [%s] %s: %s (%u times)\n", r->violations[i].section, r->violations[i].code,
           r->violations[i].plugin_id, r->violations[i].message, r->violations[i].count);
/* the test passes when r->violation_total == 0 */
```

Open your own handle before the host closes its own, so the library and its report stay loaded. `FINAL` also reports
what is still open when the host says it is done (`clap_entry` not deinitialised, instances not destroyed, notes held);
`RESET` clears the counters and the list after the snapshot, for several cases in one process. The report also counts
the calls (instances, activations, blocks and frames, notes, edits, flushes on each thread, state and preset loads,
renders, redraw requests, sleeps), the last `activate` arguments, and the last transport as a plug-in that reads only
flagged fields sees it. Each violation has a stable `code` a test can assert. If the host offers `clap.log`, the
plug-in also logs each new violation with `CLAP_LOG_HOST_MISBEHAVING`.

The report function is for tests only: SPEC 1.2's one exported symbol is the rule for real plug-ins, and
`sixteen-check --unit` allows `sixteen_conformance_report` only in a file whose plug-in ids all start with
`org.sixteen.conformance.`.

Built for the unit (`__arm__`), the plug-in also holds the host to the unit's fixed values: 44100 Hz (SPEC 3.1) and a
4/4 time signature (SPEC 5).

## The self-tests

`ctest` runs:

- `kit-unit-tests`: the `params-v1:` writer (17 significant digits, every double reads back as itself, non-finite
  values left out) and reader (any JSON whitespace and number form; malformed arrays refused), and the ELF reader's
  refusals;
- `check-strict-plugin` (and `-no-fork`): `sixteen-check` passes the conformance plug-in, and the plug-in's own report
  shows no rule the checker broke as a host;
- `check-broken-*`: each broken variant of the plug-in (built from the same source with `CONF_BROKEN`) fails exactly
  the sections it breaks: block size (a 3.2 warning), state (7.1), dirty rectangles (9.1), release by id (4.4),
  all-notes-off (4.5), transport flags (5), sleep (11.1), remote controls (6.2), `get_value` against `params-v1:`
  (7.2), presets (8.1), the `knobs()` bank (6.3), choke (4.4, 4.5), version 1 painting (9.2), and, for the unit only,
  one exported symbol too many (1.2);
- `bad-host-*`: `sixteen-bad-host` breaks one rule per mode, and the plug-in's report must show it (`good` breaks
  none and must show none). `sixteen-bad-host <clap> --list` lists the modes.

## Licence and provenance

MIT, like the rest of the repository. The code is new; its design follows hdslave's CLAP test fixture and host from
freesp16's version 1 plug-in branch (a multi-descriptor test `.clap` with an exported probe of what the host did, the
macOS bundle lookup, fixed event storage, and the preset listing that tells whether a preset names the plug-in). The
CLAP headers in `third_party/clap/` are free-audio's, unmodified, with their own MIT licence.
