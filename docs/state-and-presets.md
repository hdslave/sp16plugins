# State and presets

What the host saves of your plug-in, how to keep old saves loading after you change the plug-in, and how presets
work. The rules are in SPEC 7 (State) and SPEC 8 (Presets).

## Your state: `clap.state`

The host calls `state.save` when it saves a project or a user preset, and `state.load` to restore one. It stores
your bytes exactly as you wrote them and never reads them. Projects and presets outlive your plug-in's versions: a
state saved today must still load in your release next year, in another project, in another host on the same stick.

The template's format (`PluginBase::saveState` in `plugin_base.cpp`):

```
[version: 1 byte] [count: 2 bytes] then count records of [parameter id: 4 bytes] [value: 8 bytes, IEEE double]
```

all little-endian. Each value travels with its parameter id, so:

- a parameter you add later keeps its default when an older state is loaded;
- a parameter you remove is skipped when a newer state is loaded;
- the order of parameters in your table does not matter.

### Streams take and give fewer bytes than you ask

A CLAP stream may write or read fewer bytes than offered. Loop until everything is written, and read until the stream
reports the end:

```cpp
const uint8_t* at = bytes;
while (at < p)
{
    const int64_t n = stream->write(stream, at, static_cast<uint64_t>(p - at));
    if (n <= 0)
        return false;
    at += n;
}
```

The checker saves into a stream that takes 5 bytes at a time and loads from one that gives 3.

### All or nothing

Parse the whole state before you change anything, and refuse a state you do not understand, rather than load half
of it:

```cpp
if (version == 0 || version > def_.stateVersion || size != 3 + count * 12ull)
    return false; // written by a newer version of the plug-in, or damaged: refuse it rather than guess
```

The host may load a state before it activates the plug-in, and usually does. Start from the loaded values without
gliding when you are activated; the template's `onReset` snaps its glides to the current values.

### Tell the host what your page changed

A host need not compare states to find out whether one is unsaved. It may go by what it is told: an edit of its own, a
parameter you reported, or your call of `clap_host_state.mark_dirty`. Without that call, a pattern, a chosen kit or the
name of a part that your page changed can be gone after the next restart (SPEC 7.6). The template's `editFromScreen`
does it for parameters. For anything else that `state.save` writes, call `stateChanged()` on the main thread after the
edit:

```cpp
void Synth::stepTapped(int step)
{
    toggleStep(step);
    stateChanged(); // clap_host_state.mark_dirty, when the host has it
}
```

Call it once at the end of a drag, not for every point: a host may save soon after each call. When the page closes
during a drag, that is its end. Leave out what the player did not change, such as a value that follows automation or the
position of a running pattern, and do not save which tab was open unless you want each visit to count as a change.

The checker taps, drags and turns the selector 160 times on your page. It warns when that changed the saved state and
the plug-in did not call `mark_dirty`. It really presses what it finds there, so a button that writes a file writes it.

## Versions of your state format

The first byte is the format's version. The template writes 1 (`stateVersion` in its `PluginDef`). Raise it when a
saved value changes meaning, for example when you change a parameter's curve, and convert old values in
`upgradeState`, which `loadState` calls for any older version before applying the values:

```cpp
// Version 2 of a plug-in maps Cutoff over 30 Hz .. 18 kHz instead of 20 Hz .. 20 kHz (an example).
void Synth::upgradeState(uint8_t fromVersion, double* values)
{
    if (fromVersion < 2)
    {
        const double hz = 20.0 * std::pow(1000.0, values[synthIndex(kCutoff)]);
        values[synthIndex(kCutoff)] = std::log(hz / 30.0) / std::log(600.0);
    }
}
```

Adding or removing parameters needs no new version: the ids take care of it. A state from a newer version is
refused: an older plug-in cannot know what the newer one meant.

Keep a few states from each release (save a preset, copy the file) and load them in every new build before you
publish it.

## States that name files

A sampler or a wavetable synth can let the player load audio files. The player's own files live in `<shared>/Samples/`,
which every app and plug-in on the stick can read (SPEC 2.8). Let the host's menu choose them
([below](#let-the-host-choose-the-file)), and open a file list of your own there on hosts without one. Offer only
reading, and never write, rename or delete anything in it. To find `<shared>`, take the parent of the `Plugins` folder
in the path that `clap_entry.init` receives; where that path has no such folder, use the rule of SPEC 2.1.

Save where the file is, relative to `<shared>`, not its absolute path (SPEC 7.5). Only a file kept outside `<shared>`,
such as one on the unit's own storage, keeps its absolute path:

```
Samples/Breaks/loop 01.wav
```

Write the path in UTF-8, with `/` between the parts and no empty, `.` or `..` part. The project then opens on another
stick, in another app and on a desktop with a copy of the folder. Check the path the same way when you load it: a
state is data from outside, and `..` would lead out of the folder.

- **A missing file is not an error.** `state.load` still succeeds. Keep the path and save it again, go on without the
  file, and show its name on your page, so that the player knows what to copy back. A plug-in that refuses the state or
  clears the path turns a missing file into lost work.
- **Read files on the main thread or a thread of your own**, never on an audio thread, and no earlier than `activate`:
  a host may create an instance only to read a state (SPEC 3.7).
- **Have them ready when `activate` returns** if the state was loaded before it, or know by then that they are missing.
  An offline render starts at once and would otherwise begin without them.
- When the player picks another file while you are active, read it beside the audio and hand the finished data over as
  [performance.md](performance.md#rules-for-process) says. Free the old data on the thread that made it, after the
  audio thread has let go.
- Decide what you save. A path keeps projects small and follows the player's edits to the file; the samples themselves,
  inside your state, survive a lost file. Small data such as a single wave cycle can go in the state.

### Let the host choose the file

The player knows the host's sample menu: its folders, its search, how it plays a file before it is loaded. Open that
menu from your page instead of drawing a file list (SPEC 9.10):

```cpp
#include <sixteen/sample-menu.h>

// On your page, when the player taps the drum's file:
const auto* menu = static_cast<const sixteen_host_sample_menu_t*>(
    host->get_extension(host, SIXTEEN_EXT_SAMPLE_MENU_HOST));
sixteen_sample_request_t ask{sizeof ask, SIXTEEN_SAMPLE_MENU_VERSION, drum, "KICK", currentPath, "wav"};
if (! menu || menu->struct_size < sizeof *menu || ! menu->open(host, &ask))
    showOwnFileList(); // a host without the menu

// Your side, returned by get_extension for SIXTEEN_EXT_SAMPLE_MENU:
bool load(const clap_plugin_t* p, uint32_t drum, const char* path, char* reason, uint32_t size)
{
    if (self(p).loadWave(drum, path)) // reads it here, on the main thread, and hands it to the audio thread
        return true;
    if (reason && size)
        snprintf(reason, size, "This WAV has no audio");
    return false; // the drum keeps the file it had
}
```

`open` only asks. The menu appears after your call has returned, and your page may be closed while it shows, so `load`
must not need the page. The player can load several files one after the other. `closed` ends the request, also when the
menu never opened. Convert the path to one relative to `<shared>` when you save it, and give the menu the absolute path
again.

Data files of your own do not belong in `Samples/`. Ship them beside the plug-in (SPEC 2.5).

## Without `clap.state`

A plug-in that has `clap.params` but not `clap.state` is saved by a sp16plugins host as text: `params-v1:` and a JSON
list of `[id, value]` pairs, one for each writable parameter, for example `params-v1:[[1,0.5],[2,3]]` (SPEC 7.2).
That is this standard's own host behaviour, not CLAP's: CLAP's `ext/params.h` asks hosts not to save parameter values
for plug-ins without `clap.state`, so a desktop CLAP host will lose such a plug-in's settings. Offer `clap.state`, as
the template does. Without it:

- `get_value` must return exactly the value last set, or the saved text changes on every save;
- unknown ids are skipped and values are clamped to your ranges when the text is read, so the advice on ids above
  still holds;
- anything that is not a parameter (a loaded sample, a sequence) is lost.

## Bundled presets

Presets that ship inside your `.clap` are found by hosts through the preset-discovery factory, which
`clap_entry.get_factory(CLAP_PRESET_DISCOVERY_FACTORY_ID)` returns (SPEC 8, Presets). The template's factory, in
`template/src/presets.cpp`, has one provider. Its `init` declares one location of kind `PLUGIN` with no path, since
the presets live in the plug-in itself:

```cpp
const clap_preset_discovery_location_t location = {CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT, "Template Synth",
                                                   CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr};
return indexer->declare_location(indexer, &location);
```

`get_metadata` lists each preset with a name and a load key, and names the plug-in it is for:

```cpp
const clap_universal_plugin_id_t synth = {"clap", kSynthDescriptor.id};
for (uint32_t i = 0; i < kSynthPresetCount; ++i)
{
    if (! receiver->begin_preset(receiver, kSynthPresets[i].name, kSynthPresets[i].key))
        break; // the host wants no more
    receiver->add_plugin_id(receiver, &synth);
    receiver->set_flags(receiver, CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT);
}
```

A host lists a preset for the plug-ins it names; a preset that names none is listed only when the file holds a single
plug-in (SPEC 8.1). This file holds two, so each preset names the synth. To load one, the host calls your
`clap.preset-load` `from_location` with the kind, a null location and the key. The template applies the values, then
tells the host they changed:

```cpp
setAllFromMain(kSynthPresets[i].values);
if (hostParams_)
    hostParams_->rescan(host_, CLAP_PARAM_RESCAN_VALUES); // the values changed: let the host re-read them
if (hostPresetLoad_)
    hostPresetLoad_->loaded(host_, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, key);
```

Keep load keys stable across releases, as hosts may store them; rename a preset's display name freely
([names you may use](licensing.md#fonts-and-art)).

## User presets

User presets belong to the host. When the user saves one, the host takes your state (or the `params-v1:` text) and
writes it as a file under `Presets/Plugins/` in the shared folder, one folder per plug-in id, readable by every host
app on the stick (SPEC 8, Presets). Loading one is loading that state. So you write no preset files yourself, and a
release ZIP never touches `Presets/` (SPEC 2, Files and folders). If you add `clap.state` to a plug-in that shipped
without it, hosts can still apply existing `params-v1:` user presets. Keep the parameter IDs and the meaning of their
values stable so those presets still sound the same.

## Checking

Run the checker's groups for this guide ([what they
check](../conformance/README.md#sp16plugins-check-for-plug-in-authors)):

```sh
sp16plugins-check --only state,presets my-synth/build/template-plugins.clap
```
