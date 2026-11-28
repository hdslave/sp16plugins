# Testing and releasing

How to test a plug-in before it reaches the unit, what to ship, and how to version it.

## The checker on the desktop

The conformance kit's `sixteen-check` ([conformance/README.md](../conformance/README.md)) is a strict host. It loads
your `.clap`, plays each plug-in in it the way SPEC.md says a host does, and reports per rule:

| Status | Meaning |
|---|---|
| PASS | the rule holds |
| FAIL | the rule is broken; hosts may misbehave with your plug-in |
| WARN | allowed, but likely a mistake, or not judged (the reason is given) |
| SKIP | does not apply (an effect has no notes) |
| INFO | a fact worth knowing (how long a note's release takes, how often it slept) |

Each line names its SPEC section. It exits with status 0 when nothing failed.

```sh
sixteen-check -j 3 build/template-plugins.clap
```

| Option | Use |
|---|---|
| `-j N` | run N groups of checks at once |
| `--only notes,state` | only these groups: `basics blocks notes transport state presets screen sleep` |
| `--plugin ID` | only one plug-in of the file |
| `--quiet` | only FAIL and WARN lines |
| `--verbose` | also print what your plug-in logs |
| `--unit` | also check the binary for the unit (below) |
| `--elf-only` | only the binary checks, for a file the checker cannot load (a unit build on a desktop) |

Each group runs in its own process, so a crash or a hang fails that group and the others still run. Some checks it
makes, and the guide that explains them:

- the same output for blocks of 64, 37, 1 and random sizes ([notes.md](notes.md#every-event-at-its-own-frame));
- releases by note id and by key, two notes of one key, all-notes-off and the wildcard choke ([notes.md](notes.md));
- parameters, remote-controls pages, a host that offers no extensions ([parameters.md](parameters.md));
- a state loaded into a fresh instance sounds the same; bundled presets load ([state-and-presets.md](state-and-presets.md));
- dirty rectangles and pixels on the screen ([screen.md](screen.md));
- sleeping changes nothing you can hear ([performance.md](performance.md)).

With `-DSIXTEEN_CHECK=/path/to/sixteen-check` at configure time, `ctest` runs it on the template's build.

Also load your plug-in in a desktop CLAP host now and then: play it, automate it, save and reopen a project. Desktop
hosts show their own controls, not your SIXTEEN page.

## The unit build

`sixteen-check-glibc` (in the toolchain image) lists what the binary needs from the unit and fails on a library or a
glibc version the unit lacks:

```sh
docker run --rm -v "$PWD":/work -w /work sixteen-toolchain sixteen-check-glibc build-unit/template-plugins.clap
```

`sixteen-check --elf-only` reads the whole binary rule on your desktop: one exported symbol (`clap_entry`), 32-bit
ARM, EABI version 5, the soft-float calling convention, no glibc symbol newer than 2.13, only the allowed libraries
(SPEC 1, Format and binary).

```sh
sixteen-check --elf-only build-unit/template-plugins.clap
```

### The unit build under qemu

The toolchain image has `qemu-arm`, which runs ARM programs on your desktop. Cross-build the checker with the same
toolchain file and let it play the unit build itself. From a folder that holds both `sixteen-clap` and your project
(`my-synth`):

```sh
docker run --rm -v "$PWD":/work -w /work sixteen-toolchain cmake -S sixteen-clap -B check-unit -DCMAKE_TOOLCHAIN_FILE=/work/my-synth/cmake/sixteen-unit.cmake -DCMAKE_EXE_LINKER_FLAGS="-static-libstdc++ -static-libgcc"
```

```sh
docker run --rm -v "$PWD":/work -w /work sixteen-toolchain cmake --build check-unit --target sixteen-check
```

```sh
docker run --rm -v "$PWD":/work -w /work sixteen-toolchain qemu-arm -L /opt/sp16/sysroot check-unit/conformance/sixteen-check --unit -j 3 my-synth/build-unit/template-plugins.clap
```

This catches what only the ARM build gets wrong: a different rounding, an uninitialised value that the desktop
happened to zero. It does not measure speed: qemu emulates the instructions, not the unit's timing.

### On the unit

Finally, play it on the unit ([getting-started.md](getting-started.md#8-put-it-on-the-stick-and-open-it)): the
worst case for CPU, every page of encoders, your page's touch controls, saving and reopening a project, a user preset,
and the plug-in next to the other tracks of a full project.

## The release ZIP

A release for the unit is one ZIP that unzips at the root of the stick (SPEC 2, Files and folders):

```
Plugins/template-plugins.clap          the plug-in: exactly one .clap
Plugins/template-plugins-docs/         everything else: readme, licences, data
```

Nothing else, anywhere: no other folders, and never anything in `Presets/`, which holds the user's presets. The
`.clap` may instead sit in a folder of its own (`Plugins/<Folder>/<File>.clap`), with its other files beside it in
that folder. `template/package.sh` makes the first layout and refuses a desktop build:

```sh
./package.sh build-unit/template-plugins.clap release-docs template-plugins-0.1.0.zip
```

Put in the docs folder: a README (what the plug-in does, its version, how to install and remove it), your licence
and the notices of everything you ship ([licensing.md](licensing.md)), and any data files the plug-in reads.

## Versions

Your plug-in's version is the `version` string of its descriptors; use the same number in the ZIP's name and the
README. Between versions, keep what projects and presets store:

| Keep | Why |
|---|---|
| plug-in ids | projects find your plug-in by its id (SPEC 1, Format and binary) |
| the `.clap` file's name and folder | projects may also store the path below `Plugins/` as a hint (SPEC 2, Files and folders) |
| parameter ids, and what each value means | projects, automation and `params-v1:` saves store them |
| your state format, or a version byte with an upgrade | projects and user presets store your state ([state-and-presets.md](state-and-presets.md)) |
| bundled preset load keys | hosts may store them |

To change what a parameter's values mean, add a parameter with a new id and drop the old one, or raise your state's
version and convert old values; keep in mind that recorded automation of the old parameter is not converted.

## Before you publish

- [ ] `sixteen-check` passes on the desktop build, and under qemu on the unit build with `--unit`.
- [ ] `sixteen-check-glibc` passes on the unit build.
- [ ] States and user presets saved with your previous release load and sound the same.
- [ ] Played on the unit, in the worst case, next to other tracks.
- [ ] The ZIP holds only `Plugins/` entries; the docs folder has the README, your licence and every notice.
- [ ] Ids, file name, parameter ids and preset keys are the same as in your previous release.
