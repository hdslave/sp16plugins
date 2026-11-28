# The SIXTEEN CLAP plug-in standard, version 0.1 (draft)

This is the contract between a CLAP plug-in and any app that hosts CLAP plug-ins on the Pioneer DJ TORAIZ SP-16 or
on a desktop build of such an app. A plug-in that follows it runs unchanged in every host that follows it. A host
that follows it runs every plug-in that does. It covers only what a plug-in can see or rely on. How a host shows
plug-ins, stores projects or lays out its pages is its own business.

The key words MUST, MUST NOT, SHOULD, SHOULD NOT and MAY are used as in RFC 2119. "Host" is the app; "plug-in" is the
CLAP plug-in; "the unit" is the SP-16 itself.

## 1. Format and binary

1. A plug-in is a CLAP 1.2 plug-in. One `.clap` file MAY hold several plug-ins (one factory, several descriptors).
2. A `.clap` exports exactly one symbol, `clap_entry`.
3. For the unit, a `.clap` is a 32-bit ARM ELF shared object, EABI version 5, soft-float calling convention
   (`softfp`: VFP and NEON instructions are allowed, hard-float is not), and needs no glibc symbol newer than 2.13.
   It needs only `libc`, `libm`, `libpthread`, `libdl` and `librt`. The C++ runtime (`libstdc++`, `libgcc`) is linked
   in statically; it is not loaded from the unit.
4. A host MUST refuse a binary that breaks 3 on the unit without crashing (a separate probe process or a check of the
   ELF headers before loading it) and SHOULD say why.
5. Plug-in ids are reverse-domain strings (`com.example.synth`) and never change. A plug-in's file name SHOULD NOT
   change between versions: projects may store it (2.4).

## 2. Files and folders

1. **The shared root.** `<shared>` is the stick's root folder when the app was started by the boot menu (its
   `BOOTMENU_STICK` environment variable, when set and not empty), else `/root/data`. A desktop build chooses its own
   (its data folder by default). A host MUST NOT put plug-ins or their presets in a folder named after itself.
2. **Plug-ins.** `<shared>/Plugins/`. A host MUST scan it recursively, at least four folder levels deep, and SHOULD
   NOT go inside a `.clap` bundle except to find a macOS bundle's binary. A host MAY also scan the standard CLAP
   folders of its platform after it.
3. **Two files, one id.** When two files offer the same plug-in id, the host uses the first it found and SHOULD say
   which it ignored.
4. **A project's reference.** A host identifies a plug-in by its id. It MAY also store the file's path relative to
   `<shared>/Plugins/` as a hint, and MUST fall back to the id when the hinted file is gone or offers another id.
5. **Release ZIPs.** A plug-in's SP-16 release ZIP unzips at the stick's root into `Plugins/`: the `.clap` (directly in
   `Plugins/` or in one subfolder of its own) and its documentation and licences in `Plugins/<Name>-docs/`. It MUST
   NOT write anywhere else, and never into `Presets/` (the user's).
6. **User presets.** `<shared>/Presets/Plugins/` (section 8.3).

## 3. Audio

1. Sample rate 44100 Hz on the unit. A desktop host MAY use another rate and states it in `activate`.
2. Blocks: a host calls `activate(rate, 1, 64)` and then `process` with 1 to 64 frames, usually 64. Fewer frames
   happen (the end of an offline render, a split block). A plug-in MUST produce the same output for the same input
   whatever the block sizes.
3. Main output: one audio output port of 1 or 2 channels. A host copies a mono output to both sides.
4. Instruments: a host feeds silence to any audio input an instrument declares, with the port's `constant_mask` set.
5. Effects: one main input and one main output, each of 1 or 2 channels. A mono input gets (L + R) / 2.
6. Latency: a host SHOULD compensate an effect's reported latency (`clap.latency`) up to at least 8192 frames.
7. The host MAY run several instances of one plug-in in one process, and several hosts in one process (a live engine
   and an offline renderer).

## 4. Notes

1. A host sends notes as `CLAP_EVENT_NOTE_ON` / `NOTE_OFF` / `NOTE_CHOKE` when the plug-in's note port supports the
   CLAP dialect, else as MIDI. Port 0, channel 0.
2. Each note is at the frame it falls on in the block, events in time order (on one frame: in the order they
   happened).
3. Key: 60 is the pad or step at its track's pitch 0; each semitone of pitch moves it by one. Velocity: 0..1.
4. `note_id` is either a unique id for the note, which its off and choke repeat, or -1. A plug-in MUST release by key
   (and channel) when the off carries -1, and by id otherwise. A plug-in MUST cope with two notes of one key at once.
5. Wildcards (`key` -1): a `NOTE_OFF` releases every note (all-notes-off), a `NOTE_CHOKE` silences every note at once.
   A host sends the choke for a choke group, a stopped track or a stopped instance, and the off for an all-notes-off.
   In the MIDI dialect they are CC 123 and CC 120 with value 0.
6. A host MUST NOT leave a note held in a plug-in it stops using: when it bypasses an instrument, takes it out of the
   engine or detaches it, the last block it processes chokes what the plug-in holds.
7. Pad releases: a host sends the off when the pad is lifted, also for pads set to play a sample to its end. A
   sequencer step sends its off at the end of its length.

## 5. Transport

A host sends one `CLAP_EVENT_TRANSPORT` per block at frame 0 with at least:

- `CLAP_TRANSPORT_HAS_TEMPO` (`tempo`),
- `CLAP_TRANSPORT_HAS_BEATS_TIMELINE` (`song_pos_beats`, `bar_start`, `bar_number`),
- `CLAP_TRANSPORT_HAS_TIME_SIGNATURE` (`tsig_num` / `tsig_denom`, 4/4 on the unit),
- `CLAP_TRANSPORT_IS_PLAYING` while the sequencer plays.

A plug-in MUST read only the fields whose flags are set. A host MAY add the seconds timeline and loop fields.

## 6. Parameters and the encoders

1. Parameters are `clap.params`. A host delivers its edits as `CLAP_EVENT_PARAM_VALUE` at frame 0 of the next
   `process`, or by `params.flush` when the plug-in is not processing (section 10.3).
2. **The six encoders.** A host maps the six encoders to the plug-in's `clap.remote-controls` pages: slots 1 to 6 on
   encoders 1 to 6. A host MAY offer slots 7 and 8 with SHIFT. A plug-in SHOULD provide remote-controls pages. Without
   them, a host offers the plug-in's automatable parameters, six per page, in the plug-in's order.
3. **Version 1 knob banks.** While a plug-in's `org.sixteen.screen/1` `knobs()` returns true, its six ids are what the
   encoders control and its tab name names the page (section 9.3).
4. A host SHOULD wrap encoder turns in parameter gestures (`CLAP_EVENT_PARAM_GESTURE_BEGIN` / `END`).
5. Step sizes, acceleration and fine adjustment are the host's.

## 7. State

1. A plug-in with `clap.state` is saved with `state.save` and restored with `state.load`. A host stores the bytes as
   they are and never reads them.
2. **Plug-ins without `clap.state`.** A host saves a plug-in that has `clap.params` but not `clap.state` as the text
   `params-v1:` followed by a JSON array of `[id, value]` pairs, one for each writable parameter: the id a JSON
   integer, the value a JSON number. Example: `params-v1:[[1,0.5],[2,3]]`. Non-finite values are left out. A writer
   writes each value with 17 significant digits, so it reads back as the same double (hosts compare saved states byte
   for byte to see whether a plug-in changed). A reader MUST accept any whitespace and number form JSON allows, skip
   unknown or read-only ids, and clamp values to each parameter's range. A host applies the values before activating
   the plug-in, or as edits on the audio thread.
3. A host MUST NOT store a state taken while host edits are still on their way to the plug-in as if it held them: it
   waits for them, applies them to the saved data, or keeps the state marked unsaved.
4. A host restores a state before activating the plug-in when it can.

## 8. Presets

1. **Bundled presets.** A plug-in MAY offer its own presets through `clap.preset-discovery`, with locations of kind
   `CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN`, and load them through `clap.preset-load`. A host lists only the presets
   that name the plug-in or name none. A host MAY also support `CLAP_PRESET_DISCOVERY_LOCATION_FILE`.
2. **INIT.** A host MAY offer a preset that sets every parameter to its default.
3. **User presets.** One library per plug-in id, shared by every app on the stick and by every project:
   - folder: `<shared>/Presets/Plugins/<id-hash>/`, where `<id-hash>` is the SHA-256 of the plug-in id's UTF-8 bytes
     in lowercase hexadecimal (64 characters);
   - file: `p-<name>.preset`;
   - content: a JSON object `{"version": 1, "pluginId": "<id>", "state": "<state>"}`, where `<state>` is the
     `clap.state` bytes in base64 (RFC 4648 section 4, with padding), or the `params-v1:` text of section 7.2 as it
     is;
   - names: 1 to 64 characters and at most 220 bytes of UTF-8; no control characters (below U+0020, and U+007F);
     none of `/ \ : * ? " < > |`; not starting with `.`; not ending with a space or `.`. Names are compared without
     regard to case (FAT32), so `Lead` replaces `LEAD`, and a host asks before it replaces a preset;
   - a host writes the file atomically (write a temporary file in the folder, then rename it over the name);
   - a host refuses a file whose `version` is not 1, whose `pluginId` is not the plug-in's, or whose `state` is empty or
     not valid, and says so; it never applies part of it.
4. Loading a user preset is loading its state (section 7).

## 9. The plug-in's screen

A plug-in MAY draw its own picture in the host's page body through the `org.sixteen.screen` extension. The plug-in
never gets `clap.gui` on the unit. Two versions exist; their headers are in `include/sixteen/`.

1. **Version 2**, `org.sixteen.screen/2` (`screen.h`): sized structs; a preferred canvas size that the host clamps
   (default and largest 780 x 285, smallest side 32); `render` returns dirty rectangles (up to 16); the host renders
   only when the plug-in asks (`org.sixteen.screen-host/2` `request_redraw`, any thread), after an input the plug-in
   consumed, or for a new canvas, and throttles redraws under audio load; touch and the big selector knob; the
   encoders follow `clap.remote-controls` (6.2).
2. **Version 1**, `org.sixteen.screen/1` (`screen-v1.h`, frozen): a fixed 780 x 285 canvas; `render` returns whether
   anything changed; the host calls it at its frame rate while the page is open; touch and the selector; `knobs()`
   names the six encoders' parameters (6.3).
3. A host SHOULD support both versions and MUST use version 2 when a plug-in offers both. A plug-in SHOULD implement
   version 2 with `clap.remote-controls`, and MAY also implement version 1 so that hosts without version 2 show its
   page.
4. Pixels are 32-bit `0xAARRGGBB`, straight alpha. Every call of the extension is on the host's main thread, except
   `request_redraw`.
5. A host shows the canvas 1:1 in pixels on the unit (780 x 285 in the body below the status row and the context
   bar), maps touches inside it to canvas pixels, and keeps its own header and knob strip around it.
6. A host without the extension, or for a plug-in without it, shows its own parameter page.
7. A host MUST NOT call `render` after `on_close` until the next `on_open`.

## 10. Threads and lifecycle

A host follows the thread and state rules of the CLAP 1.2 headers. In particular:

1. `clap_entry.init` and `deinit`: once per loaded library per process, in pairs, whatever number of instances, scans,
   copies and hosts use it.
2. `activate`, `deactivate`, state, preset, parameter-info calls and the screen: the main thread. `start_processing`,
   `process`, `stop_processing` and `reset`: the audio thread. `start_processing` comes before the first `process`
   after `activate`; `stop_processing` before the plug-in sleeps, is taken out of the engine or is deactivated.
3. `params.flush`: on the audio thread while the plug-in is active, on the main thread only while it is not.
4. A plug-in whose `start_processing` fails gets no `process` call until it is activated again. A host still delivers
   its parameter edits by `flush` and says once that it could not start.
5. A plug-in MUST NOT block, allocate without bound or wait on the main thread inside `process`.

## 11. Sleep

1. A host MAY stop calling `process` when the plug-in returns `CLAP_PROCESS_SLEEP`, or returns
   `CLAP_PROCESS_CONTINUE_IF_NOT_QUIET` or `CLAP_PROCESS_TAIL` and its output is quiet and no note is held. A plug-in
   that returns `CLAP_PROCESS_CONTINUE` MAY be put to sleep after about 5 seconds of quiet output with no note held.
2. A host wakes a plug-in for a note, a parameter edit, a state or preset load, `request_process`, the transport
   starting, or (an effect) input that is not silent.

## 12. BYPASS

1. While an instrument is bypassed it is not heard and gets no notes. The first block under BYPASS chokes what it
   holds (4.6). Its parameter edits still reach it.
2. A bypassed effect is not heard; a host crossfades in and out of BYPASS over about one block.

## 13. Versions of this standard

1. This document has a version (`major.minor`). A minor version only adds; a major version may change rules.
2. An extension id never changes meaning. A changed extension gets a new id (`org.sixteen.screen/1`, `/2`, ...).
3. A host MUST ignore extensions it does not know, and a plug-in MUST work without any optional extension the host
   does not offer.
4. Changes are proposed by pull request to this repository, with the reason and the hosts and plug-ins affected.
