# The SP-16 stick layout, version 0.1 (draft)

Where programs, projects, samples, plug-ins, presets, settings and boot files go on a USB stick for the Pioneer DJ
TORAIZ SP-16, so that several programs can share one stick with the unit's own software. It has four aims:

- every kind of file has one place;
- the top of the stick stays short enough to read at a glance;
- a program finds what it can use there, whichever program or computer put it there;
- **installing or updating a program never removes a file the player made**, even on a Mac, where Finder's **Replace**
  deletes the old folder with everything in it before it copies the new one.

It is the companion of the plug-in standard, [SPEC.md](SPEC.md), whose section 2 covers the plug-in folders in detail.
It has its own version, so that a program without plug-ins can follow it too. MUST, MUST NOT, SHOULD and MAY are used as
in RFC 2119. "Launcher" is what `autoexec.bin` starts: it shows the menu, and it puts new programs and plug-ins in their
places. "Program" is an app that it starts, `<id>` is the program's id (4), and `<shared>` is the root of the stick.

**In short, for the player:** put every download, unopened, in `updates/`. The launcher installs it at the next start.
Your own projects, samples, plug-ins, presets and settings are never in a download. Some launchers do not install from
`updates/` yet (10): with those, follow the steps that the download's page gives.

## 1. The places

```
autoexec.bin              the launcher
bootmenu.conf             the player's choices for it, if any
bootmenu.*, k612.boots    small files that launchers leave for themselves and for each other (3.13)

apps/                     every program, each in a folder of its own
  <id>/                   the program and what comes with it. An update replaces this folder
data/                     what the programs keep: settings, recovery copies. No update touches it
  <id>/                   one folder for each program
  presets/                the player's presets, for every program (presets/Plugins/ for plug-ins)
kernel/                   a Linux kernel that several programs share, if any
Plugins/                  all plug-ins, for every program
updates/                  new versions, plug-ins and sample packs go here
PIONEER DJ SAMPLER/       the player's work: Projects, Samples, Scenes, RenderedAudio, MIDI
```

`PIONEER DJ SAMPLER/` is the folder that the unit's own software makes and reads. The programs share it, so that the
player's work is in one place whichever program made it.

| Place | Whose | Who writes there | In a release ZIP |
|---|---|---|---|
| `autoexec.bin` | the launcher | whoever sets up the stick; the launcher, for itself only (3.5) | yes |
| `apps/<id>/` | the program | the launcher, or a player who copies a program there. The program itself only reads it | as `app/` |
| `data/<id>/`, `<id>.conf` | the player: settings, recovery copies, tables of the program's own | that program. The launcher keeps its own files in `data/bootmenu/` | **never** |
| `data/presets/` | the player | a program when the player saves a preset | **never** |
| `kernel/` | the launcher | the launcher | as `kernel/`, all of it or none (2.6) |
| `Plugins/` | the player | the player; the launcher, as 7.2 allows | as `plugins/` |
| `updates/` | the player | the player; the launcher takes away what it installed | **never** |
| `bootmenu.conf` | the player | the player, by hand or in the launcher's settings | **never** |
| `bootmenu.last`, `.log`, `.next`, `.stay`, `.version`, `k612.boots` | the launcher | launchers and Linux 6.12. A program writes `bootmenu.next` only (3.13) | **never** |
| `PIONEER DJ SAMPLER/`, older `TORAIZ/` | the unit's own software, and the player | that software; a program when the player saves, records, renders or imports; the launcher, for a sample pack that the player agreed to (6.4) | **never** |
| `PluginDocs/` | documents of older plug-in releases (SPEC 2.7) | nobody any more; the launcher deletes old manuals (8.4) | **never** |
| any other folder | the player | the player | **never** |

A program MAY create an empty shared folder that is missing. It MUST NOT delete, rename or move a file it did not make
unless the player asks for exactly that, or it is the launcher clearing old manuals (8.4).

**Keep it short.** The player sees the top of the stick each time they plug it into a computer.

1. A program adds no name of its own there, apart from an `<id>.conf` that the player makes. Everything it ships is in
   `apps/<id>/`, and everything it saves for itself in `data/<id>/`.
2. A program leaves no loose files there. Logs, caches, crash reports and recovery copies go in `data/<id>/`, exports in
   the folder for their kind.
3. A program creates a folder when it has something to put in it.
4. A program does not create a second copy of a shared folder in its `data/<id>/`, even an empty one: the player cannot
   tell which of two `Projects/` is the right one. Where an older version used one, it keeps being read (8.1).
5. `data/` is beside `apps/` and not in it, because an update replaces a program's whole folder.
6. No release puts manuals on the stick. They are a download of their own.

**Nobody drags anything into `PIONEER DJ SAMPLER/`.** No release holds a folder of that name, and no instruction sends
the player into it on a computer: one **Replace** there deletes every project. Samples from a computer go through
`updates/` (6.4).

## 2. Release ZIPs

One ZIP sets up a new stick and updates one in use. DriftOS's [page on the release
ZIP](https://github.com/hdslave/DriftOS/blob/main/docs/release-zip.md) has every line of `package.txt`, an example and a
script that writes it.

```
package.txt               what this is, its version, and a list of its files
autoexec.bin              the launcher. Optional
app/                      goes to apps/<id>/, with the licences of everything in the ZIP in app/LICENSES.txt
kernel/                   Linux 6.12, if the program needs it. Goes to kernel/. Optional
plugins/                  bundled plug-ins, only .clap files. Go to Plugins/. Optional
```

A ZIP with several programs has `apps/<id>/` for each of them instead of `app/`.

1. **A new, empty stick:** the player unpacks the ZIP on the computer and drags what is in it to the root of the stick.
   The launcher sorts it into the places of section 1 at the first start.
2. **A stick in use:** the player puts the ZIP, unopened, in `updates/`. Install instructions MUST NOT ask for a ZIP to
   be unpacked onto a stick in use: `plugins/` in the ZIP and `Plugins/` on the stick are one name on FAT32, and Replace
   deletes the player's plug-ins.
3. `package.txt` MUST list every other file with its size and SHA-256, so that the launcher can tell a whole copy from a
   damaged one. A program that brings plug-ins SHOULD also list the ones its earlier releases brought (`old` lines).
   Without those the launcher has to take a plug-in from an earlier release for the player's own.
4. A ZIP MUST NOT hold `data/`, `updates/` or `PIONEER DJ SAMPLER/`, a path that leaves its folder, or a link.
5. Texts at the top of the ZIP are for the computer and are not installed. A program's manuals are a ZIP of their own.
6. A plug-in's release ZIP follows SPEC 2.5. A sample pack has `package.txt` and `samples/`. The kernel that
   programs share can be a ZIP of its own too. Its files are one set: the image and the module that starts it, each with
   its `.sha256`. A ZIP brings all of them or none, and a launcher installs them only when both sums fit.
7. A program MUST start when files it comes with are missing, and MUST NOT treat that as a reason to reset settings or
   projects. A program that lets the player edit a shipped file saves the edited copy in `data/<id>/`.
8. A release SHOULD be checked against this section by a script before it is published. Install instructions SHOULD ask
   for a backup first and for the stick to be ejected. No layout protects a player from formatting the wrong drive, or
   from a stick that fails.

## 3. The launcher

1. A launcher MUST list every program on the stick, not only its own: the folders in `apps/`, and program files that
   older releases left at the root or directly in `apps/`. It MUST offer the unit's own software too. A program that it
   cannot start, such as one that needs another kernel, is listed with the reason.
2. **Updates.** Before the menu, a launcher installs what is in `updates/`, and a release that was unpacked at the root
   of a new stick:
   - it checks the whole ZIP first. When something is missing or differs, nothing on the stick changes, the ZIP stays
     and the menu says why;
   - it unpacks beside the old version and swaps by renaming. A stick that is pulled at any moment has the old version
     or the new one at the next start, never none. The ZIP is deleted last;
   - it replaces `apps/<id>/` as a whole. Files that the player added or changed there are not lost: they move along, or
     stay with what was replaced when the new version has that file too;
   - it keeps what it replaced until the next update;
   - it installs nothing on a stick with an error, which Linux makes read-only by itself, and says so. A stick that a
     program made read-only, so that it could be pulled out, is not one of these;
   - it never writes in `data/<id>/`, and takes a folder that a computer made of the ZIP like the ZIP itself.
3. **Any launcher installs any program.** The ZIP of one program works on a stick with another program's launcher.
4. **`app.ini`** in `apps/<id>/` has `key=value` lines, such as `name`, `description`, `exe` and `data`. A launcher
   ignores keys that it does not know. The notes of [DriftOS's
   launcher](https://github.com/PimpMySP16/sp16-bootloader#a-program-for-this-launcher) and the boot contract (3.11)
   explain them. For a program that every launcher can start:
   - it SHOULD have the file, with `name`, `version` and `exe`. On Linux 6.12 nothing starts without `name`, `exe` and
     `kernel=6.12`, and the shared start menu shows `version` when it offers an update;
   - `exe` is a path inside the program's folder, of letters, digits and `. _ - + /`, without `..`;
   - no value is longer than 255 bytes. A launcher leaves out the whole program otherwise, and does not cut the value.
5. **The player keeps their launcher.** `launcher=<name> <number>` in `package.txt` says whose `autoexec.bin` a ZIP
   brings. A launcher replaces itself only with one of the same name and the same or a higher number.
6. **Every program has a start screen of its own**, from its folder `apps/<id>/`: an `animation.gif`, or the picture that
   `splash=` in its `app.ini` names, else `splash.bmp` or `splash.png`, each of at most 800 x 480 pixels. Without one, or
   when it cannot be read, a launcher shows the program's icon and name. Two builds of one program can so be told apart
   while they start. A loading bar shows only what was measured.
   - The shared start menu draws only what `splash=` names, and only at exactly 800 x 480 pixels: a PNG, or an
     uncompressed BMP of 24 or 32 bits.
   - Linux 6.12 shows the same file again until the program draws, and reads only the BMP.
   - So one file works everywhere: a `splash.bmp` of 800 x 480 pixels, 24 bits, uncompressed, with `splash=splash.bmp`.
     A program with `kernel=6.12` SHOULD use that. For the unit's own Linux a PNG of that size does too, and an
     `animation.gif` can be beside either.
7. A launcher MUST work without `bootmenu.conf`. A release MUST NOT ship one, because it would change which program the
   player starts by default.
8. The launcher tells a program where the stick is in `BOOTMENU_STICK`, or, for a program that was started from the
   internal storage, where its folder there is (3.12). A program on the unit uses that folder as `<shared>` when it is
   set and not empty, else `/root/data`. `HOME` is the program's data folder. On the unit's own Linux `/root/data` is
   that folder too. On Linux 6.12 there is only `HOME`.
9. **The menu comes first**, with the stick in at power-on as well as when it is plugged in later. A launcher MAY start
   the last program, or one that the player chose, after a countdown that any control stops. When the stick is pulled
   the unit's own software runs again, once. Neither a launcher nor a program ever writes to the unit's system memory
   (its NAND) or to a raw drive. On the internal storage a launcher writes files only, and only as 3.12 allows.
10. **POWER always switches the unit off**, as with its own software: in the menu, during an update, and in every
    program, also in one that hangs or crashes. Nothing refuses and nothing asks. The picture, the lamps and the sound
    stay as they are until the power goes. A write that fails is logged. Only POWER switched back on in time keeps the
    unit on.
    - A program saves, creates the file that `BOOTMENU_STANDBY_READY` names, and exits with status 76. The file means
      that the power may be cut, not that everything was saved, so a program keeps recovery copies while it runs.
    - The launcher then ends what still uses the stick, writes everything out, unmounts the stick, looks at the switch
      again and asks the panel to cut the power. When a step fails it goes on with the next one.
    - When a program has ended in any other way, the launcher reads the switch itself.
    - The file is empty, unless the launcher has said that it takes more. The shared start menu takes an empty one only.
    - Without `BOOTMENU_STANDBY_READY` nobody switches the unit off for the program: with an older launcher, and on
      Linux 6.12. There the program does it all itself: it saves, closes its files, writes everything out, unmounts the
      drives or makes them read-only, mutes the outputs, and only then asks the panel.
11. **Linux 6.12.** A program with `kernel=6.12` in its `app.ini` runs on a Linux of its own, which the launcher loads
    from the stick into RAM. Launcher and program follow EMBER16's [boot
    contract](https://github.com/spember16/ember16/blob/main/boot/BOOT-CONTRACT.md) for that. A launcher that cannot do it
    lists the program and says so (3.1). Two builds of one program, for the unit's own Linux and for 6.12, are two
    programs with an id each. They MAY share settings: `data=data/<id of the other>`. What differs for the program, as
    newkernel's start-up has it (commit `52a0e55`):
    - `BOOTMENU_KERNEL` is `6.12`, and the program runs from its folder. `run_from`, `preload`, `conf` and `prefix` do
      nothing there. `args`, `env` and `data` work as always.
    - Nothing of the unit's own system is there. The program brings its C library and every other library it needs. One
      that loads plug-ins is a soft-float build (SPEC 1.6).
    - When it ends, the unit restarts, and the start menu comes back. Into `/run/sp16-next` it MAY write one line first:
      `menu`, or the id of the program to start next.
    - A program that is still running after 10 seconds counts as well started. After three automatic starts in a row
      that did not get so far, the menu waits for the player. A program does not touch that count, `k612.boots`.
12. **The internal storage.** A launcher MAY put itself and a program on the unit's internal storage, when the player
    chooses that on the screen. The place is `/mnt/emmc/sp16boot/`, with `apps/`, `data/` and `kernel/` as on a stick.
    - Only `apps/<id>/` and `kernel/` are copied. The player's settings, presets, plug-ins and projects stay where they
      are, so a program that was just installed there starts with none of them.
    - `BOOTMENU_STICK` names that folder then. A program MUST NOT take it for a stick, and MUST start without
      `Plugins/`.
    - A program there saves the player's work on the stick. When the player chooses the internal storage for it, it goes
      to `PIONEER DJ SAMPLER/` in that folder, `/mnt/emmc/sp16boot/`. A program SHOULD let the player choose, and SHOULD
      NOT change to the other place without saying so.
    - The unit's own software has its work in `PIONEER DJ SAMPLER/` at the top of the internal storage (`/mnt/emmc/` on
      the unit's own Linux). A program SHOULD offer to open what is there, and MUST NOT save there.
    - A host there SHOULD also search `Plugins/` on a stick that is in, as one of its further folders (SPEC 2.3).
13. **Between launchers.** There are several, and one stick meets more than one of them.
    - Only one runs at a time. A launcher that finds another one's session running, by the number of its process in
      `/tmp/bootmenu/runner.pid`, leaves that session alone.
    - `bootmenu.last` is what was started last, as `<id>@<source>`.
    - `bootmenu.next` is one line, `menu` or an id. It is for the next time that a launcher starts, not for the next
      time that its menu shows. The launcher reads it once and deletes it. A program MAY write it before it ends.
    - `bootmenu.version` is the number of the shared start menu's `autoexec.bin`. That menu goes by it when it copies
      the `autoexec.bin` of a stick into the unit. So whoever puts another launcher's `autoexec.bin` on a stick deletes
      it.
    - **SHIFT + BACK, held for 2 seconds, SHOULD go back to the menu** in every program. A program that ends on purpose
      ends with status 0. Any other status within 10 seconds of the start can count as a crash, and after three in a row
      a launcher MAY start the unit's own software instead.

## 4. Names

1. An `<id>` is 1 to 32 characters from `a-z`, `0-9`, `_` and `-`. It is not `bootmenu` or `presets`. It never changes
   between versions.
2. The stick is FAT32. Names that differ only in ASCII case are one name there, and two names on a Linux computer:
   write the shared folders exactly as above, and find them whatever their case.
3. A file name MUST NOT contain `\ / : * ? " < > |` or control characters, or end in a space or a full stop.
4. Programs ignore files and folders whose name starts with a full stop, and `__MACOSX`. macOS writes a
   `._<name>` file beside each file it copies to FAT32: it has the same ending as the real file and is not one.

## 5. Projects

1. `PIONEER DJ SAMPLER/Projects/` holds the projects of different programs side by side, told apart by their ending. In
   that folder an ending belongs to one program, the one the table below names. A program with a new format chooses a
   new ending and adds it to the table. A program whose files share an ending with the owner, but not the exact meaning
   of every field, keeps them in `data/<id>/`, where the folder says whose they are.
2. A program lists the formats it can open and leaves the rest alone. It MUST NOT list another program's project as
   broken or empty, and MUST NOT overwrite, rename or delete it as part of saving or cleaning up its own.
3. A program that opens another program's project imports it: it saves the result as a new project in its own format,
   and the original stays as it was.
4. A project says which program and which version of the format wrote it. A program that meets a newer version of its
   format MUST NOT save over that project. It opens it to look at or to save as a copy, or says why it cannot open it.
5. A project names the samples it uses by a path relative to `<shared>`, or holds copies of them. A missing sample is
   reported and does not stop the project from opening.
6. Saving is all or nothing: write the new version beside the old one, flush it, then swap the two.

| Format | Saved by | Place | Opened by |
|---|---|---|---|
| `<name>.sixteen/` (a folder) | DriftOS | `PIONEER DJ SAMPLER/Projects/`. Up to 0.0.7 `Projects/` at the root | DriftOS |
| `<name>.sixteen/` with other field meanings | freesp16, LiveSP16 | their own data folders, and freesp16's `freesp16-projects/` | the program that saved it. DriftOS imports it from there. Copied by hand into a `Projects/` it would be read as DriftOS's, with some settings wrong |
| `.prj`, `.tpkg` | the unit's own software and EMBER16; DriftOS exports `.tpkg` there | `PIONEER DJ SAMPLER/Projects/` | the unit's own software and EMBER16; DriftOS imports them |
| `.scn` | the unit's own software and EMBER16 | `PIONEER DJ SAMPLER/Scenes/` | both |

An import keeps what both programs have. It does not promise that the project sounds the same.

## 6. Samples

1. `PIONEER DJ SAMPLER/Samples/` holds the player's audio files, in any subfolders. It is the only folder that the
   unit's own software browses, so a sample there is there for every program. Recordings go in a subfolder of it.
2. Renders go in `PIONEER DJ SAMPLER/RenderedAudio/<project>/`, MIDI files in `PIONEER DJ SAMPLER/MIDI/`.
3. A program never replaces an audio file: a name that is taken gets a number.
4. **From a computer:** the player puts a folder or a ZIP of sounds in `updates/`. The launcher asks on the screen, and
   after a yes adds it as `PIONEER DJ SAMPLER/Samples/<name>/`. It never does so without asking.

## 7. Plug-ins and presets

1. `Plugins/` holds every plug-in, the player's and those that came with a program. A program loads plug-ins from there
   and not from its own folder (SPEC 2.1), so each program on the stick has the same ones, once.
2. The launcher moves the plug-ins of a program's ZIP to `Plugins/`. It goes by content, never by name or version alone:
   - it replaces a file only when an earlier release of that program brought it, and keeps the old one until the next
     update (SPEC 2.9). Any other file or folder with the plug-in's name is the player's: it stays, and the bundled one
     is left out. A copy that was cut off (SPEC 2.9) is replaced too;
   - a bundled plug-in that the player deleted stays away after an update;
   - a plug-in's own ZIP replaces the plug-in, because the player asked for exactly that.
3. The player's plug-in presets go in `data/presets/Plugins/` (SPEC 8.3), shared by every host.

## 8. Older sticks

1. A program keeps finding projects, samples, presets and settings where its older versions saved them. It MUST NOT
   move or delete them on its own.
2. Settings are the exception: a launcher or program MAY move its own `<id>-data/<id>/` to `data/<id>/` once, by
   renaming. It leaves another program's `<id>-data/` alone while a launcher or release of that program still looks for
   it there. To a launcher, `data/<id>/` and `<id>-data/` are two names for one place, whichever of them a program's
   `app.ini` has: it uses the older folder for as long as that holds more than logs. So settings never seem to be gone,
   and two builds of a program find the same ones.
3. Releases before this layout put the program at the root, as one file named `<id>`. The launcher MAY delete that file
   once the new version is whole, when the app-info notes in both name the same program. The name alone is not enough.
4. A launcher SHOULD delete the manuals that older releases put on the stick, and only files that are the same as a
   released one (SPEC 2.9).
5. Install instructions MAY list what an older release left behind that the player can delete by hand. They name each
   file or folder and say what to keep.

## 9. Desktop builds

A desktop build has no stick root. It chooses its own `<shared>` folder, uses the same folder names inside it, and MAY
let the player point it at a stick or at a copy of one. Paths inside projects are relative to `<shared>` (5.5), with `/`
between the parts, so a copied folder works on another system.

## 10. The programs today

Read from public source code and Pioneer DJ's public documents, on December 23, 2026, and for the shared start menu on
December 25. Nothing in this section has been tried on a unit for this document. Corrections are welcome by pull
request.

**The unit's own software.** From Pioneer DJ's documents: it creates `PIONEER DJ SAMPLER/` when a stick is inserted, and
keeps `Projects/`, `Samples/`, `Scenes/` and `RenderedAudio/` in it. BROWSE reads only `Samples/` in that folder
([addendum
1.60](https://www.pioneerdj.com/-/media/pioneerdj/downloads/firmwares/productions/toraiz_sp-16/tsp-16_addendum_ver160_en.pdf)).
Earlier firmware named the folder `TORAIZ/`. Inferred, and not stated there: it leaves the other folders at the root
alone. Nothing in this layout asks it to behave differently.

**The community boot menu.** The [freesp16 boot menu](https://github.com/freesp16/bootmenu) writes `bootmenu.last` (the
program started last) and `bootmenu.log` at the root. A player attaches the log to a bug report. It lists programs at
the root and in `apps/`. It installs nothing: a ZIP in `updates/` stays there.

**The shared start menu.** EMBER16's start menu, offered to every program in the
[newkernel](https://github.com/PimpMySP16/newkernel/tree/tristan/bootloader/bootmenu) project. Read at commit
`8a6311e`, a branch that is not merged yet. It starts programs from `apps/` on the unit's own Linux and on 6.12, shows
their start screens, switches the unit off for a program that hands that over, and can install itself and a program
inside the unit, with an update and a way back. 3.4, 3.6 and 3.10 to 3.13 say what a program does to work with it. It
differs from this layout as follows:

| Section | The shared start menu | What that means |
|---|---|---|
| 2, 3.2 | installs nothing from `updates/`: a ZIP stays there | unpack the ZIP on the computer. A program goes to `apps/<id>/`, a `.clap` into `Plugins/`, one by one and never with Replace on a whole folder |
| 3.1 | leaves out a program that it cannot start, and says why only in `bootmenu.log` | look there when a program is missing |
| 3.9 | when it is installed inside a unit and starts from there, that one comes up at power-on even with a stick in. It lists the programs of the stick, to install them, and does not start them from there | this holds for a stick with the shared start menu. DriftOS's launcher on a stick comes up before the one inside |
| 3.10 | keeps the unit on, with a message, when a program ends with 76 but without its file, or when a drive cannot be closed. Its boot contract also asks a program to stay on when a write failed. After a program that ended in any other way it does not read the switch | a program creates the file even when a write failed, and logs that |
| 5, 6 | its boot contract says that no program writes in `PIONEER DJ SAMPLER/` (1.3, 6.5) | that cannot mean the player's own saves, which EMBER16 makes there as well. This layout allows those and nothing else |
| 8.2 | takes `data/<id>/` as soon as it exists, and `<id>-data/` only without it | a program whose settings are in an older folder names it with `data=` |

**DriftOS.** It follows this layout since 0.0.8, with the first launcher that does what section 3 says. It starts from
the shared start menu too, which was tested on a computer. Its `app.ini` has no `version` yet. Started from the internal
storage it also finds the plug-ins on the stick (3.12), and new work goes to the stick until the player sets UTILITY ›
SYSTEM › SAVE TO to INTERNAL. BROWSE and OPEN show `PIONEER DJ SAMPLER/` first, and `Projects/`, `Samples/` and
`Presets/` at the root where an older stick has them. It keeps the scene packs, chords and MIDI tables that the player
saves or edits in `data/driftos/`, because no other program reads its versions of them. Up to 0.0.7 its ZIP held
`Plugins/`, `PluginDocs/` and `driftos-data/`, so those ZIPs MUST NOT be copied with Finder's Replace.

**EMBER16 1.1.3** ([source](https://github.com/spember16/ember16)). It began this layout: `apps/`, `kernel/`, `data/` in
its newer boot notes, and the player's work in `PIONEER DJ SAMPLER/`. It loads the plug-ins in `Plugins/`, those that
DriftOS put there included, and it does not list DriftOS's projects as broken. DriftOS's launcher starts it, also on
Linux 6.12, for which there is no public EMBER16 yet. It differs from this layout as follows:

| Section | EMBER16 1.1.3 | To follow it |
|---|---|---|
| 1 | settings in `sp16app-data/`, where its launcher looks for them, and always a log there | `data/sp16app/`, which its boot notes plan. Until then other launchers leave the folder where it is (8.2) |
| 1 | its file manager protects `apps/`, `*-data`, `*-gui`, `*.conf` and the boot files | protect `data/`, `kernel/`, `updates/` and `Plugins/` too |
| 2 | the ZIP has `apps/sp16app/`, `README-STICK.txt` and no `package.txt`. DriftOS's launcher installs it from `updates/` as it is | a `package.txt`, with `apps/sp16app/` as it is. Until then nobody should copy its `apps/` onto a stick with other programs: Replace deletes them |
| 3.1, 3.2 | its launcher, the shared start menu in an earlier state, lists the folders in `apps/`, and installs nothing | take `boot/src/install` from DriftOS, which has the same licence |
| 3.6 | the program draws a start animation of its own, and brings no picture for the launcher | ship a picture and name it with `splash=`, as 3.6 says. Until then it gets its icon or first letter, its name and the bar |
| 3.7 | the ZIP ships `bootmenu.conf`, which makes EMBER16 the default | leave it out |
| 5.2, 6 | its list of unused samples looks at `.prj` projects only, so a sample that only a DriftOS project uses is on it and can be deleted | look into `.sixteen/` projects too, or say so before it deletes |
| 7.1 | reads `*.clap` directly in `Plugins/`, not in folders inside it, and finds a project's plug-in by its file name | search four folder levels deep (SPEC 2.2), and by id (SPEC 2.4) |

## 11. Changing this layout

By pull request, as [SPEC.md section 13](SPEC.md#13-versions-of-this-standard) says. A place in section 1 keeps its
meaning. A new kind of file gets a new place instead of a second meaning for an old one.
