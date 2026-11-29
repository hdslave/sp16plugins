# sixteen-clap

An app-neutral standard for CLAP plug-ins on the Pioneer DJ TORAIZ SP-16, and what you need to make one. A plug-in
built to the standard runs in every app on the unit that hosts CLAP plug-ins the standard's way, and the same code
built for a desktop loads in desktop CLAP hosts.

## Make a plug-in

Start with **[docs/getting-started.md](docs/getting-started.md)**: copy the template, build it for your desktop and
for the unit, check it, package it, and play it on the unit.

- **[template/](template/README.md)**: a working starter project. One `.clap` with a polyphonic instrument (voices,
  note ids, an envelope, tempo-locked vibrato, encoder pages, a saved state, bundled presets, its own page on the
  screen) and a stereo effect, a CMake helper `sixteen_add_plugin`, the toolchain file for the unit, and a script
  that makes the release ZIP.
- **[toolchain/](toolchain/Dockerfile)**: a Docker recipe for the unit's cross toolchain (GCC for 32-bit ARM against
  glibc 2.13, `qemu-arm`, a glibc check). Written but not yet built.
- **Guides**, each with code from the template:
  - [notes.md](docs/notes.md): notes, voices, note ids, wildcards, chokes, the transport;
  - [parameters.md](docs/parameters.md): parameters, the six encoders, gestures, flush;
  - [screen.md](docs/screen.md): your page on the screen, touch and the big knob, design;
  - [state-and-presets.md](docs/state-and-presets.md): saving, versions of your state, bundled and user presets;
  - [performance.md](docs/performance.md): the audio budget and how to stay inside it;
  - [testing-and-release.md](docs/testing-and-release.md): the checker, the unit build under qemu, the ZIP,
    versioning;
  - [licensing.md](docs/licensing.md): what you may ship, and under which terms.

In short, a plug-in for the unit is a CLAP 1.2 plug-in built for 32-bit ARM (`softfp`, glibc 2.13 or older, static
C++ runtime, `clap_entry` its only export), shipped as one ZIP that unzips into `Plugins/` on the stick. It offers
`clap.audio-ports`, `clap.note-ports` for an instrument, `clap.params` with `clap.remote-controls` pages for the six
encoders, `clap.state`, bundled presets through the preset-discovery factory if it has any, and its own page through
`org.sixteen.screen/2` (and `/1` for hosts that have only version 1) if it draws one.

## The standard

- [SPEC.md](SPEC.md): the standard (a draft): the binary, the shared folders, audio, notes, transport, parameters
  and the encoders, state, presets (the user-preset file format), the plug-in's screen, threads, sleep and BYPASS.
- [include/sixteen/screen.h](include/sixteen/screen.h): `org.sixteen.screen/2`, the plug-in's own picture on the
  page body. Copied unchanged from freesp16's plug-in SDK (`sdk/sp16-clap`), MIT, its copyright notice in
  [licenses/MIT-freesp16-sdk.txt](licenses/MIT-freesp16-sdk.txt).
- [include/sixteen/screen-v1.h](include/sixteen/screen-v1.h): `org.sixteen.screen/1`, the first version, frozen,
  with its C names suffixed `_V1` so it can be included beside `screen.h`. The id and struct layouts are the original
  ones, so plug-ins built with the original header are binary compatible.
- [conformance/](conformance/README.md): the conformance kit. `sixteen-check` checks a plug-in against the standard;
  a strict test plug-in shows whether a host follows it.
- [docs/hosts.md](docs/hosts.md): which host apps support which parts of the standard today.

The standard covers only what a plug-in sees. Each app keeps its own pages, projects and engine.

### For host authors

Implement [SPEC.md](SPEC.md) and keep to the CLAP 1.2 thread rules (section 10, Threads and lifecycle). Then prove it
with the conformance kit in [conformance/](conformance/README.md):

- load `sixteen-conformance.clap` (four strict plug-ins: an instrument with state, presets and both screen versions, a
  parameters-only instrument with a MIDI note port, a stereo and a mono effect) in your host's test suite, drive it
  as a user would, and read `sixteen_conformance_report()`: every rule your host broke, with its SPEC section;
- run `sixteen-check` on the plug-ins you ship or test with, to see what they rely on.

## Changing the standard

Open a pull request with the change, the reason, and the hosts and plug-ins it affects (SPEC.md section 13, Versions
of this standard). Extension ids never change meaning: a changed extension gets a new id.

## Licence

MIT, [LICENSE](LICENSE), including the template and the guides. `include/sixteen/screen.h` keeps its own MIT notice
([licenses/MIT-freesp16-sdk.txt](licenses/MIT-freesp16-sdk.txt)); the CLAP headers in `third_party/clap` keep theirs.
Apps and plug-ins are licensed as their authors choose ([docs/licensing.md](docs/licensing.md)).
