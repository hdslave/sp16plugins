# Changelog

## 0.2 (unreleased)

- Added [STICK.md](STICK.md), the stick layout, version 0.1 (draft): one place each for programs, projects, samples,
  plug-ins, presets, settings and boot files, what a release ZIP may contain, and how programs share a stick with the
  unit's own software. Every program lives in `apps/` and keeps its settings in `data/`, and the player's work
  is in `PIONEER DJ SAMPLER/`, the folder of the unit's own software. The player puts a download, unopened, in
  `updates/`, and the launcher installs it (STICK.md 2, 3).
- STICK.md also covers the start menu that EMBER16 offers to every program: what an `app.ini` and a start screen need to
  work with every launcher, programs on Linux 6.12, a program on the unit's internal storage, the files that launchers
  leave for each other, and where that menu differs from this layout (3.4, 3.6, 3.8 to 3.13, 10).
- Binary: one build of a plug-in serves the unit's own Linux and Linux 6.12, so a host for 6.12 that loads plug-ins is a
  soft-float build as well (SPEC 1.6).
- Files: user presets are in `data/presets/Plugins/`. Hosts still read `Presets/Plugins/` (SPEC 2.6, 8.3).
- Files: a plug-in's release ZIP holds the `.clap`, one `LICENSES.txt`, the launcher's `package.txt` and, only for data
  the plug-in reads, one folder. It goes into `updates/`, or its `.clap` into `Plugins/` (SPEC 2.5), because Finder's
  Replace with the older form deletes the player's other plug-ins. Manuals are a separate download and no longer go on
  the stick, for plug-ins and programs alike (SPEC 2.5, 2.7; STICK.md 1.1, 2). An installer deletes the manuals of older
  releases that it recognises by their content, and leaves licences and every other file (SPEC 2.9). Plug-ins that are
  already on a stick need no change. The template makes the new ZIP; the checker accepts the older forms with a warning.
- Files: a host ignores hidden files, such as macOS's `._Synth.clap` (SPEC 2.2).
- Files: a program may keep a bundled plug-in in a folder of its own until it moves it to `Plugins/`, and a kept copy of
  a replaced plug-in until the next update of it. No host loads either (SPEC 2.1, 2.9; STICK.md 7.2).
- Added optional `org.sixteen.transpose/1` (SPEC 4.10, `include/sixteen/transpose.h`): a host passes its track
  transpose to an instrument whose keys pick a chord, a step or a sound, or that plays a sequence of its own, instead of
  adding it to the keys. No key carries it then, live keys included, and a recorded key is stored as it was sent. The
  value applies from the start of the next block. Plug-ins and hosts without it work as before.
- Added optional `org.sixteen.sample-menu/1` (SPEC 9.10, `include/sixteen/sample-menu.h`): a plug-in that plays the
  player's files opens the host's own sample menu to choose them, instead of a file list of its own (2.8). A file kept
  outside the shared folder is stored by its absolute path (7.5). Plug-ins and hosts without it work as before.
- Added optional `org.sixteen.steps/1` (SPEC 9.11, `include/sixteen/steps.h`): on its open page, a plug-in reads and writes
  the notes of the host's own steps that play it, and it can say which notes of a step stay when the player records
  another there. A host marks the notes a player sends now as live (4.12). Plug-ins and hosts without either work as
  before. The checker tests the shape of the extension and that `keeps` gives the same
  answer twice.
- Notes: what keys mean for an instrument with its own sequencer, that what a key selects or shifts ends with its note,
  and that a recorded step replays the pitch that was heard while the track transpose stays the same (SPEC 4.3). A
  second note-on for a held key should strike again (4.4). Every note a host starts ends, and an off comes no later than
  the on of the note it meets (4.7). Drum pads are named through `clap.note-name` and sit on keys 36 to 51 (4.11). A
  sequence of the plug-in's own takes its place from `song_pos_beats` (5).
- Parameters: the slots of a page follow the reading order of the plug-in's screen, and `suggest_page` is called each
  time the screen opens or a tab is tapped (SPEC 6.2). Recording and playing motion, a gesture around every edit the
  player makes on the plug-in's screen, a tap included, and no echo of host values (6.7). Automation is temporary: the
  parameter's own value comes back and is the one saved (6.8). Continuous parameters move without clicks (6.9).
- State: a plug-in tells the host about what the player changed on its screen with `clap_host_state.mark_dirty` (SPEC
  7.6), since a host may otherwise never save a pattern or another value that is not a parameter. The template now does
  it for every edit of its screen and has `stateChanged()` for the rest. Plug-ins made from an earlier template should
  take it over. The checker tries 160 inputs on the page and warns when one changed the state unannounced.
- Files: `PIONEER DJ SAMPLER/Samples/` holds the player's audio files, a plug-in's file may be renamed once to match a
  new public name, installers may remove replaced files, and the release ZIP is named `<File>-<version>-SP-16.zip` (SPEC
  1.5, 2.3 to 2.5, 2.8, 2.9). States that name a file load without it (7.5).
- Screen and cost: a tap tolerates about 25 pixels of drift (SPEC 9.9). A plug-in should fit the audio period with
  every bundled preset at full polyphony, and a lower-cost mode is off by default (10.8).
- Track mute is told apart from BYPASS: the host silences the output and sends no event (SPEC 12.3 to 12.5). A host may
  offer a mute of the steps alone; the instrument should then see a stopped transport, without a release of held notes.
  A value sent by automation or a step lock wakes a sleeping plug-in (11.5).
- The checker tests `org.sixteen.transpose/1`, warns when a plug-in ignores a second note-on for a held key, and
  refuses a release ZIP that writes under `Samples/` by name. Where key 60 is silent it plays the plug-in's named
  pads, or key 36. The conformance plug-in has a `transpose` variant that reports a host's calls on the wrong thread
  or missing after an activation. Host authors get two more test sessions: that a step's note ends, and that a
  transposed track keeps its keys.
- The guides cover the same ground with code: track transpose, keys that select steps, drum pads, encoder pages that
  follow the screen, gestures of an XY pad, taps, states that name files, and measuring every bundled preset.

- Added optional `org.sixteen.audio-input/1` (SPEC 3.9) for live audio and notes on the same instrument.
  Existing instruments retain silent inputs. The checker exercises live audio with note events and split blocks.
- Added optional `org.sixteen.track-input/1` (SPEC 3.10): a plug-in names the track it wants on an auxiliary input, and
  the host supplies that track's sound. Other auxiliary inputs stay silent. The checker answers the request and the
  conformance plug-in's `track-input` variant checks a host's calls.

- Clarified multi-core audio thread scheduling (SPEC 10.2, 14.1), parameter `cookie` delivery and restart extension
  re-querying (SPEC 3.6, 6.1), host-side gesture pairing under queue pressure (SPEC 6.4), and non-finite output
  parameter values (SPEC 6.7).
- Updated `conformance/` so the checker and bad-host rig pass `clap_param_info.cookie`, and the conformance plug-in
  checks `cookie` on `CLAP_EVENT_PARAM_VALUE` and `CLAP_EVENT_PARAM_MOD` events.

- Defined valid tempo values in block transport and transport events, and clarified optional offline rendering.
- Clarified how plug-ins retry refused parameter reports, preserve gesture pairing, and suppress values
  superseded by a host edit or load. Documented `CLAP_EVENT_DONT_RECORD` for automation recording.
- Updated the template's parameter queue and added regression tests for retries, newer values and queue
  saturation. The template also guards buffer pointers and ignores invalid tempo updates.
- Updated the DriftOS host notes and performance links. Added source references for CLAP support in EMBER16
  and LiveSP16 and touch guidance for stepped controls.

- Clarified how host-generated rolls use ordinary notes (SPEC 4.7). The host owns touchstrip mapping.
  The checker now exercises same-frame retriggers and the release of a two-key roll. The plug-in API is unchanged.
- Shared `PluginDocs/` keeps the manuals and licences of older packages outside plug-in discovery (SPEC 2.7).
- The template and ZIP checker validate path components throughout the archive. The checker accepts bare `.clap`
  filenames on Linux and skips fractional `params-v1:` ids even when they round to a whole number.
- For plug-in authors: [docs/getting-started.md](docs/getting-started.md) (from a copy of the template to a plug-in
  on the unit), guides on notes, parameters and the encoders, the screen, state and presets, performance, testing and
  release, and licensing; [template/](template/README.md), a working instrument and effect in one `.clap` with a
  CMake helper, the unit toolchain file and a packaging script; [toolchain/](toolchain/Dockerfile), a recipe for the
  unit's cross toolchain.
- The conformance kit ([conformance/](conformance/README.md)), built to the SPEC 0.2 rules:
  - `sp16plugins-conformance.clap`, a strict test plug-in (four plug-ins in one file) that records every host call,
    checks it against the SPEC and reports what the host broke through a test-only `sp16plugins_conformance_report()`
    (`conformance/include/sp16plugins/conformance.h`);
  - `sp16plugins-check`, a strict host that drives each plug-in of a `.clap` by the SPEC and reports by section, with
    `--unit` for the binary rules of SPEC 1.2 and 1.3;
  - self-tests: the checker passes the strict plug-in; broken variants of it fail their sections; a broken host's
    breaches show in the strict plug-in's report;
  - CMake builds for macOS, Linux and the unit (with the template's toolchain file,
    `template/cmake/sp16plugins-unit.cmake`).
- The CLAP 1.2.9 headers without the draft extensions and `all.h`, in `third_party/clap/` (each file kept unmodified,
  MIT).
- The standard, corrected against CLAP 1.2:
  - the block transport is `clap_process.transport`; bundled presets come from the preset-discovery factory; sleep
    follows the process status as CLAP defines it (TAIL through `clap.tail`), with one stated departure: a host may
    put a CONTINUE plug-in to sleep after about 5 s of quiet;
  - plug-ins implement `clap.audio-ports`; notes go to the first CLAP-dialect note port; `note_id` -1, the
    wildcards and what stop, choke and scene changes send are defined; expression events, events at any frame and
    `PARAM_MOD` are allowed; momentary parameters are advised against;
  - `request_restart`, latency, any number of instances, one main thread per instance, `stop_processing` before
    every stop, `CLAP_PROCESS_ERROR`, the CPU features of the unit, and the host extensions a plug-in may rely on
    (section 14);
  - `params-v1:` (17 significant digits, number forms, ids) and the user-preset file (canonical base64, ASCII-only
    case, replacing keeps the file name, temporary names, listing) pinned down; the release ZIP layout made exact.
- Clarified: weak unversioned symbols (1.3), files beside the `.clap` and ZIP folder entries (2.5), MIDI note-offs
  for a key held more than once (4.4), a choke's fade (4.5), `NOTE_END` (4.9), edits a plug-in makes itself (6.7),
  `params-v1:` as a stated departure from CLAP (7.2), `request_redraw` while the page is closed (9.1), the row
  padding beyond the canvas (9.4), calls while processing (10.7), waking and sleeping without a change in sound
  (11.5, 11.6).
- [docs/hosts.md](docs/hosts.md): freesp16 v2, the v1 plug-in branch and hdslaveOS-16 compared with the standard,
  section by section.

## 0.1 (2026-11-28, draft)

- The standard (SPEC.md): binary, shared folders, audio, notes, transport, parameters and encoders, state
  (`params-v1:`), presets (the user-preset file format), the screen extension, threads, sleep, BYPASS, versioning.
- `include/sixteen/screen.h` (`org.sixteen.screen/2`, from freesp16's plug-in SDK) and
  `include/sixteen/screen-v1.h` (`org.sixteen.screen/1`, frozen).
