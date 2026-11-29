# Getting started: from nothing to a plug-in on the SP-16

This guide takes the [template](../template/README.md) from a copy to a plug-in you play on the unit. Each step is a
few commands. The other guides explain the code you will change.

## What you need

- A Mac or a Linux PC with CMake 3.16 or newer and a C++17 compiler (Apple clang, GCC or Clang). Ninja is optional.
- Python 3, for `package.sh`.
- Docker (or another tool that builds and runs Docker images), for the cross toolchain of
  [toolchain/Dockerfile](../toolchain/Dockerfile). **That recipe has not been built yet**; any GCC cross toolchain
  for `arm-linux-gnueabi` with a glibc 2.13 sysroot works too (step 5 says how to point at it).
- The conformance kit's checker, `sixteen-check` ([conformance/README.md](../conformance/README.md)).
- For the unit: a USB stick prepared with the boot menu, and a host app on it that hosts CLAP plug-ins. Which host
  supports what today is in [hosts.md](hosts.md). Follow the boot menu's and the host app's own instructions to set
  them up.

## 1. Copy the template

From a copy of this repository, make your project folder and bring the headers with it:

```sh
cp -R sixteen-clap/template my-synth
```

```sh
mkdir my-synth/external
```

```sh
cp -R sixteen-clap/third_party/clap my-synth/external/clap
```

```sh
cp -R sixteen-clap/include my-synth/external/sixteen
```

```sh
cp sixteen-clap/licenses/MIT-freesp16-sdk.txt my-synth/external/sixteen/
```

The template finds the headers in `external/` by itself. Elsewhere, pass `-DCLAP_INCLUDE_DIR=<folder with
clap/clap.h>` and `-DSIXTEEN_INCLUDE_DIR=<folder with sixteen/screen.h>`.

## 2. Make it yours

Give the plug-ins your own ids and names before anyone else sees them. An id is a reverse-domain string under a
domain you own, and it never changes once released: projects and presets store it (SPEC 1, Format and binary).

| Where | What to change |
|---|---|
| `src/synth.cpp`, `kSynthDescriptor` | id (`org.example.template-synth`), name, vendor, version, description |
| `src/filter.cpp`, `kFilterDescriptor` | the same for the effect |
| `src/presets.cpp` | the preset provider's id and name, and the presets themselves |
| `CMakeLists.txt` | `project(...)` and the target `template-plugins`, which is the `.clap` file's name |
| `cmake/sixteen.cmake` | the macOS bundle id prefix (`org.example.`) |
| `release-docs/` | the README and the licences that ship with your plug-in |

Names are your own words: no trademarks in plug-in names, preset names or anything on screen.

Need only one plug-in? Delete the other's source file from `CMakeLists.txt` and its two lines from
`src/entry.cpp` (`kPlugins` and `createPlugin`). The synth's preset provider lives in `src/presets.cpp`.

## 3. Build for the desktop and check it

```sh
cmake -S my-synth -B my-synth/build
```

```sh
cmake --build my-synth/build
```

On Linux this makes `build/template-plugins.clap`, one file. On macOS it makes a bundle of the same name (a folder),
as desktop hosts there expect. Check it with the kit's checker:

```sh
sixteen-check -j 3 my-synth/build/template-plugins.clap
```

It plays each plug-in the way a SIXTEEN host does and prints PASS, FAIL, WARN, SKIP or INFO per rule, with the SPEC
section. The template passes with no failures. Run it after every change;
[testing-and-release.md](testing-and-release.md) explains its output. To run it with `ctest`, configure with `-DSIXTEEN_CHECK=/path/to/sixteen-check`.

You can also load the plug-in in any desktop CLAP host. It shows the host's own controls there: the template's page
uses the SIXTEEN screen extension, which desktop hosts do not know.

## 4. Build the toolchain once

```sh
docker build -t sixteen-toolchain sixteen-clap/toolchain
```

This downloads Debian wheezy's C library and the GNU sources and compiles GCC; allow an hour or more.

## 5. Build for the unit

Docker must be able to see your project folder: Docker Desktop and Colima share your home folder by default, so keep
the project under it (a folder in `/tmp` shows up empty inside the container).

```sh
docker run --rm -v "$PWD/my-synth":/work -w /work sixteen-toolchain cmake -S . -B build-unit -DCMAKE_TOOLCHAIN_FILE=cmake/sixteen-unit.cmake
```

```sh
docker run --rm -v "$PWD/my-synth":/work -w /work sixteen-toolchain cmake --build build-unit
```

`cmake/sixteen-unit.cmake` sets the CPU (ARMv7-A, Cortex-A9, NEON), the float ABI (`softfp`), the glibc 2.13
sysroot and the static C++ runtime (SPEC 1, Format and binary). With a toolchain elsewhere, add
`-DSIXTEEN_TOOLCHAIN_DIR=<dir with bin/arm-linux-gnueabi-gcc> -DSIXTEEN_SYSROOT=<sysroot>`.

## 6. Check the binary

```sh
docker run --rm -v "$PWD/my-synth":/work -w /work sixteen-toolchain sixteen-check-glibc build-unit/template-plugins.clap
```

```sh
sixteen-check --elf-only my-synth/build-unit/template-plugins.clap
```

The first lists the libraries and glibc versions the plug-in needs; the second checks the whole binary rule on your
desktop (one exported symbol, ARM, EABI 5, `softfp`, glibc 2.13, allowed libraries). To also play the unit build,
run the checker under `qemu-arm` ([testing-and-release.md](testing-and-release.md#the-unit-build-under-qemu)).

## 7. Package it

```sh
cd my-synth && ./package.sh build-unit/template-plugins.clap release-docs template-plugins-0.1.0.zip
```

The ZIP holds `Plugins/template-plugins.clap` and `Plugins/template-plugins-docs/` and nothing else
(SPEC 2, Files and folders). It refuses a desktop build.

## 8. Put it on the stick and open it

1. Unzip the ZIP at the root of the stick. Plug-ins go in `Plugins/` at the stick's root; hosts look there when the
   boot menu starts them (SPEC 2, Files and folders).
2. Start the host app from the boot menu.
3. An instrument: set a track's **TRACK TYPE** to **PLUGIN**, then **SELECT PLUGIN** and pick it.
   An effect: choose **PLUGIN** in an FX slot.
4. Play. The six encoders follow the plug-in's remote-controls pages; its own page shows if the host supports the
   screen extension (see [hosts.md](hosts.md)).

## Next

- [notes.md](notes.md): notes, voices, note ids, wildcards, chokes, the transport.
- [parameters.md](parameters.md): parameters, the six encoders, gestures, flush.
- [screen.md](screen.md): your own page on the screen.
- [state-and-presets.md](state-and-presets.md): saving, versions of your state, bundled and user presets.
- [performance.md](performance.md): staying inside the unit's audio budget.
- [testing-and-release.md](testing-and-release.md): the checker, the ZIP, versioning.
- [licensing.md](licensing.md): what you may ship under which licence.
