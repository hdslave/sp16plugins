# sixteen-clap

An app-neutral standard for CLAP plug-ins on the Pioneer DJ TORAIZ SP-16: what a plug-in can rely on in any app
that hosts it, and what such an app must do. One `.clap` built to it runs in every app that follows it.

- [SPEC.md](SPEC.md): the standard (version 0.1, a draft): the binary, the shared folders, audio, notes, transport,
  parameters and the encoders, state, presets (the user-preset file format), the plug-in's screen, threads,
  sleep and BYPASS.
- [include/sixteen/screen.h](include/sixteen/screen.h): `org.sixteen.screen/2`, the plug-in's own picture on the
  page body. Copied unchanged from freesp16's plug-in SDK (`sdk/sp16-clap`), MIT, its copyright notice in
  [licenses/MIT-freesp16-sdk.txt](licenses/MIT-freesp16-sdk.txt).
- [include/sixteen/screen-v1.h](include/sixteen/screen-v1.h): `org.sixteen.screen/1`, the first version, frozen,
  with its C names suffixed `_V1` so it can be included beside `screen.h`. The id and struct layouts are the original
  ones, so plug-ins built with the original header are binary compatible.

The standard covers only what a plug-in sees. Each app keeps its own pages, projects and engine. Apps and plug-ins
are licensed as their authors choose; this repository is MIT.

## For plug-in authors

Build a CLAP 1.2 plug-in to [SPEC.md](SPEC.md) section 1 (32-bit ARM, `softfp`, glibc 2.13 or older, static C++
runtime, `clap_entry` only), ship it as the release ZIP of section 2.5, and offer:

- `clap.remote-controls` pages for the six encoders;
- `org.sixteen.screen/2` for your own page, and `org.sixteen.screen/1` as well if it must also show in hosts that
  only have version 1;
- `clap.state`, or at least `clap.params` (the host then saves your parameters itself, section 7.2);
- bundled presets through `clap.preset-discovery` if you have them.

## For host authors

Implement [SPEC.md](SPEC.md) and keep to the CLAP 1.2 thread rules (section 10). Then prove it with the conformance
kit in [conformance/](conformance/README.md):

- load `sixteen-conformance.clap` (four strict plug-ins: an instrument with state, presets and both screen versions, a
  parameters-only instrument with a MIDI note port, a stereo and a mono effect) in your host's test suite, drive it
  as a user would, and read `sixteen_conformance_report()`: every rule your host broke, with its SPEC section;
- run `sixteen-check` on the plug-ins you ship or test with, to see what they rely on.

For plug-in authors the same kit has `sixteen-check <file.clap> --unit`, which drives every plug-in in the file as a
strict host and checks the binary for the unit; run it in CI under `qemu-arm` in the SP-16 toolchain image.

## Where the hosts stand (2026-11-28)

Read from each host's public code at the commit named. "Yes" means it is there; it does not mean it was tested on a
unit.

| | freesp16 `main` (v2, `af37701`) | freesp16 `feat/plugin-tracks` (PR #16, v1 at `737c5a9`) | hdslaveOS-16 `main` (v1, `92c1e3c`) |
|---|---|---|---|
| Shared folders (2.1, 2.6) | no: `<data>/Plugins` (freesp16 PR #41 open) | yes | yes |
| Screen version 2 | yes (not yet on a page) | no | no |
| Screen version 1 | no | yes | yes |
| `clap.remote-controls` on the encoders | yes (not yet on a page) | no: six per page in the plug-in's order, or the version 1 bank | as PR #16 |
| `params-v1:` state (7.2) | no | yes | yes |
| User presets in the 8.3 format | no: its own format, not yet used | yes | yes |
| `activate(rate, 1, 64)` (3.2) | yes | no: `activate(rate, 64, 64)` | as PR #16 |
| CLAP thread rules (10) | partly | yes since `737c5a9` | yes since `767a0e2` |

The plug-in branch is being moved onto freesp16's v2 rewrite. That work supports both screen versions, version 1
knob banks, `clap.remote-controls`, `params-v1:` state and the shared folders, with user presets in this format in
progress.

## Changing the standard

Open a pull request with the change, the reason, and the hosts and plug-ins it affects (SPEC.md section 13). Extension
ids never change meaning: a changed extension gets a new id.

## Licence

MIT, [LICENSE](LICENSE). `include/sixteen/screen.h` keeps its own MIT notice
([licenses/MIT-freesp16-sdk.txt](licenses/MIT-freesp16-sdk.txt)).
