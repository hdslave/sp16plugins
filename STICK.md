# The SP-16 stick layout, version 0.1 (draft)

Where programs, projects, samples, plug-ins, presets, settings and boot files go on a USB stick for the Pioneer DJ
TORAIZ SP-16, so that several programs can share one stick with the unit's own software. It has four aims:

- every kind of file has one place;
- the top of the stick stays short enough to read at a glance;
- a program finds what it can use there, whichever program or computer put it there;
- **copying a release onto a stick never removes a file the player made**, even on a Mac, where Finder's **Replace**
  deletes the old folder with everything in it before it copies the new one.

It is the companion of the plug-in standard, [SPEC.md](SPEC.md), whose section 2 covers the plug-in folders in detail.
It has its own version, so that a program without plug-ins can follow it too. MUST, MUST NOT, SHOULD and MAY are used as
in RFC 2119. "Launcher" is what `autoexec.bin` starts: it shows the menu, and it puts new programs and plug-ins in their
places. "Program" is an app that it starts, `<id>` is the program's id (4), and `<shared>` is the root of the stick.

**In short, for the player:** drag what you downloaded to the top of the stick. The launcher puts it away at the next
start. Your own projects, samples, plug-ins and presets are never in a download.

## 1. The places

```
autoexec.bin              the launcher, from the program copied last
bootmenu.conf             the player's choices for it, if any

apps/                     every program, each in a folder of its own
  <id>/                   the program and what comes with it: licences, tables, factory files

Projects/                 the player's projects
Samples/                  the player's audio files
Plugins/                  all plug-ins, for every program
Presets/                  the player's presets (Presets/Plugins/ for plug-ins)

<id>-data/  <id>.conf     what a program saves for itself: settings, recovery copies, older projects
PIONEER DJ SAMPLER/       the unit's own software: its Projects, Samples, Scenes, RenderedAudio
```

| Place | Whose | Who writes there | In a program's release ZIP |
|---|---|---|---|
| `autoexec.bin` | the launcher | whoever copies a release | yes |
| `<id>-app/` | a program on its way to `apps/<id>/` | whoever copies a release; the launcher takes it away | yes, see 2.1 |
| `apps/<id>/` | the program | the launcher, or a player who copies a program there. The program itself only reads it, apart from 7.2 | **never** as `apps/` |
| `apps/<id>-old/` | files that the player had put in `apps/<id>/` | the launcher, when it replaces that program | **never** |
| a program file at the root, `<id>` | the program: releases made before this layout | nobody any more | **never** |
| `<id>-data/`, `<id>.conf`, `<id>-gui/` | the player: settings, recovery copies, older projects | that program and the launcher | **never** |
| `bootmenu.conf`, `bootmenu.last`, `bootmenu.log` | the launcher | the launcher; the player edits `bootmenu.conf` | **never** |
| `Projects/`, `Samples/`, `Plugins/`, `Presets/` | the player | the player; a program when the player saves, records or imports, and as 7.2 allows | **never** |
| `PluginDocs/` | documents of older plug-in releases (SPEC 2.7) | nobody any more; the launcher deletes old manuals | **never** |
| `PIONEER DJ SAMPLER/`, older `TORAIZ/` | the unit's own software, and the player | that software; a program when the player saves a project or sample in that format | **never** |
| any other folder | the player | the player | **never** |

A program MAY create an empty shared folder that is missing. It MUST NOT delete, rename or move a file it did not make
unless the player asks for exactly that, or it is the launcher clearing old manuals (3.3).

**Keep it short.** The player sees the top of the stick each time they plug it into a computer.

1. A program adds at most two names of its own there: `<id>-data/` and `<id>.conf`. Everything it ships is in
   `apps/<id>/`, with one `LICENSES.txt`. Its manual is a separate download.
2. A program leaves no loose files there. Logs, caches, crash reports and recovery copies go in `<id>-data/`, exports in
   the shared folder for their kind.
3. A program creates a folder when it has something to put in it. Only the shared folders that the player fills from a
   computer may be created empty.
4. A program does not create a second copy of a shared folder in its `<id>-data/`, even an empty one: the player cannot
   tell which of two `Projects/` is the right one. Where an older version used one, it keeps being read (8.1).
5. `<id>-data/` stays outside `apps/<id>/`, because a new release replaces that folder.

## 2. Release ZIPs

1. A program's stick ZIP holds, at its top level, only `autoexec.bin` and `<id>-app/`. The player copies both to the
   root of the stick, and answers **Replace** or **Merge** as they like: nothing of theirs is inside. The launcher moves
   `<id>-app/` to `apps/<id>/` at the next start. A ZIP MUST NOT have `apps/` at its top level: Replace would delete
   every other program in there. It MAY leave out `autoexec.bin`, for a stick that has a launcher.
2. `<id>-app/` holds the program, `app.ini` (3.4) and whatever else ships: factory presets and samples, and the bundled
   plug-ins on their way to `Plugins/` (7.2). `LICENSES.txt` has the notices of all of it, bundled plug-ins included. A
   program that lets the player edit a shipped file saves the edited copy elsewhere.
3. `<id>-app/package.txt` lists every other file of the folder, so that the launcher can tell a whole copy from an
   interrupted one, and its own files from the player's. One line for each file: `file`, the CRC-32 as 8 hexadecimal
   digits, the size in bytes and the path in the folder, with a tab between them. `work` in place of `file` names a file
   that the program itself moves or changes. The last line is `end`.
4. A program MUST start when files it comes with are missing, SHOULD say that the copy is incomplete, and MUST NOT treat
   that as a reason to reset settings or projects. Copying the ZIP again repairs it.
5. A plug-in's release ZIP follows SPEC 2.5: the player drags the `.clap` to the root of the stick, where the launcher
   takes it to `Plugins/` (3.3). One with a data folder goes straight into `Plugins/`.
6. A release SHOULD be checked against 1 to 3 by a script before it is published.
7. Install instructions SHOULD ask for a backup first and for the stick to be ejected. No layout protects a player from
   formatting the wrong drive, or from a stick that fails.

## 3. The launcher

1. There is one `autoexec.bin`, so the last release copied decides which launcher a stick has. A launcher MUST therefore
   list every program on the stick, not only its own: the folders in `apps/`, and program files at the root or directly
   in `apps/`, which older releases left there. It MUST offer the unit's own software too.
2. **Programs.** Before the menu, a launcher moves each whole `<id>-app/` at the root to `apps/<id>/`:
   - it checks every file against `package.txt` first. When one is missing or differs, the version already in `apps/`
     stays in use and the player is told to copy the ZIP again;
   - of the version before, it deletes only files that its `package.txt` names and that are unchanged. The others are
     the player's and are kept in `apps/<id>-old/`;
   - a stick that is pulled at any moment has the old version or the new one at the next start, never none.
3. **Plug-ins.** It moves a whole `<File>.clap` at the root that is built for the unit, and the folder with a `docs/`
   that came with an older release of it (SPEC 2.5), to `Plugins/`. A file that this replaces is kept, one version back,
   where no host loads it, such as `Plugins/.replaced/`. It leaves every other file at the root alone. It deletes
   manuals of older releases and installs none, as SPEC 2.9 says.
4. **`app.ini`** in `apps/<id>/` is optional. It has `key=value` lines: `name`, `description`, `exe`, `data`, and
   `animation`, what the launcher shows while the program starts. `icon`, the default, is the program's icon with a
   loading bar. `none` is nothing. `<file>.png` is a picture in the program's folder. Other words name an animation that
   a launcher has built in, such as `vhs`. A launcher ignores keys that it does not know and shows `icon` for an
   animation that it does not have. The bar shows only what was measured. DriftOS's [launcher
   notes](https://github.com/hdslave/DriftOS/blob/main/boot/README.md) have all keys.
5. A launcher MUST work without `bootmenu.conf`. A release MUST NOT ship one, because it would change which program the
   player starts by default.
6. The launcher tells a program where the stick is in `BOOTMENU_STICK`. A program on the unit uses that folder as
   `<shared>` when it is set and not empty, else `/root/data`.

## 4. Names

1. An `<id>` is 1 to 32 characters from `a-z`, `0-9`, `_` and `-`. It does not end in `-app`, `-old`, `-data`, `-gui` or
   `-system`, is not `apps`, `autoexec` or `bootmenu`, and is not the name of a shared folder. It never changes between
   versions.
2. The stick is FAT32. Names that differ only in ASCII case are one name there, and two names on a Linux computer:
   write the shared folders exactly as above, and find them whatever their case.
3. A file name MUST NOT contain `\ / : * ? " < > |` or control characters, or end in a space or a full stop.
4. Programs ignore files and folders whose name starts with a full stop, and `__MACOSX`. macOS writes a
   `._<name>` file beside each file it copies to FAT32: it has the same ending as the real file and is not one.

## 5. Projects

1. `Projects/` holds the projects of different programs side by side, told apart by their ending. In that folder an
   ending belongs to one program, the one the table below names. A program with a new format chooses a new ending and
   adds it to the table. A program whose files share an ending with the owner, but not the exact meaning of every field,
   keeps them in `<id>-data/`, where the folder says whose they are. Projects in the unit's own format stay in `PIONEER
   DJ SAMPLER/Projects/`, the only place its software reads.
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
| `<name>.sixteen/` (a folder) | DriftOS | `Projects/` | DriftOS |
| `<name>.sixteen/` with other field meanings | freesp16, LiveSP16 | their own data folders, and freesp16's `freesp16-projects/` | the program that saved it. DriftOS imports it from there. Copied by hand into `Projects/` it would be read as DriftOS's, with some settings wrong |
| `.prj`, `.tpkg` | the unit's own software and EMBER16; DriftOS exports `.tpkg` there | `PIONEER DJ SAMPLER/Projects/` | the unit's own software and EMBER16; DriftOS imports them |
| `.scn` | the unit's own software | `PIONEER DJ SAMPLER/Scenes/` | the unit's own software |

An import keeps what both programs have. It does not promise that the project sounds the same.

## 6. Samples

1. `Samples/` holds the player's audio files, in any subfolders. Recordings, renders and resampled audio go in
   subfolders of it, such as `Recordings/` and `RenderedAudio/`.
2. The unit's own software only browses `PIONEER DJ SAMPLER/Samples/`. A sample that it has to load goes there.
3. A program SHOULD let the player browse both folders, so that nobody needs two copies.

## 7. Plug-ins and presets

1. `Plugins/` holds every plug-in, the player's and those that came with a program. A program loads plug-ins from there
   and not from its own folder (SPEC 2.1), so each program on the stick has the same ones, once.
2. A stick ZIP cannot hold `Plugins/`: Replace would delete the player's plug-ins. A program that comes with plug-ins
   ships them in `<id>-app/plug-ins-to-install/` and moves them to `Plugins/` when it starts. It goes by content,
   never by name or version alone:
   - it replaces a file in `Plugins/` only when that is an unchanged copy of a released version, and keeps the old one
     in `<id>-data/` (SPEC 2.9), or when it is an interrupted copy of the new one. Any other file or folder with the
     plug-in's name is the player's: it stays, and the bundled one is left out;
   - a plug-in that the player deleted stays away until they copy a release onto the stick again;
   - each file arrives whole or not at all, and an interrupted move goes on at the next start.
3. The player's plug-in presets go in `Presets/Plugins/` (SPEC 8.3), shared by every host.

## 8. Older sticks

1. A program keeps finding projects, samples, presets and settings where its older versions saved them. It MUST NOT
   move or delete them on its own.
2. Files that an older release left in a shared folder stay there. When it can tell that such a file is an unchanged
   copy of one it shipped, a program MAY ignore it in favour of the current one.
3. Releases before this layout put the program at the root, as one file named `<id>`. The launcher MAY delete that file
   once the new version is whole, when the app-info notes in both name the same program. The name alone is not enough.
4. Install instructions MAY list what an older release left behind that the player can delete by hand. They name each
   file or folder and say what to keep.

## 9. Desktop builds

A desktop build has no stick root. It chooses its own `<shared>` folder, uses the same folder names inside it, and MAY
let the player point it at a stick or at a copy of one. Paths inside projects are relative to `<shared>` (5.5), with `/`
between the parts, so a copied folder works on another system.

## 10. The programs today

Read from public source code and Pioneer DJ's public documents, on December 23, 2026. Nothing in this section has been
tried on a unit yet. Corrections are welcome by pull request.

**The unit's own software.** From Pioneer DJ's documents: it creates `PIONEER DJ SAMPLER/` when a stick is inserted, and
keeps `Projects/`, `Samples/`, `Scenes/` and `RenderedAudio/` in it. BROWSE reads only `Samples/` in that folder
([addendum
1.60](https://www.pioneerdj.com/-/media/pioneerdj/downloads/firmwares/productions/toraiz_sp-16/tsp-16_addendum_ver160_en.pdf)).
Earlier firmware named the folder `TORAIZ/`. Inferred, and not stated there: it leaves the other folders at the root
alone. Nothing in this layout asks it to behave differently.

**The community boot menu.** The [freesp16 boot menu](https://github.com/freesp16/bootmenu) writes `bootmenu.last` (the
program started last) and `bootmenu.log` at the root. A player attaches the log to a bug report. It lists programs at
the root and in `apps/`. It does not move anything, so on a stick with that menu `<id>-app/` stays where it is.

**DriftOS.** The release after 0.0.7 follows this layout, with the first launcher that does what section 3 says. At the
root it adds `driftos-data/`, and `driftos.conf` if the player makes one. BROWSE shows both sample folders, and OPEN
lists projects in `PIONEER DJ SAMPLER/` to import. It keeps the scene packs, chords and MIDI tables that the player
saves or edits in `driftos-data/driftos/`, because no other program reads its versions of them. Up to 0.0.7 its ZIP held
`Plugins/`, `PluginDocs/` and `driftos-data/`, so those ZIPs MUST NOT be copied with Finder's Replace.

**EMBER16 1.1.3** ([source](https://github.com/spember16/ember16)). It keeps projects and samples in
`PIONEER DJ SAMPLER/` and its settings in `sp16app-data/`, so it shares no project or sample folder with a program that
uses the root folders. It loads the plug-ins in `Plugins/`, those that DriftOS put there included. It differs from this
layout as follows:

| Section | EMBER16 1.1.3 | To follow it |
|---|---|---|
| 1 | the ZIP puts `README-STICK.txt` at the root | put it in the program's own folder |
| 2.1, 2.3 | the ZIP has `apps/` at its top level, so Replace deletes the other programs | ship `sp16app-app/` with a `package.txt`, once its launcher does 3.2 |
| 3.1 to 3.3 | its launcher lists the folders in `apps/`, but no program file at the root, and moves nothing | take DriftOS's changes to that launcher, which began as EMBER16's |
| 3.4 | its launcher has one animation, its own | nothing to do: its `app.ini` works as it is and gets the icon and the bar |
| 3.5 | the ZIP ships `bootmenu.conf`, which makes EMBER16 the default | leave it out |
| 4.1, 1 | its file manager protects `*-data`, `*-gui` and the boot files | protect `*-app` and `apps/` too |
| 6.3 | browses `PIONEER DJ SAMPLER/Samples/` | browse `Samples/` too |
| 7.1 | reads `*.clap` directly in `Plugins/`, not in folders inside it | search four folder levels deep (SPEC 2.2) |

Until then, a player who wants both opens the `apps` folder of EMBER16's ZIP and drags `sp16app` from there into `apps/`
on the stick. Its launcher starts DriftOS from `apps/driftos/` too, but it does not take in an update that is dragged to
the root: for that the stick needs the `autoexec.bin` from DriftOS's ZIP.

## 11. Changing this layout

By pull request, as [SPEC.md section 13](SPEC.md#13-versions-of-this-standard) says. A place in section 1 keeps its
meaning. A new kind of file gets a new place instead of a second meaning for an old one.
