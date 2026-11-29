# Plug-in template

A starter project for a SIXTEEN CLAP plug-in: one `.clap` file with two plug-ins that follow the standard (`SPEC.md`
in the sixteen-clap repository). Copy it to begin your own; `docs/getting-started.md` in the sixteen-clap repository
walks through every step.

- **Template Synth** (`org.example.template-synth`), an instrument: eight voices, note ids and wildcards, an envelope
  timed in frames, vibrato in time with the host's tempo, two encoder pages, a saved state with a version byte, two
  bundled presets, and its own page on the screen (`org.sixteen.screen/2` with dirty rectangles and touch, and `/1`
  for older hosts).
- **Template Filter** (`org.example.template-filter`), a stereo effect: a resonant filter, mix and gain, one encoder
  page, a saved state. It has no page of its own, so hosts show its parameters.

Both sleep when there is nothing to do and keep the audio thread free of allocation, locks and file access.

| File | What it shows |
|---|---|
| `src/entry.cpp` | `clap_entry`, the plug-in factory, the preset-discovery factory |
| `src/plugin_base.h`, `.cpp` | parameters, the encoder pages, audio ports, the saved state, edits from the screen, timing events by frame |
| `src/synth.cpp` | voices, notes, the envelope, the transport, note ports, preset loading, sleep |
| `src/synth_screen.cpp` | the page: panels, dirty rectangles, touch, the big knob, both screen versions |
| `src/presets.cpp` | the bundled presets and their discovery |
| `src/filter.cpp` | the effect |
| `src/dsp.h`, `src/units.h` | the filter, parameter glides, value curves and their text |
| `src/canvas.h`, `.cpp` | drawing and the template's own 5 x 7 font |
| `cmake/sixteen.cmake` | `sixteen_add_plugin(<target> <sources>)` |
| `cmake/sixteen-unit.cmake` | the toolchain file for the unit |
| `package.sh`, `release-docs/` | the release ZIP and what goes in its docs folder |

```sh
cmake -S . -B build && cmake --build build
```

```sh
cmake -S . -B build-unit -DCMAKE_TOOLCHAIN_FILE=cmake/sixteen-unit.cmake && cmake --build build-unit
```

```sh
./package.sh build-unit/template-plugins.clap release-docs template-plugins-0.1.0.zip
```

The unit build runs with the cross toolchain of `toolchain/` in the sixteen-clap repository. A copy of the template
finds the CLAP and SIXTEEN headers in `external/` (getting-started step 1). Inside the sixteen-clap repository it
reads `../third_party` and `../include` instead, so a Docker build there must mount the repository root and work in
`template/` (`-v <repository>:/work -w /work/template`), not mount `template/` alone.

MIT, like the rest of the sixteen-clap repository (see `docs/licensing.md` there).
