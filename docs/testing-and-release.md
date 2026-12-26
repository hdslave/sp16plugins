# Testing and releasing

How to test a plug-in before it reaches the unit, what to ship, and how to version it.

## The checker on the desktop

The conformance kit's `sp16plugins-check` is a strict host: it loads your `.clap`, plays each plug-in in it the way
SPEC.md says a host does, and prints one line per rule with its SPEC section. It exits with status 0 when nothing
failed. Build it as [conformance/README.md](../conformance/README.md#building) says (it is then
`build/conformance/sp16plugins-check` in your copy of this repository); that README also explains its
[output, options and groups of checks](../conformance/README.md#sp16plugins-check-for-plug-in-authors).

```sh
sp16plugins-check -j 3 build/template-plugins.clap
```

With `-DSP16PLUGINS_CHECK=/path/to/sp16plugins-check` at configure time, `ctest` runs it on the template's build.

Also load your plug-in in a desktop CLAP host now and then: play it, automate it, save and reopen a project. Desktop
hosts show their own controls, not your sp16plugins page.

## The unit build

`sp16plugins-check --elf-only` checks the binary rule of SPEC 1.2 and 1.3 on your desktop, reading the file's own
headers:

```sh
sp16plugins-check --elf-only build-unit/template-plugins.clap
```

### The unit build under qemu

The toolchain image has `qemu-arm`, which runs ARM programs on your desktop. Cross-build the checker with the
template's toolchain file and let it play the unit build itself. From a folder that holds both `sp16plugins` and your
project (`my-synth`):

```sh
docker run --rm -v "$PWD":/work -w /work sp16plugins-toolchain cmake -S sp16plugins -B check-unit -DCMAKE_TOOLCHAIN_FILE=/work/sp16plugins/template/cmake/sp16plugins-unit.cmake
```

```sh
docker run --rm -v "$PWD":/work -w /work sp16plugins-toolchain cmake --build check-unit --target sp16plugins-check
```

```sh
docker run --rm -v "$PWD":/work -w /work sp16plugins-toolchain qemu-arm -L /opt/sp16/sysroot check-unit/conformance/sp16plugins-check --unit -j 3 --timeout 1800 my-synth/build-unit/template-plugins.clap
```

This catches what only the ARM build gets wrong: a different rounding, an uninitialised value that the desktop
happened to zero. It says nothing about speed ([performance.md](performance.md#measuring)).

GitHub CI runs the desktop suites and checks the ARM template, binary format and release ZIP on pushes to `main` and
pull requests. The full ARM conformance suite runs on version tags (`v*`) and manually dispatched CI runs.

### On the unit

Finally, play it on the unit ([getting-started.md](getting-started.md#8-put-it-on-the-stick-and-open-it)): the
worst case for CPU ([every bundled preset at full polyphony](performance.md#isolate-the-plug-in)), every page of
encoders against the order of your screen, your page's touch controls with a finger, fast moves of every continuous
control while notes sound, saving and reopening a project, a user preset, and the plug-in next to the other tracks of
a full project.

## The release ZIP

A release for the unit is one ZIP (SPEC 2.5). The player puts it, unopened, in the folder `updates/` of the stick, and
the launcher installs it at the next start:

```
package.txt                             what this is, and a list of the files for the launcher
template-plugins.clap                   exactly one .clap
LICENSES.txt                            your licence and all notices
template-plugins/...                    runtime data, only if the plug-in needs it
```

With an older launcher the player unpacks the ZIP and drags the `.clap` into the `Plugins/` folder of the stick, with the
data folder if there is one. `package.txt` and `LICENSES.txt` then stay on the computer.

Publish the manual beside the ZIP, as a web page or as `<File>-<version>-docs.zip`, and put the install steps on the
download page.

There is no `Plugins/` folder in the ZIP, on purpose. A player who drags such a folder onto the stick on a Mac and
chooses **Replace** loses every other plug-in in it. The checker still accepts that older form, and the one with a
`docs/` folder, with a warning. Nothing goes in the player's folders for presets, samples and settings ([the stick
layout](../STICK.md)). Use the template:

```sh
./package.sh build-unit/template-plugins.clap release-docs/LICENSES.txt template-plugins-0.1.0-SP-16.zip
```

Name the ZIP `<File>-<version>-SP-16.zip`, after the `.clap` it holds. A plug-in released for several devices then has
one clearly named download for each. Leave the other devices' screens, data and pictures out of this ZIP and out of the
binary: they cost memory on the unit.

A data folder has the file's name, so that the two stay together in the list. The script rejects desktop binaries, path
components the stick cannot store, and ASCII case collisions. Check the finished ZIP against SPEC 2.5 with
`sp16plugins-check --zip template-plugins-0.1.0-SP-16.zip`.

`LICENSES.txt` has your licence and the notices for everything you ship ([licensing guide](licensing.md)). Use
`--data <folder>` for files the plug-in reads or for file-backed factory presets. The script puts that folder's contents
in `<File>/`, using the binary's filename stem, which becomes `Plugins/<File>/` on the stick. The data folder cannot have
a `docs` folder. Keep the runtime paths your plug-in expects when upgrading an existing release.

## Versions

Your plug-in's version is the `version` string of its descriptors; use the same number in the ZIP's name and the
manual. Between versions, keep what projects and presets store:

| Keep | Why |
|---|---|
| plug-in ids | projects find your plug-in by its id (SPEC 1, Format and binary) |
| the `.clap` file's name and folder | projects may also store the path below `Plugins/` as a hint (SPEC 2, Files and folders) |
| parameter ids, and what each value means | projects, automation and `params-v1:` saves store them |
| your state format, or a version byte with an upgrade | projects and user presets store your state ([state-and-presets.md](state-and-presets.md)) |
| bundled preset load keys | hosts may store them |

**Renaming.** If the plug-in's public name has changed, one release may rename the `.clap` to match (SPEC 1.5). The id
stays the same, so hosts still find the plug-in for old projects. The old file does not go away by itself, though: a
stick that holds both has two files with one id. Hosts that compare versions use the newer one (SPEC 2.3); others use
the first they find, which may be the old one. Name the file that is replaced in the release notes and the install text,
and tell the player to delete it. Do not rename again after that.

To change what a parameter's values mean, add a parameter with a new id and drop the old one, or raise your state's
version and convert old values; keep in mind that recorded automation of the old parameter is not converted.

## Before you publish

- [ ] `sp16plugins-check` passes on the desktop build, and under qemu on the unit build with `--unit`.
- [ ] States and user presets saved with your previous release load and sound the same.
- [ ] Played on the unit, in the worst case, next to other tracks.
- [ ] The heaviest bundled preset was measured at full polyphony at 44.1 kHz with 64-frame blocks, and its cost is in
      the release notes.
- [ ] The ZIP holds the binary, `LICENSES.txt` with your licence and every notice, and a folder only for runtime files.
- [ ] The manual is a separate download. The install steps are on the download page.
- [ ] The ZIP is named `<File>-<version>-SP-16.zip` and holds nothing that only another device uses.
- [ ] Ids, file name, parameter ids and preset keys are the same as in your previous release. If the file was renamed to
      match a new public name, the release notes and the install text name the file it replaces.
