# Getting started: from nothing to a plug-in on the SP-16

This guide takes the [template](../template/README.md) from a copy to a plug-in you play on the unit. Each step is a
few commands. The other guides explain the code you will change.

## What you need

- A Mac or a Linux PC with CMake 3.16 or newer and a C++17 compiler (Apple clang, GCC or Clang). Ninja is optional.
- Python 3, for `package.sh`.
- Docker (or another tool that builds and runs Docker images) for the cross toolchain in
  [toolchain/Dockerfile](../toolchain/Dockerfile). CI uses this image for the ARM build and checker. You can also use
  a GCC cross toolchain for `arm-linux-gnueabi` with a glibc 2.13 sysroot (see step 5).
- The conformance kit's checker, `sp16plugins-check`: build the kit in your copy of this repository as
  [conformance/README.md](../conformance/README.md#building) says, and put `build/conformance/sp16plugins-check` on your
  `PATH` (the steps below call it by name).
- For the unit: a USB stick prepared with the boot menu, and a host app on it that hosts CLAP plug-ins. Which host
  supports what today is in [hosts.md](hosts.md). Follow the boot menu's and the host app's own instructions to set
  them up.

## 1. Copy the template

From a copy of this repository, make your project folder and bring the headers with it:

```sh
cp -R sp16plugins/template my-synth
```

```sh
mkdir my-synth/external
```

```sh
cp -R sp16plugins/third_party/clap my-synth/external/clap
```

```sh
cp -R sp16plugins/include my-synth/external/sp16plugins
```

```sh
cp sp16plugins/licenses/MIT-freesp16-sdk.txt my-synth/external/sp16plugins/
```

The template finds the headers in `external/` by itself. Elsewhere, pass `-DCLAP_INCLUDE_DIR=<folder with
clap/clap.h>` and `-DSP16PLUGINS_INCLUDE_DIR=<folder with sixteen/screen.h>`.

## 2. Make it yours

Give the plug-ins your own ids and names before anyone else sees them. An id is a reverse-domain string under a
domain you own, and it never changes once released: projects and presets store it (SPEC 1, Format and binary).

| Where | What to change |
|---|---|
| `src/synth.cpp`, `kSynthDescriptor` | id (`org.example.template-synth`), name, vendor, version, description |
| `src/filter.cpp`, `kFilterDescriptor` | the same for the effect |
| `src/presets.cpp` | the preset provider's id and name, and the presets themselves |
| `CMakeLists.txt` | `project(...)` and the target `template-plugins`, which is the `.clap` file's name |
| `cmake/sp16plugins.cmake` | the macOS bundle id prefix (`org.example.`) |
| `release-docs/` | the licences that ship with your plug-in, and its manual, a separate download |

Choose names of your own for the plug-ins, the presets and everything on screen
([licensing.md](licensing.md#fonts-and-art)).

Need only one plug-in?

- **Only the effect:** take `src/synth.cpp`, `src/synth_screen.cpp`, `src/presets.cpp` and `src/canvas.cpp` out of
  `CMakeLists.txt`; in `src/entry.cpp`, take the synth out of `kPlugins`, its two lines out of `createPlugin` and the
  preset-discovery branch out of `entryFactory`.
- **Only the synth:** take `src/filter.cpp` out of `CMakeLists.txt`; in `src/entry.cpp`, take the effect out of
  `kPlugins` and its two lines out of `createPlugin`.

Then delete the source files you no longer build.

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
sp16plugins-check -j 3 my-synth/build/template-plugins.clap
```

It plays each plug-in the way a sp16plugins host does and prints one line per rule, with the SPEC section. The template
passes with no failures. Run it after every change;
[testing-and-release.md](testing-and-release.md#the-checker-on-the-desktop) says where its output is explained, how
to run it with `ctest` and how to try a desktop CLAP host.

## 4. Build the toolchain once

```sh
docker build -t sp16plugins-toolchain sp16plugins/toolchain
```

This downloads Debian wheezy's C library and the GNU sources and compiles GCC; allow an hour or more. The recipe
checks both the GPG signatures and the pinned SHA-256 sums (`BINUTILS_SHA256`, `GCC_SHA256`) of the GNU sources, and
refuses any other file.

## 5. Build for the unit

Docker must be able to see your project folder. Docker Desktop for Mac shares `/Users`, `/Volumes`, `/private`,
`/tmp` and `/var/folders` by default; Colima shares only your home folder, so a project in `/tmp` shows up empty in
its containers. A project under your home folder works with both. On Linux, add `--user "$(id -u):$(id -g)"` after
`docker run` here and in the other guides, so that the build folders belong to you and not to root.

```sh
docker run --rm -v "$PWD/my-synth":/work -w /work sp16plugins-toolchain cmake -S . -B build-unit -DCMAKE_TOOLCHAIN_FILE=cmake/sp16plugins-unit.cmake
```

```sh
docker run --rm -v "$PWD/my-synth":/work -w /work sp16plugins-toolchain cmake --build build-unit
```

`cmake/sp16plugins-unit.cmake` sets the CPU (ARMv7-A, Cortex-A9, NEON), the float ABI (`softfp`), the glibc 2.13
sysroot and the static C++ runtime (SPEC 1, Format and binary). With a toolchain elsewhere, add
`-DSP16PLUGINS_TOOLCHAIN_DIR=<dir with bin/arm-linux-gnueabi-gcc> -DSP16PLUGINS_SYSROOT=<sysroot>`.

## 6. Check the binary

```sh
sp16plugins-check --elf-only my-synth/build-unit/template-plugins.clap
```

It checks the unit's binary rule on your desktop. To also play the unit build under `qemu-arm`, see
[testing-and-release.md](testing-and-release.md#the-unit-build).

## 7. Package it

```sh
cd my-synth && ./package.sh build-unit/template-plugins.clap release-docs/LICENSES.txt template-plugins-0.1.0-SP-16.zip
```

What the ZIP holds:
[testing-and-release.md](testing-and-release.md#the-release-zip).

## 8. Put it on the stick and open it

1. Put the ZIP, unopened, in the stick's folder `updates/`. DriftOS's launcher installs it at the next start. With
   another boot menu, unzip it on your computer and drag the `.clap` into the stick's `Plugins/` folder (make it if it is
   missing), with the data folder if your plug-in has one. [Host support](hosts.md)
2. Start the host app from the boot menu.
3. Put the instrument on a track and the effect in an effect slot, as the host app's own instructions say.
4. Play. In hosts that support them ([hosts.md](hosts.md)), the six encoders follow the plug-in's remote-controls
   pages and the synth's own page shows on the screen.

## Next

The guides that explain the code you will change are listed in the [README](../README.md#make-a-plug-in).
