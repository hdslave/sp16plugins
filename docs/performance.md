# Performance

How to keep a plug-in inside the unit's audio budget, and how to find out whether it is. The thread rules are in
SPEC 10 (Threads and lifecycle), sleep in SPEC 11 (Sleep).

## The budget

- The unit's processor is a 32-bit ARMv7-A Cortex-A9 with NEON, the target of the template's toolchain file. It is
  far slower than the desktop you develop on, so the desktop says nothing about whether a plug-in fits.
- Audio runs at 44.1 kHz in blocks of up to 64 frames (SPEC 3, Audio). A 64-frame block lasts 64 / 44100 s =
  1.45 ms, and that time is shared with the whole host app: its sequencer, its sampler, every other track and every
  other plug-in. Your plug-in gets a part of it, not all of it, and a block that finishes late is heard as a click
  or a dropout.
- What counts is the worst block, not the average: the block where eight voices start at once, or where every
  filter retunes.

## Rules for `process`

`process` (and `flush` while active) runs on the audio thread. In it, never:

- **allocate or free memory** (`new`, `malloc`, a growing `std::vector`, `std::string`, `std::function` that
  allocates). Size everything when the plug-in is created or activated. The template's voices, buffers and event
  queue are fixed arrays.
- **lock or wait**: no mutex the main thread also takes, no condition variable, no waiting for the main thread.
  Share values through atomics, and send messages through a fixed ring with one writer and one reader, like the
  template's queue of screen edits.
- **touch files or the network, or log.** CLAP allows `clap.log` from any thread, but it is I/O. Load samples and
  tables on the main thread before activation or in `activate`.
- **call into the host** except through the event lists and the calls meant for any thread, such as
  `request_process` and the screen's `request_redraw`.

Allocate in `activate`, not in `create` or `init`: hosts may create instances that are never activated, only to read
their parameters or load a state (SPEC 3.7).

## Making the work smaller

- **Do expensive maths less often, but by frames.** `tan`, `pow` and `exp` are slow next to a multiply. The template
  retunes each voice's filter and vibrato every 16 frames of that voice (`kControlFrames`) and the effect's filter
  only while its cutoff or resonance glides. Never tie such a rate to the block: block sizes vary.
- **Use `float`** in the inner loops: NEON works on single-precision floats only. Keep `double` for values that
  accumulate over a long time, such as a song position.
- **Avoid denormals.** A filter or reverb that decays towards zero passes through tiny "denormal" numbers, which
  many processors handle far more slowly than ordinary ones. When the input is silent and the state is tiny, set it to zero, as the
  template's effect does before it sleeps (`SvfState::quiet` and `clear`). Another way is to switch the FPU's
  flush-to-zero mode on for your `process` and restore it after, since the thread belongs to the host.
- **Sleep.** Return `CLAP_PROCESS_SLEEP` when you are silent with no voice and nothing gliding. The host then stops
  calling `process` until a note, an edit, a transport start or (for an effect) input arrives. Make sure the sound is
  the same whether you slept or not: the checker compares both.
- **Let the compiler help.** The template builds in CMake's Release mode by default (`-O3`), and the toolchain file
  enables NEON. GCC uses NEON for float loops only with `-ffast-math` or
  `-funsafe-math-optimizations`, because NEON flushes denormals and is not fully IEEE 754. If you try those flags,
  measure before and after, and run the checker again: they can change your output.

## Measuring

1. **On the desktop, first.** Write a small host loop that activates your plug-in and renders a minute of the worst
   case you can think of (all voices, every parameter moving) in 64-frame blocks, and time it. The kit's host core in
   `conformance/host/kit_host.h` gives you the pieces. The number is not the unit's, but it tells you whether a change
   made your plug-in faster or slower, and by how much.
2. **On the unit.** Play the worst case on the unit, with the other tracks you expect next to it, and listen for
   clicks and dropouts; if your host app shows the audio load, watch it too. Leave room: a plug-in that only just
   fits alone will not fit in a full project.

Do not judge speed under `qemu-arm` on a desktop: it emulates the instructions, not the unit's timing.

## Memory

The unit's memory is shared with the host app and every other plug-in. Keep tables and buffers to what you need, load
large data once per instance in `activate`, and free it in `deactivate` or `destroy`.
