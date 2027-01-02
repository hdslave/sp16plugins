# The sp16plugins standard, version 0.2 (draft)

This is the contract between a CLAP plug-in and any app that hosts CLAP plug-ins on the Pioneer DJ TORAIZ SP-16 or
on a desktop build of such an app. A plug-in that follows it runs unchanged in every host that follows it. A host
that follows it runs every plug-in that does. It covers only what a plug-in can see or rely on. How a host shows
plug-ins, stores projects or lays out its pages is its own business.

The key words MUST, MUST NOT, SHOULD, SHOULD NOT and MAY are used as in RFC 2119. "Host" is the app; "plug-in" is the
CLAP plug-in; "the unit" is the SP-16 itself. Where this standard departs from CLAP 1.2 on purpose, it says so.
Everything else follows the CLAP 1.2 headers, which win over any reading of this text.

Where everything else goes on the stick (programs, projects, samples, settings and boot files) is in
[STICK.md](STICK.md), the stick layout.

How the hosts that exist today measure up is in [docs/hosts.md](docs/hosts.md).

## 1. Format and binary

1. A plug-in is a CLAP 1.2 plug-in. One `.clap` file MAY hold several plug-ins (one factory, several descriptors).
2. A `.clap` exports exactly one symbol, `clap_entry`: it is the only defined dynamic symbol with GLOBAL, WEAK or
   UNIQUE binding and default or protected visibility.
3. For the unit, a `.clap` is a 32-bit little-endian ARM ELF shared object, EABI version 5, soft-float calling
   convention (`softfp`), needing no glibc symbol newer than 2.13. Its code is for ARMv7-A as the unit's Cortex-A9
   runs it: VFPv3 and NEON instructions are allowed; VFPv4 (fused multiply-add), ARMv7VE hardware integer divide
   (`SDIV`/`UDIV`), ARMv8 instructions and the hard-float ABI are not. Undefined weak symbols without a version
   (`__cxa_pure_virtual`, `_ITM_*`, `__gmon_start__`) are fine. Its `NEEDED` entries are only `libc.so.6`, `libm.so.6`,
   `libpthread.so.0`, `libdl.so.2`, `librt.so.1` and `ld-linux.so.3`. The C++ runtime (`libstdc++`, `libgcc`) is linked
   in statically.
4. On the unit a host MUST refuse a binary that breaks 3 without crashing (it checks the ELF headers before loading
   the binary, or loads it in a separate probe process) and SHOULD say why.
5. Plug-in ids are reverse-domain strings (`com.example.synth`) and never change. A plug-in's file name SHOULD NOT
   change between versions: projects may store it (2.4). When a plug-in's public name has changed, one release MAY
   rename the file to match. The id stays the same, and the release notes and install text MUST name the file it
   replaces, so that the old one can be removed (2.9).
6. **Hosts on Linux 6.12.** A program can bring a Linux 6.12 of its own (STICK.md 3.11). The plug-ins stay the ones of
   3: there is one build of a plug-in for the unit, for both systems. A host for 6.12 that loads plug-ins is therefore a
   soft-float (`softfp`) build too, and brings a glibc of 2.13 or newer with the libraries that 3 names. A hard-float
   host cannot use them, because it passes numbers in other registers. It MUST NOT load them, and SHOULD say why.

## 2. Files and folders

1. **The shared root.** On the unit, `<shared>` is the stick's root folder when the app was started by the launcher
   (its `BOOTMENU_STICK` environment variable, when set and not empty), else `/root/data`. For an app that was started
   from the unit's internal storage the variable names a folder there, and nobody copies the player's plug-ins to it
   (STICK.md 3.12). A host then SHOULD also search `Plugins/` on a stick that is in (2.3). A host on the unit MUST
   NOT keep plug-ins or their presets in a folder named after itself. Two kinds of file that no host loads are not meant
   by this: a plug-in on its way to `Plugins/` (STICK.md 7.2), and the copy that 2.9 asks for. A desktop build
   chooses its own `<shared>`.
2. **Plug-ins.** `<shared>/Plugins/`. A host MUST scan it recursively, at least four folder levels deep, and SHOULD
   NOT go inside a `.clap` bundle except to find a macOS bundle's binary. It MUST ignore files and folders whose name
   starts with a full stop: macOS writes a `._<File>.clap` beside each file it copies to the stick. A host MAY also scan
   its platform's CLAP folders and `CLAP_PATH` after it. (CLAP asks hosts to read `CLAP_PATH`; on the unit a host MAY
   ignore it.)
3. **Search order and duplicates.** A host searches `<shared>/Plugins/` first, then any other folders in a fixed
   order; within a folder, paths in byte order. When two files offer the same plug-in id, the first one in that order
   is used, and the host SHOULD say which it ignored. A host MAY rank a file name it knows a later release has replaced
   (1.5) after every other file with that id. It MUST still use that file when it is the only one.
4. **A project's reference.** A host identifies a plug-in by its id. It MAY also store the file's path relative to
   `<shared>/Plugins/` as a hint, and MUST fall back to the id when the hinted file is gone or offers another id. A
   renamed file is therefore found again by its id.
5. **Release ZIPs.** The player puts a plug-in's SP-16 release ZIP, unopened, in the stick's folder `updates/`, and the
   launcher installs it at the next start (STICK.md 3.2). With a launcher that does not do that, an older one or the
   shared start menu (STICK.md 10), they unpack it and drag the `.clap`, and the `<Folder>/` beside it if there is one,
   into `Plugins/`. The install text SHOULD name both. At its top level the ZIP holds exactly one `<File>.clap`, one
   `LICENSES.txt`, and a `package.txt` with `type=plugin` (STICK.md 2), so that the launcher can check it. Only a plug-in that reads data or has presets of a FILE location adds one
   `<Folder>/` for them, named after the plug-in. `LICENSES.txt` has the plug-in's licence and the notices of
   everything in the ZIP. It need not go on the stick. The manual is a separate download or a web page. A ZIP without
   `package.txt` stays valid. Neither the plug-in nor a host writes in `<Folder>/`: an update replaces it whole.
   Entries for folders are allowed. Members use relative paths of regular files and directories without links. A path
   component MUST NOT be empty, `.` or `..`, end in a space or `.`, or contain `\ : * ? " < > |` or control characters
   below U+0020 or at U+007F. Use `/` as the separator. Names that differ only in ASCII case refer to the same entry on
   the stick. `<Folder>` is not the name of a folder of the stick itself (STICK.md 1), such as `Plugins`, `Samples` or
   `Presets`. ZIPs and installed files of two older forms stay valid, but a new release SHOULD NOT use them. One has
   `<Folder>/docs/`. The other unzips at the stick's root into `Plugins/` and `PluginDocs/<Name>-docs/`: Finder's
   **Replace** on a Mac then deletes every other plug-in. The ZIP SHOULD be named `<File>-<version>-SP-16.zip`. It and
   its binary SHOULD NOT carry screens, data or pictures that only another device uses.
6. **User presets.** `<shared>/data/presets/Plugins/` (section 8.3).
7. **Older documents.** `<shared>/PluginDocs/` and `<Folder>/docs/` hold the manuals and licences of older releases
   (2.5). A host MUST keep `PluginDocs/` outside its default plug-in discovery paths, and MUST work with or without
   either.
8. **User audio files.** `<shared>/PIONEER DJ SAMPLER/Samples/` is the player's folder for audio files, common to every
   app and plug-in on the stick. A plug-in that plays the player's files SHOULD let the host's own sample menu choose
   them (9.10). A file list of its own, for hosts without that menu, MAY show files below `<shared>` and SHOULD open in
   that folder. It MUST NOT write, rename or delete anything there. A plug-in finds `<shared>` from the path given to
   `clap_entry.init`: it is the parent of the `Plugins` folder that holds the plug-in, else the rule of 2.1.
9. **Replaced files.** An installer that updates a stick MAY remove a plug-in file that a newer release replaced, only
   when its content is identical to a released version. It MUST keep a copy, at least until a later update replaces that
   plug-in again. A file that is empty, or holds only the beginning of the file being installed, is an interrupted copy
   of it and needs no copy. It SHOULD delete old manuals (2.7), without a copy, and the folders this leaves empty, and
   SHOULD skip the manuals of an older ZIP that it installs. It MUST NOT delete a manual whose content is not that of a
   released one, a licence or notice, or anything under `data/`, `Presets/`, `Samples/` or `PIONEER DJ SAMPLER/`.

## 3. Audio

1. Sample rate 44100 Hz on the unit. A desktop host MAY use another rate and states it in `activate`.
2. **Blocks.** A host calls `activate(rate, 1, 64)` and then `process` with 1 to 64 frames, usually 64. Fewer frames
   happen (the end of an offline render, a split block). A plug-in MUST accept any count from 1 to 64 and MUST time
   events, envelopes and modulation by frames, not by blocks, so that its output does not depend on how a host
   splits blocks (within floating-point rounding).
3. **Audio ports.** A plug-in MUST implement `clap.audio-ports` (CLAP: without it a plug-in has no audio ports). A
   host MAY keep a fallback for older plug-ins without it: a stereo output and a silent stereo input. The main port of
   each direction is the one flagged `CLAP_AUDIO_PORT_IS_MAIN`, else port 0. Other ports get silence (inputs, except
   as 3.10 allows) or are not heard (outputs).
4. **Instruments.** One main output of 1 or 2 channels; a host copies a mono output to both sides. A host feeds
   silence to every declared input with every channel's bit of `constant_mask` set, except for a main input
   explicitly connected under 3.9 and an auxiliary input that asks for a track under 3.10.
5. **Effects.** One main input and one main output, each of 1 or 2 channels. A mono input gets (L + R) / 2.
6. **Latency and restart.** A host honours `clap_host.request_restart`. Within about a second of the request, it chokes
   what the plug-in holds (4.6), stops processing, deactivates, reads the audio ports, note ports and parameters again,
   re-queries optional plug-in extensions that may change (such as `clap.remote-controls` and `org.sixteen.screen`),
   and activates again. (A plug-in SHOULD still keep extension pointers stable across restarts.) It reads
   `clap.latency` after each successful `activate`, before the first `process`, and compensates the latency an effect
   reports up to at least 8192 frames. A plug-in may change its latency during `activate`. An already active plug-in
   asks for a restart before changing it (CLAP).
7. **Instances.** A plug-in MUST allow any number of instances at once, in one process: instances that are never
   activated, instances used only to read or write a state, instances destroyed and created again from their state
   at any time (for example when the shown scene changes), and instances of several hosts (a live engine and an
   offline renderer).
8. **Audio buffers.**
   - A plug-in MUST support planar 32-bit float audio (`data32`, one pointer per channel). On the unit it MUST
     work with `data32` alone. A host MAY use `data64` on ports that advertise 64-bit support, following CLAP's
     sample size rules.
   - Each channel has `frames_count` contiguous samples for the call. A plug-in MUST work with the sample type's
     natural alignment and MUST access only those samples. Channels may live in separate allocations.
   - A host MAY pass the same channel buffers as input and output for a pair declared through
     `clap_audio_port_info.in_place_pair`. A plug-in that declares a pair MUST handle both separate and shared
     buffers. Treat input as read-only and write in-place results through the paired output.
   - A set bit `c` in `constant_mask` means every frame in channel `c` has the same value. The producer MUST
     fill all those frames. The receiver MAY use sample 0 for the channel or read the full buffer.

9. **Optional instrument audio input.** An instrument that needs live audio alongside notes MAY offer
   [`org.sixteen.audio-input/1`](include/sixteen/audio-input.h) through `clap_plugin.get_extension`.
   It declares a mono or stereo main input and an explicit note input with a supported CLAP or MIDI dialect (4.1).
   An audio port by itself never opts in.
   - A supporting host checks the extension's size, version and callback. It calls `set_source` on the main thread
     after init and before activation, including on restart. The route belongs to this instance and MUST NOT be
     saved as part of its patch. Calls may repeat. They do not change the plug-in's port layout.
   - `SIXTEEN_INPUT_EXTERNAL` connects the host's live input pair (by default LINE IN L/R) to the instrument's
     main input. The host supplies that block and the usual note events together in `clap_process_t`, even when
     stopped. A mono port gets (L + R) / 2. Split calls get the corresponding slice of the same input block.
     Missing channels are zero. With no live capture, including an offline render without recorded input, supply
     silence. The host MUST NOT substitute a mix or another track for missing capture.
   - `SIXTEEN_INPUT_TRACK` selects the ordinary effect role (3.5) of a plug-in that also offers an effect.
     Its main input carries the chain's audio. No pad or MIDI events are required in this role.
   - `SIXTEEN_INPUT_NONE` leaves an instrument disconnected. A host without this extension follows 3.4 and
     never calls the callback. A plug-in MUST still accept the ordinary buffers and events without a call.
     Unsupported layouts, invalid extensions and all auxiliary inputs retain the silence rule of 3.3–3.4 (3.10 is
     the one other way to connect an auxiliary input).
   - The host SHOULD identify a live route to the player. A plug-in MAY select a channel, gate the sound with
     notes or listen continuously. Live input participates in sleep and wake (11). A host stops supplying new
     capture to a bypassed or retired instance, including one rendering a release tail.

10. **Optional track inputs.** A plug-in that listens to other tracks (a vocoder, a sidechain) MAY offer
    [`org.sixteen.track-input/1`](include/sixteen/track-input.h) through `clap_plugin.get_extension`. It declares an
    auxiliary mono or stereo input for each track it listens to at once, beside its main input. The player picks the
    track in the plug-in, by its number. An audio port by itself never opts in.
    - A supporting host checks the extension's size, version and both callbacks. It calls `set_tracks` on the main
      thread after init and before every activation, including on restart. `count` is the number of the host's tracks,
      numbered from 1 (0: it offers none). `own` is the track this instance is on, 0 in a send or master slot. Calls
      may repeat. They do not change the plug-in's port layout. Neither value is saved as part of its patch. An
      instance that moves to another track learns of it with the next activation.
    - The host reads `wanted` on the audio thread before each `process`, for each input port of 1 or 2 channels that is
      not the main one (3.3). It is never asked for the main input. The answer is a track, 1 to `count`, or 0 for none.
      It may change from block to block, and a plug-in MUST be able to give it without having been processed: a host
      also reads it while the plug-in sleeps, so that a track that starts wakes it (11.5).
    - The host supplies that track after the track's own effects and pan and before its fader, so that the player can
      turn the track down in the mix and still use it. It comes a fixed short delay late (tracks may render at the
      same time, on several cores). The delay is the same for every track and does not depend on the order or the core
      they render on. A mono port gets (L + R) / 2. Split calls get the corresponding slice.
    - The port is silent, with `constant_mask` set, for 0, for a number out of range, for the instance's own track, for
      a track that makes no sound (a muted one may be such a track) and where the host has no other tracks to give,
      as in the offline print of a single track. A plug-in MUST accept silence at any time.
    - A plug-in saves the player's choice in its own state, as the track's number. Where the number is above `count`
      or equal to `own`, it SHOULD keep it and show the player that the track cannot be heard.
    - A host without this extension never calls either function and follows 3.3–3.4. A plug-in MUST still work then,
      and SHOULD show the player that the host offers no tracks.

## 4. Notes

1. **Where notes go.** A host sends notes to the plug-in's first input note port that supports
   `CLAP_NOTE_DIALECT_CLAP`, as CLAP events, whatever its preferred dialect. Failing that, to the first input note
   port that supports `CLAP_NOTE_DIALECT_MIDI`, as MIDI 1.0. A plug-in without `clap.note-ports` has no note input in
   CLAP; a host MAY still send it CLAP events on port 0 for older plug-ins, and a plug-in SHOULD implement
   `clap.note-ports`. Notes are on channel 0 of the chosen port; a host MAY pass a MIDI input's channel through
   instead.
2. Each note is at the frame it falls on in the block, events in time order (on one frame: in the order they
   happened).
3. **Key and velocity.** Key 60 is the pad or step at its track's pitch 0; each semitone of pitch moves it by one. A
   plug-in MAY stay silent for keys outside its own range. Velocity: 0..1.
   - A step a host stores with a pitch (a recorded key, a scale pad) arrives as a note-on with that pitch's key, the
     same key the pad sent when it was played live, as long as the track's transpose is the same. There is no scale
     event.
   - A host's track transpose is part of the key of its steps, unless host and plug-in both use
     `org.sixteen.transpose/1` (4.10). A host MAY leave it out of live keys (pads, MIDI input). Whichever it does, a
     recorded step MUST replay the pitch that was heard: a host that leaves the transpose out of live keys subtracts it
     from the key it stores, because playback adds it again.
   - An instrument with a sequencer of its own MAY use keys for something else (its steps, say) while that sequencer has
     the voice. It MUST then offer a stored setting in which every key plays its own pitch, SHOULD show on its screen
     which of the two is on, and MUST document the key map. A plug-in that plays a different sound on each key (4.11),
     such as a drum machine, needs no such setting.
   - What a key selects or shifts (a step, a chord, a root, a pattern) ends with its note: once every note is released
     or choked (4.5), the plug-in is back where it would be if the key had never been sent. The exceptions are a latch
     or hold the player has switched on, which lasts until a choke, a `reset` or the player ends it, and a lasting
     change that the plug-in's screen shows and its state saves. This is not about a glide from the last note, a
     round robin that moves to its next sample, or modulation that runs freely.
   - Hosts commonly send 100/127 or full velocity for a note with no velocity of its own. A plug-in that switches
     behaviour at a velocity (an accent, say) MUST document the threshold and SHOULD let the user set it or turn it off.
4. **Note ids.** `note_id` is either an id of 0 or more, unique among the plug-in's held notes, which the note's off
   and choke repeat, or -1. An off or choke with `note_id` -1 applies to every held note of its port, channel and key
   (CLAP's wildcard rules). A host MAY send a second note-on for a key that is still held. A plug-in MUST cope with
   several notes of one key at once. The second note-on is a new note: a monophonic plug-in SHOULD strike it again
   (its envelopes start over) even if it slides between different keys. An off or choke with a `note_id` ends only the
   note of that id. In the MIDI dialect a host sends one note-off for each note-on; at an off a plug-in may end one or
   every held note of that key, and every note of it once the last off has come.
5. **Wildcards** have port, channel, key and `note_id` all -1. A `NOTE_OFF` wildcard releases every note (all-notes-off:
   tails ring); a `NOTE_CHOKE` wildcard silences every note at once (an effect stage inside the plug-in, such as its
   reverb, may still ring out). "At once" allows a fade of up to about 20 ms to avoid a click. In the MIDI dialect they
   are CC 123 and CC 120 with value 0. A host sends:
   - a release (wildcard `NOTE_OFF`) when the sequencer stops for the first time, and for the outgoing scene of a
     scene change. An outgoing instrument whose track was muted (12.3) is choked instead and MUST NOT become audible
     in the new scene;
   - a choke when the sequencer is stopped a second time, for a choke group or a held track (by id or wildcard), and
     when it bypasses, retires or detaches an instrument (4.6). A host MAY choke and detach an outgoing instrument that
     still sounds after a time it chooses: a latched drone does not end by itself.
6. A host MUST NOT leave a note held in a plug-in it stops using: when it bypasses an instrument, takes it out of the
   engine or detaches it, the last block it processes chokes what the plug-in holds, or it calls `reset`, which ends
   every voice (CLAP).
7. **Releases and repeats.** For a direct pad hit the host sends the off when the pad is lifted, even for a pad
   set to play a sample to its end. A sequencer step sends its off at the end of its length. A host that generates
   a roll sends each strike as an ordinary note with its own timing and release (4.1–4.6). Several strikes can
   start and end during one pad press. For an off and a new on at the same frame, preserve their order (4.2).
   The host chooses whether and how to map a touchstrip to repeats. This standard defines no strip position or
   repeat-rate event. See [Host-generated rolls](docs/notes.md#host-generated-rolls) for an example.
   - **Every note ends.** Every note-on a host sends MUST be followed by an off or a choke for it (its own, or a
     wildcard) or by `reset` (4.6). A step's note does not wait for the transport to stop. That holds when the step, its
     pattern, its length or its track's settings change while the note sounds: the note then ends at the length it
     started with, or sooner.
   - **Notes that meet.** When a note ends where the next one of its track begins, the host MUST place the off no later
     than that on, and before it when both fall on one frame. A longer note overlaps the next by its length, never
     through rounding: a monophonic plug-in reads an overlap as a slide.
8. **Expression.** A host MAY send pitch bend and pressure as `CLAP_EVENT_NOTE_EXPRESSION` (`TUNING` in semitones,
   `PRESSURE` 0..1) with key -1 for the whole channel, or in the MIDI dialect as pitch bend (±2 semitones) and channel
   pressure, and MAY send MIDI CCs to a port in the MIDI dialect. A plug-in MUST NOT require any of them.
9. **`NOTE_END`.** A plug-in SHOULD send `CLAP_EVENT_NOTE_END` when a voice it started has finished (its release or
   choke is over), with the note's port, channel, key and `note_id`. A host MAY use it to know that nothing sounds
   (11) and to free its record of the note.
10. **Track transpose.** An instrument whose keys pick a chord, a step or a sound, or that plays a sequence of its own,
    SHOULD offer [`org.sixteen.transpose/1`](include/sixteen/transpose.h) through `clap_plugin.get_extension` when a
    transposition makes musical sense for it.
    - A host that supports it MUST leave its track transpose out of every key it sends to that plug-in, live keys
      (pads, MIDI input) included, and MUST store a recorded key exactly as it sent it, neither adding nor subtracting
      the transpose.
    - It passes the transpose in semitones with `set_transpose`: after each activation and `reset`, before the next
      `process`, and again on a change. It calls it on the thread `params.flush` would use (10.3), never at the same
      time as `process`. The value applies from frame 0 of the next `process`. When the transpose changes inside a
      block, the host SHOULD split the block there (3.2), so that each note gets the value of its own frame.
    - The plug-in MUST add the value to the pitch of every note, chord or step it starts from then on: sequenced notes,
      live notes and its own sequence alike. Notes already sounding keep their pitch. An off or choke names the key its
      note-on had, so the value never takes part in matching one to its note.
    - The value is usually between -24 and 24, but any is allowed. The plug-in keeps the pitches that result within
      what it can play.
    - The value is 0 until the first call. It is not a parameter: the plug-in MUST NOT save it in its state or report it
      as an edit.
    - A host that finds a wrong `version`, a short `struct_size` or a null callback MUST treat the extension as absent.
      A plug-in without it, or in a host without it, gets its keys as in 4.3.
11. **Drum pads.** A plug-in that plays a different sound on each key SHOULD offer `clap.note-name` with one name for
    each pad's key, listed in pad order with pad 1 first, and SHOULD play its sixteen pads on keys 36 to 51. Pad 1 is
    the bottom left pad; pads count to the right, then up. A host that gives its pads to such a plug-in SHOULD play the
    keys of the first sixteen names from pads 1 to 16 until the player chooses another scale or map, and SHOULD label
    the pads with the names. A name for every key (`key` -1) names no pad. A host that reads the names reads them on
    the main thread after `init`, and again after `clap_host_note_name.changed`.
12. **Live notes.** A host SHOULD set `CLAP_EVENT_IS_LIVE` on the CLAP notes that a player sends now (pads, a keyboard, a
    note repeat) and MUST NOT set it on the notes of its steps. A plug-in that rearranges the host's sequence can then
    leave live notes as they are. A plug-in MUST play a note without the flag like any other: older hosts never set it.

## 5. Transport

`clap_process.transport` is never NULL. It describes frame 0 of the block with at least:

- `CLAP_TRANSPORT_HAS_TEMPO` (`tempo`),
- `CLAP_TRANSPORT_HAS_BEATS_TIMELINE` (`song_pos_beats`, `bar_start`, `bar_number`),
- `CLAP_TRANSPORT_HAS_TIME_SIGNATURE` (`tsig_num` / `tsig_denom`, 4/4 on the unit),
- `CLAP_TRANSPORT_IS_PLAYING` while the sequencer plays, except to an instrument whose track has only its steps
  muted (12.5).

A plug-in MUST read only the fields whose flags are set. When a host sets `CLAP_TRANSPORT_HAS_TEMPO`, it MUST
provide a finite, positive `tempo` in beats per minute. This applies to both the block's transport and any
`CLAP_EVENT_TRANSPORT` events the host sends for changes inside a block. A host MAY provide the seconds
timeline and loop fields. `clap_process.steady_time` is either a sample count that grows by the frames of each
block or -1.

A plug-in with a sequence of its own SHOULD take its place in it from `song_pos_beats` when the transport starts or
moves, instead of counting from the moment it started to play, so that it stays in time with the host's steps.

## 6. Parameters and the encoders

1. Parameters are `clap.params`. A host delivers its edits as `CLAP_EVENT_PARAM_VALUE` in the next `process`, or by
   `params.flush` when the plug-in is not processing (10.3). A host MAY send `PARAM_VALUE` at any frame (automation,
   step locks) and `CLAP_EVENT_PARAM_MOD` to parameters flagged `CLAP_PARAM_IS_MODULATABLE`. When sending
   `CLAP_EVENT_PARAM_VALUE` or `CLAP_EVENT_PARAM_MOD`, a host MUST pass the `cookie` from the parameter's current
   `clap_param_info`, refreshing it after `params.rescan` or `request_restart`.
2. **The six encoders.** A host maps the six encoders to the plug-in's `clap.remote-controls` pages: slots 1 to 6 on
   encoders 1 to 6. A host MAY offer slots 7 and 8 with SHIFT. When a plug-in draws its controls on its own screen, the
   slots of a page SHOULD follow the reading order of the section they belong to, so that encoder 1 is its first control
   and the last encoder in use its last. Read left to right, then down. Controls stacked in a column or group of their
   own are read top to bottom before the group to their right; an even grid is one group, read row by row. Pages that
   share controls, such as attack and decay, SHOULD put them on the same encoders; where that conflicts with the reading
   order, the shared encoders win. A plug-in SHOULD provide remote-controls pages; a plug-in designed for the unit
   SHOULD place its controls in slots 1 to 6 and leave slots 7 and 8 as `CLAP_INVALID_ID`, because SHIFT access to slots
   7 and 8 is optional. A plug-in with a tabbed custom screen (9.1) SHOULD call `clap_host_remote_controls.suggest_page`
   each time its screen opens and each time a tab or section is tapped, the first page and the one already shown
   included, because the host's page may have moved since. A host SHOULD put the suggested page on its encoders each
   time, also when it is the page suggested last. The plug-in calls `clap_host_remote_controls.changed` when a page's
   slots change. Without remote-controls pages, a host offers the plug-in's parameters that are automatable, not hidden
   and not read-only, six per page, in the plug-in's order (a host MAY start a new page where the module path changes).
3. **Version 1 knob banks.** When a host shows a plug-in through `org.sixteen.screen/1` (9.3), and the plug-in's
   `knobs()` returns true, its six ids are what the encoders control and its tab name names the page.
4. A host SHOULD wrap encoder turns in parameter gestures (`CLAP_EVENT_PARAM_GESTURE_BEGIN` / `END`). Whenever a host
   emits `PARAM_GESTURE_BEGIN`, it MUST keep `BEGIN` and `END` paired even under event-queue pressure (mirroring 6.7).
5. Step sizes, acceleration and fine adjustment are the host's.
6. **Momentary parameters.** CLAP has no momentary parameter: a host saves a parameter's current value with the
   project, in `params-v1:` and in presets. A plug-in SHOULD NOT use a parameter as a momentary trigger (a value that
   springs back by itself); a trigger is a note, or a parameter whose value the plug-in keeps.
7. **Edits from the plug-in.** A plug-in that changes a parameter itself (from its screen, its own controls or its
   logic) reports it in its output events as `CLAP_EVENT_PARAM_VALUE`, for parameters it declares and with values
   within their range. Every edit the player makes on the plug-in's screen SHOULD be wrapped in `PARAM_GESTURE_BEGIN` /
   `END`: a drag for as long as the finger is down, a tap or a step of the selector as `BEGIN`, value and `END` at once.
   Values outside a gesture are for changes the player did not make. A host shows the new value, marks the plug-in's
   state unsaved, and treats it like its own edit (whether it has undo or records motion is the host's choice; for a
   parameter it is automating, see "No echo" below). When the plug-in calls `request_flush`, the host calls `flush`
   (10.3) or `process` soon after, so it can send them.
   - If `try_push` returns false, the plug-in MUST retry the undelivered reports in order on a later `process`
     or `flush`, using offsets valid for that call. Send each accepted event only once. A gesture `BEGIN` the
     host accepted still needs an `END` if any values inside it were refused or superseded.
   - A queued value MUST NOT overwrite a newer host value for the same parameter or a value restored by a
     state or preset load. Discard superseded reports, including any that the host previously refused.
   - An internally generated parameter change that should not become recorded automation SHOULD carry
     `CLAP_EVENT_DONT_RECORD`. Use it when a plug-in maps MIDI CC to a parameter so the host can record the CC
     without also recording its effect on the parameter. A host that records automation MUST exclude flagged
     events from that recording. The flag still allows the host to display the value and save plug-in state.
   - A plug-in MUST NOT emit non-finite (`NaN`, `±Inf`) `CLAP_EVENT_PARAM_VALUE` output events, and a host MUST ignore
     any non-finite value it receives.
   - **Recording and playing motion.** A host that records motion SHOULD record the values a plug-in reports as it
     records its own controls, except those flagged `CLAP_EVENT_DONT_RECORD`. From an accepted `PARAM_GESTURE_BEGIN`
     until its `END` the player is holding the parameter: the host MUST NOT move it with automation, step locks or
     modulation, and uses the values the plug-in reports. After the `END` the host MAY keep automation away for longer,
     for example until the pattern starts again. A host SHOULD end a gesture itself when it closes the plug-in's screen
     or stops using the plug-in, so that a missing `END` never holds automation back for good.
   - **One gesture per parameter.** A drag that moves more than one parameter (both axes of an XY pad) SHOULD report a
     `BEGIN` and an `END` for each. The `BEGIN` SHOULD come when the finger goes down, before the first value. The `END`
     follows when the finger lifts, the page closes or a load replaces the values.
   - **No echo.** A plug-in SHOULD NOT report back a value it received from the host. A host that is automating a
     parameter SHOULD ignore a value reported for it outside a gesture, since that is not the player's edit.
8. **Automation is temporary.** When automation or a step lock of a parameter stops, the host MUST send the parameter's
   own value again, the one the player or a preset last set. When modulation stops, it sends an amount of 0. The state
   it saves MUST hold the parameter's own value, not the automated one: a host can load the plug-in's state into a
   second instance, set the own values there and save that.
9. **Smooth changes.** A continuous parameter can move by any amount at any frame: a touch, an encoder, automation or a
   step lock. While a plug-in sounds, such a move SHOULD NOT click or make zipper noise. Glide the value, or what it
   controls, over about 3 to 30 ms, timed by frames (3.2). A delay time or read position SHOULD move from sample to
   sample, not in steps. A plug-in MAY take a value at once while it is silent, and after a state or preset load.

## 7. State

1. A plug-in with `clap.state` is saved with `state.save` and restored with `state.load`. A host stores the bytes as
   they are and never reads them.
2. **Plug-ins without `clap.state`.** A host saves a plug-in that has `clap.params` but not `clap.state` as the text
   `params-v1:` followed by a JSON array of `[id, value]` pairs, one for each writable parameter: the id a JSON
   integer written without a fraction or exponent, the value a JSON number. Example: `params-v1:[[1,0.5],[2,3]]`.
   This departs from CLAP on purpose: CLAP's `ext/params.h` asks hosts not to save parameter values for plug-ins
   without `clap.state`, so such plug-ins keep their settings in sp16plugins hosts but not in desktop CLAP hosts.
   - A writer leaves non-finite values out and uses up to 17 significant digits per value, so it reads back as the
     same double (hosts compare saved states byte for byte to see whether a plug-in changed). With no writable
     parameter it writes `params-v1:[]`.
   - A reader accepts any JSON whitespace and number form after the `params-v1:` prefix. Each pair must contain two
     JSON numbers. A reader skips ids that are fractional, outside the valid CLAP id range (0 through 4294967294),
     unknown or read-only. `1.0` names id 1, and `1.5` is skipped. It clamps each applicable value to its parameter's
     range, including numbers outside the host's floating-point range. A host applies the pairs in array order and
     refuses a malformed array in full. A valid array with no applicable ids changes nothing.
   - A host applies the values before activating the plug-in, or as edits on the audio thread.
3. A host MUST NOT store a state taken while host edits are still on their way to the plug-in as if it held them: it
   waits for them, applies them to the saved data, or keeps the state marked unsaved.
4. A host SHOULD restore a state before activating the plug-in.
5. **States that name files.** A state MAY name a file outside the plug-in. It stores the path in UTF-8 with `/` between
   components, and no component is empty, `.` or `..`. A file below `<shared>` MUST be stored relative to it, so that it
   is found when the stick has another mount point. A file kept anywhere else is stored as its absolute path.
   `state.load` MUST succeed when the file is missing or unreadable: the plug-in keeps the path, saves it again, stays
   usable without the file and SHOULD show which file is missing. A plug-in reads such files on its main thread or a
   thread of its own, never on an audio thread, and SHOULD read them no earlier than `activate`, so that a host can
   create an instance only to read or convert a state. When `activate` returns, the files of a state loaded before it
   SHOULD be ready or known to be missing, so that an offline render does not start without them.
6. **Changes on the plug-in's screen.** When the player changes something on the plug-in's screen that `state.save`
   writes, the plug-in SHOULD call `clap_host_state.mark_dirty` on the main thread: after a tap or a step of the
   selector, once at the end of a drag, and when the screen closes during a drag. A parameter reported as in 6.7 makes
   the state unsaved by itself, but a host may not know of a pattern, a name or anything else that is not a parameter,
   and then never save it. An input that changed nothing, a value from the host and a load by the host need no call.

## 8. Presets

1. **Bundled presets.** A plug-in MAY offer its own presets through the preset-discovery factory
   (`clap_entry.get_factory(CLAP_PRESET_DISCOVERY_FACTORY_ID)`, or its `_COMPAT` id), with locations of kind
   `CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN` (whose location string is null), and load them through
   `clap.preset-load`. A host lists the presets that
   name the plug-in, and in a file with a single plug-in also those that name none. A host MAY also support
   `CLAP_PRESET_DISCOVERY_LOCATION_FILE`, with the files in the plug-in's folder (2.5).
2. **INIT.** A host MAY offer a preset that sets every parameter to its default.
3. **User presets.** One library per plug-in id, shared by every app on the stick and by every project:
   - folder: `<shared>/data/presets/Plugins/<id-hash>/`. A host also reads `<shared>/Presets/Plugins/<id-hash>/`, where
     presets were before version 0.2 of this standard, and does not move them. `<id-hash>` is the SHA-256 of the plug-in
     id's UTF-8 bytes in lowercase hexadecimal (64 characters);
   - file: `p-<name>.preset`;
   - content: UTF-8 JSON without a byte-order mark, an object with the members `"version"` (the JSON integer literal
     `1`), `"pluginId"` (the id) and `"state"`: the `clap.state` bytes in canonical base64 (RFC 4648 section 4: the
     standard alphabet, padded, length a multiple of 4, `=` only at the end, no whitespace), or the `params-v1:` text
     of 7.2 as it is. A reader accepts any JSON whitespace and member order and ignores other members; a writer writes
     only these three;
   - names: 1 to 64 Unicode code points and at most 220 bytes of UTF-8; no control characters (below U+0020, and
     U+007F); none of `/ \ : * ? " < > |`; not starting with `.`; not ending with a space or `.`. A host lists only
     files whose `<name>` follows these rules;
   - case: two names are the same name when they are equal after mapping ASCII `A`–`Z` to `a`–`z` (FAT32); there is
     no other case folding or normalisation. Saving a name that already exists replaces that file's content and keeps
     its file name, and a host asks before it replaces a preset;
   - a host writes the file atomically: it writes a temporary file in the same folder, with a name that does not end
     in `.preset`, then renames it over the preset's name. A writer MAY hold an advisory lock on the folder while it
     writes; a reader MUST NOT need one;
   - a host refuses a file whose `version` is not 1, whose `pluginId` is not the plug-in's, whose `state` is empty or
     not in one of the two forms, or whose state the plug-in's `state.load` (or 7.2) refuses, and says so; it never
     applies part of it.
4. A host uses the preset file's `state` encoding to choose how to load it. It passes decoded base64 bytes to
   `state.load` unchanged. It SHOULD apply `params-v1:` text as parameter edits (7.2) if the plug-in still exposes
   `clap.params`, even when a newer release of that plug-in adds `clap.state`.

## 9. The plug-in's screen

A plug-in MAY draw its own picture in the host's page body through the `org.sixteen.screen` extension. The plug-in
never gets `clap.gui` on the unit. The unit's display is an 800 x 480 pixel touchscreen; a host keeps its own header
(status row and context bar) above and 6-encoder knob strip below, leaving a body window of up to **780 x 285 pixels**
for the plug-in's canvas. Two versions of the extension exist; their headers are in `include/sixteen/`. The extension
keeps the ids, C names and header path it was published with (`org.sixteen.screen`, `sixteen_*`, `<sixteen/screen.h>`),
which hosts and released plug-ins already use (13.2).

1. **Version 2**, `org.sixteen.screen/2` (`screen.h`): sized structs; a preferred canvas size (`preferred_size`) that
   the host clamps to **32..780 x 32..285 pixels** (default **780 x 285** when `preferred_size` is null or returns
   false) and passes to `on_open`, which is the exact canvas size the plug-in draws into; the first render after
   `on_open`, and any render after a lost surface, has `force_full` set; a host ignores `request_redraw` while the page
   is closed, so a plug-in that merges its requests asks again after the next `on_open`; `render` returns dirty
   rectangles (up to `max_dirty`, at most 16; a host passes a non-null `dirty` array with `max_dirty >= 1`, and a
   plug-in SHOULD paint nothing and return 0 if `dirty` is null or `max_dirty == 0`); the host renders only when the
   plug-in asks (`org.sixteen.screen-host/2` `request_redraw`, any thread), after an input the plug-in consumed, or for
   a new canvas, and throttles redraws under audio load; an animated plug-in MAY use `clap.timer-support` (registered
   in `on_open` and unregistered in `on_close`) or audio-side changes to call `request_redraw` only when pixels change,
   and still renders on input and state changes when the host does not offer timers; touch and the big selector knob;
   the encoders follow `clap.remote-controls` (6.2).
2. **Version 1**, `org.sixteen.screen/1` (`screen-v1.h`, frozen): a fixed **780 x 285 pixel** canvas; `render` returns
   whether anything changed; the host calls it at its frame rate while the page is open; touch and the selector;
   `knobs()` names the six encoders' parameters (6.3). The host calls `on_open` when the page opens and `on_close` when
   it closes; `render`, touch and the selector only between them; `knobs()` at any time on the main thread.
3. A host SHOULD support both versions and MUST use version 2 when a plug-in offers both. A plug-in SHOULD implement
   version 2 with `clap.remote-controls`, and MAY also implement version 1 so that hosts without version 2 show its
   page.
4. Pixels are 32-bit `0xAARRGGBB`, straight alpha. Every call of the extension is on the host's main thread, except
   `request_redraw`. A plug-in SHOULD NOT write outside the canvas's width x height pixels: the rest of each row, up
   to `stride`, is the host's.
5. **Window presentation.** On the unit's full plug-in page, a host shows a 780 x 285 canvas 1:1 in pixels inside the
   780 x 285 body area below the status row and context bar, with its own header and knob strip around it. When a
   canvas is shown in a smaller host zone (for example an effect editor panel) or on a desktop host, the host preserves
   the canvas's aspect ratio—centring it inside the zone rather than stretching it unevenly—and maps touches through
   the drawn rectangle to canvas pixels (touches in any letterbox bands outside the drawn rectangle are not sent to the
   plug-in).
6. A host without the extension, or for a plug-in without it, shows its own parameter page.
7. A host MUST NOT call `render`, touch or the selector after `on_close` until the next `on_open`, and calls
   `on_close` before it destroys an instance whose page is open.
8. **Replacing an effect.** On the unit, a host that supports effect slots MUST provide a **Replace** button in
   its own UI. The button opens the effect picker for the current slot and remains accessible while the plug-in's
   custom editor is open. The host loads the chosen effect into that slot.
9. **Taps.** A finger's reported position can drift during a tap. A plug-in SHOULD choose a tap's target at `DOWN` and
   still accept the tap when the finger lifts on the same target or within about 25 pixels of where it went down. It
   SHOULD NOT act on a neighbouring target instead. A continuous control MAY follow the finger at once. A control that
   has no effect in the current mode SHOULD look inactive, and stays editable.
10. **Choosing the player's files.** [`org.sixteen.sample-menu/1`](include/sixteen/sample-menu.h) lets a plug-in open
    the menu the host loads its own samples with, so that a file is found, heard and loaded the same way everywhere. A
    plug-in that plays the player's files SHOULD offer it, and a host with such a menu SHOULD offer
    `org.sixteen.sample-menu-host/1`. Every call is on the main thread.
    - The plug-in calls `open` while its page is open, with its own number for what the file is for (`target`), a
      label, the absolute path of the file it has now, and the types it reads. `true` means that the menu will open.
      The host opens it after the call has returned, and MAY close the plug-in's page (`on_close`) for as long as the
      menu shows. `false` means that it cannot open now, for example because one is open already or the plug-in does
      not offer `org.sixteen.sample-menu/1`. Then nothing follows.
    - The menu SHOULD open at the current file. It MUST NOT let the player load a type the plug-in did not name.
    - For each file the player loads, the host calls the plug-in's `load` with the target and the file's absolute path,
      and MUST NOT load the file anywhere else. A plug-in that cannot use the file returns `false`, keeps what it had
      and SHOULD give a reason, which the host shows. `load` can come while the plug-in's page is closed.
    - The plug-in saves that path, so a file below `<shared>` MUST be named by its place there, even when the host
      itself reaches it by a name that lasts only while the host runs, such as a data folder bound to `/root/data`.
    - After a request that returned `true` the host calls `closed`, if the plug-in has it, exactly once: when the player
      leaves the menu, when the menu could not open, or before it destroys the instance. It then SHOULD return to the
      plug-in's page unless the player went elsewhere.
    - On a host without the menu the plug-in shows a list of its own (2.8) or says that the host cannot choose files.
      The rest of it works as usual (13.3).
11. **The host's steps.** [`org.sixteen.steps/1`](include/sixteen/steps.h) lets a plug-in's page show and edit the notes
    of the host's own sequencer that play it, so that the player has one sequence and not two. An instrument whose page
    has steps SHOULD use it. Every call is on the main thread.
    - The steps are those of the plug-in's track in the pattern the host shows. `info`, `read` and `write` of
      `org.sixteen.steps-host/1` work while the plug-in's page is open and answer `false` otherwise, as they do for a
      plug-in that no steps play, such as an effect, and for a step past the pattern's end.
    - `read` gives a step as it sounds: its notes with velocities, starts and lengths, its chance and its repeats. The
      keys are the ones the step stores, without the track's transpose (4.3). A muted step has no notes, like an empty
      one.
    - `write` changes whole steps, all of them or none. The host keeps what else a step holds, such as parameter locks. A
      step written back as it was read MUST stay exactly as it was, a muted one with the notes it hides. Any other step
      written without notes is cleared as the player would clear it. Notes written to a muted step replace its own, and
      sound.
    - The host MUST refuse a step with a key twice, a key outside 0 to 127, more than eight notes, a velocity or a length
      of 0 or less, or a value that is not finite. It limits other values to the ranges it has.
    - The host MUST let the player undo a write. It SHOULD join writes that follow each other with the same number
      `edit` into one step to undo, so that a drag is one, however slow. A plug-in uses another number for each drag, and
      0 for a write of its own. When the steps on the page become another pattern's or track's in the middle of a drag,
      the host SHOULD refuse the rest of it, which would change steps that the player never touched.
    - The host calls the plug-in's `changed` once after the page opened, then whenever `info` has news: another `serial`,
      or another step that plays. A plug-in SHOULD ask then and not in every picture.
    - A plug-in MUST change steps only when the player asks for it on its page.
    - `keeps` is optional. When the player records a key onto a step that has notes from before, or puts one there with
      the step key down, the host SHOULD ask it about each of those notes, also while the page is closed. A note it
      keeps MUST stay as it was, as long as the step has room. The keys and the plug-in's parameters decide: asked
      again, `keeps` MUST give the same answer, and it changes nothing. Without the function the host does as with any other plug-in. An instrument that plays
      several parts on one track, such as drums and a bass, SHOULD offer it, or recording one part erases the others.
    - Where the host does not offer it, the plug-in shows a sequence of its own, or no steps (13.3).

## 10. Threads and lifecycle

A host follows the thread and state rules of the CLAP 1.2 headers. In particular:

1. A host calls `clap_entry.init` once for a library it loads, then pairs each successful call with `deinit` once
   its last user is done. It shares that initialization across its instances and scans. As CLAP 1.2 requires, a
   plug-in must tolerate matched pairs from independent hosts or wrappers in the same process.
2. **Main and audio threads.** Each instance has one main thread for its whole life; two instances MAY have different
   main threads and MAY be called at the same time. `activate`, `deactivate`, state, preset, parameter-info calls and
   the screen run on the instance's main thread; `start_processing`, `process`, `stop_processing` and `reset` on an
   audio thread. Different instances MAY run `process` concurrently on different real-time audio threads (for example
   a primary audio thread on core 1 and a DSP helper on core 3). A single instance's audio-thread calls are serialized
   with each other, but MAY run on different OS threads from block to block; a plug-in MUST NOT cache an audio thread
   id or rely on thread-local DSP state across blocks. `start_processing` comes before the first `process` after
   `activate`; `stop_processing` comes before the host stops calling `process` for any reason: sleep (CLAP: "call stop
   processing before sending the plugin to sleep"), BYPASS, taking it out of the engine, deactivation.
3. `params.flush`: on the audio thread while the plug-in is active, on the main thread only while it is not.
4. A plug-in whose `start_processing` fails gets no `process` call until it is activated again. A host still delivers
   its parameter edits by `flush`, logs once that it could not start, and SHOULD show that to the user.
5. When `process` returns `CLAP_PROCESS_ERROR`, a host discards that block's output (silence, or the dry signal for an
   effect). It MAY call `process` again for the next block or stop processing until the next wake (11.5); a plug-in
   MUST NOT rely on either.
6. A plug-in MUST NOT block, allocate without bound or wait for another thread inside `process`.
7. `state.load`, `state.save`, `preset-load` and the screen's calls run on the main thread. They may arrive while the
   audio thread is processing. The plug-in transfers any data the audio thread needs safely.
8. **Cost.** A host shares each audio period with its own sequencer, sampler, mixer and other plug-ins, and may run one
   instance on one core only. A plug-in SHOULD complete `process` well inside the period at 44.1 kHz and 64 frames with
   every bundled preset, at its full polyphony, including the block in which notes start or are stolen. A lower-cost
   mode added to a plug-in MUST be off by default and in every state and preset saved without it, so that existing work
   sounds the same.

## 11. Sleep

A host stops calling `process` (after `stop_processing`, 10.2) only as follows. "Quiet" means an output peak of at most
1e-6 in the block; "no note held" means every note-on has had its off or choke; "silent input" means every input sample
of the block is at most 1e-6 in magnitude.

1. `CLAP_PROCESS_SLEEP`: until the next wake.
2. `CLAP_PROCESS_CONTINUE_IF_NOT_QUIET`: after a quiet block with no note held and silent input.
3. `CLAP_PROCESS_TAIL`: once the output has been quiet, with no note held and silent input, for the number of frames
   `clap.tail` `get()` returns (0 without `clap.tail`; never when it returns `INT32_MAX` or more). A host calls `get()`
   again after `clap_host_tail.changed`.
4. `CLAP_PROCESS_CONTINUE`: CLAP says keep processing. This standard departs from it on purpose, to keep idle plug-ins
   from costing CPU on the unit: a host MAY stop after 3450 quiet blocks of 64 frames (about 5 s) with no note held
   and silent input. A plug-in that must keep running without notes or input calls `request_process`.
5. A host wakes a sleeping plug-in for a note, a parameter value (an edit, automation or a step lock), a state or
   preset load, `request_process`, the transport starting, or non-silent input (3.5, 3.9, 3.10). It calls
   `start_processing` and then `process`. A queued note or parameter event that woke the plug-in is included in that
   block.
6. Sleeping MUST NOT change what is heard: a plug-in returns a sleeping status only when its output would stay quiet
   until the next wake. The phase of a free-running modulation (an LFO that runs without notes) MAY differ after a
   wake from what it would have been without the sleep.

## 12. BYPASS and track mute

1. While an instrument is bypassed it is not heard and gets no notes. The first block under BYPASS chokes what it
   holds (4.6); after that the host MAY stop processing it (10.2). Its parameter edits still reach it (10.3).
2. A bypassed effect is not heard; a host crossfades in and out of BYPASS over about one block.
3. **Track mute.** A muted track (or one silenced by another track's solo) is not bypassed. The host silences everything
   the plug-in puts out in its mix, at once (a fade of up to about 20 ms) and before any send taken from the track: held
   notes, drones, the plug-in's own sequence and its internal tails. Effects after the track, such as a send effect, MAY
   ring out.
4. The host sends no event for a mute, and a plug-in MUST NOT expect one. The host SHOULD keep processing the instrument
   and delivering its notes, edits and transport, so that it is in place when the track is unmuted; a held note or drone
   is then heard again. If the host stops calling `process` while the track is muted, 4.6, 10.2 and 11 apply.
5. A host MAY offer a mute that withholds only its own sequencer steps and leaves the track audible. While it is on, the
   host SHOULD give the track's instrument a stopped transport, so that its own sequence stops with the host's steps.
   The sequencer has not stopped, so the host sends no wildcard release for it (4.5): the notes of steps end at their
   own length (4.7), and notes the player holds go on.

## 13. Versions of this standard

1. This document has a version (`major.minor`). A minor version only adds; a major version may change rules.
2. An extension id never changes meaning. A changed extension gets a new id (`org.sixteen.screen/1`, `/2`, ...).
3. A host MUST ignore extensions it does not know, and a plug-in MUST work without any optional extension the host
   does not offer.
4. Changes are proposed by pull request to this repository, with the reason and the hosts and plug-ins affected.

## 14. Host extensions and the host's identity

1. A host MUST offer `clap.log` and `clap.params` (with `rescan` and `clear` doing what CLAP says). It SHOULD offer
   `clap.thread-check`, `clap.state` (`mark_dirty`), `clap.latency`, `clap.tail`, `clap.audio-ports`, `clap.note-ports`,
   `clap.timer-support`, `clap.preset-load`, `clap.remote-controls`, `org.sixteen.screen-host/2`, with a menu for
   its own samples `org.sixteen.sample-menu-host/1` (9.10), and with a sequencer of its own `org.sixteen.steps-host/1`
   (9.11). When a host offers `clap.thread-check`, `is_audio_thread()`
   MUST return `true` on every real-time audio and DSP worker thread that may invoke the instance's audio-thread
   callbacks (10.2). A host that reads note names (4.11) SHOULD offer `clap.note-name` (`changed`).
2. A plug-in MUST NOT require any host extension other than `clap.log` and `clap.params`; it checks each pointer
   `get_extension` returns.
3. A plug-in MUST NOT depend on `clap_host` `name`, `vendor`, `url` or `version`.
4. A plug-in MUST NOT require `clap.voice-info`, `clap.track-info`, `clap.state-context`, `clap.audio-ports-config`
   or `clap.render`. For an offline render such as freeze or export, a host MAY use the plug-in's optional
   `clap.render` extension to request `CLAP_RENDER_OFFLINE`. If the plug-in accepts that mode, it can process
   without real-time deadlines. A plug-in with a hard real-time requirement can report it through
   `has_hard_realtime_requirement`.
