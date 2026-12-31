# sp16plugins

An app-neutral standard for CLAP plug-ins on the Pioneer DJ TORAIZ SP-16, and what you need to make one. A plug-in
built to the standard runs in every app on the unit that hosts CLAP plug-ins the standard's way, and the same code
built for a desktop loads in desktop CLAP hosts.

## Make a plug-in

Start with **[docs/getting-started.md](docs/getting-started.md)**: copy the template, build it for your desktop and
for the unit, check it, package it, and play it on the unit.

- **[template/](template/README.md)**: a working starter project. One `.clap` with a polyphonic instrument (voices,
  note ids, an envelope, tempo-locked vibrato, encoder pages, a saved state, bundled presets, its own page on the
  screen) and a stereo effect, a CMake helper `sp16plugins_add_plugin`, the toolchain file for the unit, and a script
  that makes the release ZIP.
- **[toolchain/](toolchain/Dockerfile)**: a Docker recipe for the unit's cross toolchain (GCC for 32-bit ARM against
  glibc 2.13, and `qemu-arm`).
- **Guides**, each with code from the template:
  - [notes.md](docs/notes.md): notes, voices, note ids, wildcards, chokes, drum pads, track transpose, the transport;
  - [parameters.md](docs/parameters.md): parameters, the six encoders, gestures, flush;
  - [screen.md](docs/screen.md): your page on the screen, touch and the big knob, design;
  - [state-and-presets.md](docs/state-and-presets.md): saving, versions of your state, bundled and user presets;
  - [performance.md](docs/performance.md): the audio budget and how to stay inside it;
  - [testing-and-release.md](docs/testing-and-release.md): the checker, the unit build under qemu, the ZIP,
    versioning;
  - [licensing.md](docs/licensing.md): what you may ship, and under which terms.

In short, a plug-in for the unit is a CLAP 1.2 plug-in built for 32-bit ARM (`softfp`, glibc 2.13 or older, static C++
runtime, `clap_entry` its only export), shipped as one ZIP whose contents are dragged into the stick's `Plugins/`
folder: the binary, and one folder with its runtime data and documentation. It offers `clap.audio-ports`,
`clap.note-ports` for an instrument, `clap.params` with `clap.remote-controls` pages for the six encoders, `clap.state`,
bundled presets through the preset-discovery factory if it has any, and its own page through `org.sixteen.screen/2` (and
`/1` for hosts that have only version 1) if it draws one.

## The standard

- [STICK.md](STICK.md): the stick layout (a draft): one place each for programs, projects, samples, plug-ins, presets,
  settings and boot files, shared by every app and the unit's own software, and release ZIPs that never replace the
  player's files.
- [SPEC.md](SPEC.md): the standard (a draft): the binary, the shared folders, audio, notes, transport, parameters
  and the encoders, state, presets (the user-preset file format), the plug-in's screen, threads, sleep, BYPASS,
  versions of the standard, and the host extensions a plug-in may rely on.
- [include/sixteen/audio-input.h](include/sixteen/audio-input.h) lets an instrument receive a live main
  input and CLAP or MIDI notes together. See [the routing example](docs/notes.md#live-audio-and-notes).
- [include/sixteen/track-input.h](include/sixteen/track-input.h) lets a plug-in listen to other tracks, on inputs
  beside its main one. See [the example](docs/notes.md#the-sound-of-other-tracks).
- [include/sixteen/transpose.h](include/sixteen/transpose.h) passes the host's track transpose to an instrument whose
  keys pick a chord, a step or a sound, or that plays a sequence of its own. See
  [the example](docs/notes.md#track-transpose).
- [include/sixteen/sample-menu.h](include/sixteen/sample-menu.h) opens the host's own sample menu for a plug-in that
  plays the player's files. See [the example](docs/state-and-presets.md#let-the-host-choose-the-file).
- [include/sixteen/steps.h](include/sixteen/steps.h) lets a plug-in's page show and edit the steps of the host's own
  sequencer that play it. See [the example](docs/notes.md#the-hosts-steps-on-your-page).
- [include/sixteen/screen.h](include/sixteen/screen.h): `org.sixteen.screen/2`, the plug-in's own picture on the
  page body. Copied unchanged from freesp16's plug-in SDK (`sdk/sp16-clap`), MIT, its copyright notice in
  [licenses/MIT-freesp16-sdk.txt](licenses/MIT-freesp16-sdk.txt). The "v2 plan (§10.2)" its comment names is
  freesp16's own plan, not a section of SPEC.md.
- [include/sixteen/screen-v1.h](include/sixteen/screen-v1.h): `org.sixteen.screen/1`, the first version, frozen,
  with its C names suffixed `_V1` so it can be included beside `screen.h`. The id and struct layouts are the original
  ones, so plug-ins built with the original header are binary compatible.
- The screen extension keeps the names it was published with: the ids `org.sixteen.screen/1` and `/2`, the C names
  `sixteen_*` and the include path `<sixteen/screen.h>`, which hosts and released plug-ins already use.
- [conformance/](conformance/README.md): the conformance kit. `sp16plugins-check` checks a plug-in against the standard;
  a strict test plug-in shows whether a host follows it.
- [docs/hosts.md](docs/hosts.md): which host apps support which parts of the standard today.

The plug-in standard covers only what a plug-in sees, and the stick layout only where files go. Each app keeps its own
pages, project format and engine.

### For host authors

Implement [SPEC.md](SPEC.md) and keep to the CLAP 1.2 thread rules (section 10, Threads and lifecycle). Then prove it
with the conformance kit in [conformance/](conformance/README.md):

- load `sp16plugins-conformance.clap` ([its four strict
  plug-ins](conformance/README.md#the-conformance-plug-in-for-host-authors)) in your host's test suite, drive it as a
  user would, and read `sp16plugins_conformance_report()`: every rule your host broke, with its SPEC section;
- run `sp16plugins-check` on the plug-ins you ship or test with, to see what they rely on.

## Changing the standard

By pull request, as [SPEC.md section 13](SPEC.md#13-versions-of-this-standard) says.

## Licence

MIT, [LICENSE](LICENSE), including the template and the guides. `include/sixteen/screen.h` keeps its own MIT notice
([licenses/MIT-freesp16-sdk.txt](licenses/MIT-freesp16-sdk.txt)); the CLAP headers in `third_party/clap` keep theirs.
Apps and plug-ins are licensed as their authors choose ([docs/licensing.md](docs/licensing.md)).
