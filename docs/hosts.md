# The hosts and this standard

Where each public SP-16 host stands against [SPEC.md](../SPEC.md) version 0.2, read from its code at the commit
named (2026-11-28). This is a reading of source code, not a test on a unit. Corrections are welcome by pull request.

| Short | Host | Commit |
|---|---|---|
| **v2** | freesp16 `main`, the v2 rewrite (its own CLAP host, `src/plugin`) | `af37701` |
| **v1** | freesp16 `feat/plugin-tracks`, the v1 plug-in branch (PR #16, closed on 2026-11-28 when v2 was released) | `737c5a9` |
| **hdslaveOS** | hdslaveOS-16 `main` (a fork of freesp16 v1; same plug-in host code as v1) | `7505166` |

A port of the v1 plug-in branch onto v2 is in progress; this page will follow it when it is published.

## At a glance

| Section | v2 | v1 and hdslaveOS |
|---|---|---|
| 1.4 refuse bad binaries without crashing | yes: ELF check, then a probe in a child process | no: loads in-process at scan and mount |
| 2.1 shared folders | no: `<data>/Plugins` (freesp16 PR #41 open) | yes |
| 2.3 search order, duplicates | partly: sorts paths of every folder together | partly: keeps duplicates |
| 2.4 fall back to the id | yes | no: the stored path always wins |
| 3.2 `activate(rate, 1, 64)` | yes | no: `activate(rate, 64, 64)` |
| 3.3 plug-ins without `clap.audio-ports` | stereo fallback, also for effects | stereo fallback for instruments; effects refused |
| 3.3 ports beyond one in, one out | main port used, others silent | refused |
| 3.6 `request_restart`, latency | yes, compensated up to 8192 frames (effects not yet in FX slots) | no: `request_restart` does nothing, latency read once, not compensated |
| 4.1 note port and dialect | follows the port's preferred dialect (MIDI when preferred); no notes to MIDI2/MPE-only ports | CLAP events, port 0; note ports not read |
| 4.4 note ids | unique ids; 0 sent on events that name no note | always -1; a second note-on for a held key |
| 4.5 stop, choke group | wildcard off on stop and scene change; chokes by id | wildcard choke on stop, choke, mode change, swap; `reset()` on a full stop |
| 4.8 expression, CCs | pitch bend as tuning or MIDI ±2, pressure, CCs to MIDI ports | none |
| 5 transport | `clap_process.transport`, all four flags | `clap_process.transport`, time-signature flag since `737c5a9` |
| 6.1 events at any frame, `PARAM_MOD` | yes (automation, modulation) | edits at frame 0 only |
| 6.2 remote-controls | yes (not yet on a page); fallback skips hidden and read-only | no: six per page, every parameter |
| 6.4 gestures | yes | no |
| 7.2 `params-v1:` | no | yes; non-finite values written as `null` |
| 7.3 edits still queued at save | keeps none: saves and clears the dirty flag | temporary copy with the queued values |
| 7.4 state before activation | yes | no: after |
| 8.1 bundled presets | PLUGIN and FILE locations | PLUGIN locations; drops presets that name no plug-in |
| 8.3 user presets | no: its own format, not yet used | yes, except as listed below |
| 9 screen | version 2 (not yet on a page) | version 1 |
| 10.1 init once per library | no: once per registry and path | yes since `737c5a9` |
| 10.2 stop before sleep, BYPASS | yes before sleep | no: a sleeping, bypassed or failed plug-in stops getting `process` without `stop_processing` |
| 10.4 failed `start_processing` | retried on each wake, not reported | yes since `737c5a9` |
| 10.5 `CLAP_PROCESS_ERROR` | stops until the next wake | `process` again next block |
| 11 sleep | follows the process status; does not wake on transport start or a preset load | instruments: TAIL treated as CONTINUE; effects never sleep; processes every block while playing |
| 12 BYPASS | flag stored, not used by the instrument adapter | yes, one choke since `737c5a9` |
| 14.1 host extensions | log, thread-check, params, state, latency, tail, audio-ports, note-ports, timer-support, preset-load, remote-controls, screen-host/2 | log and params; `rescan` and `clear` do nothing |

## User presets in v1 and hdslaveOS against 8.3

The folder, file names, members, base64 form, name rules, atomic write and refusals match. The differences:

- A `params-v1:` state with a non-finite value is written with `null`, which its own reader then refuses.
- A `params-v1:` state whose ids are all unknown is refused instead of applying nothing; an id written as `1.0` is
  refused.
- Names are compared with a locale-dependent case-insensitive match, not ASCII only; the difference shows only for
  letters outside ASCII.
- The JSON is written over several lines with CRLF line ends (readers of 8.3 accept that).
- Saving takes an advisory lock on the folder and refuses to save while another process holds it.

## Release ZIPs in hdslaveOS's packager against 2.5

`tools/bundle-plugins.py` refuses anything in `Presets/` and files at the stick's root, and requires exactly one
`.clap` under `Plugins/`. It also keeps other top-level folders as they are, accepts a `.clap` and other files at any
depth under `Plugins/`, matches `Plugins` case-sensitively, and rewrites the older `<app>-data/<app>/Plugins/`
layout into `Plugins/`.
