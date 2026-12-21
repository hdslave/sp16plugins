# Changelog

## 0.2 (unreleased)

- Added optional `org.sixteen.audio-input/1` (SPEC 3.9) for live audio and notes on the same instrument.
  Existing instruments retain silent inputs. The checker exercises live audio with note events and split blocks.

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
- Shared `PluginDocs/` keeps manuals and licences outside plug-in discovery. The template uses it for new packages.
  The ZIP checker accepts it alongside existing `Plugins/`-only layouts.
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
