# Performance

How to keep a plug-in inside the unit's audio budget and measure the result. See [the spec's audio buffer rules](../SPEC.md#3-audio),
[thread rules](../SPEC.md#10-threads-and-lifecycle), and [sleep rules](../SPEC.md#11-sleep).

## The budget

The SP-16's NXP i.MX 6Quad has four 32-bit Cortex-A9 cores with ARMv7-A NEON. Each core has 32 KiB of L1 data
cache and 32 KiB of L1 instruction cache. The cores share 1 MiB of L2 cache. Keep frequently used voice state and
tables compact, and lay out data the hot loop reads together in contiguous arrays. [NXP data sheet](https://cache.nxp.com/docs/en/data-sheet/IMX6DQCEC.pdf#page=5)

At 44.1 kHz, 64 frames of audio last about 1.45 ms. The host shares that time among the sequencer, sampler,
mixer and plug-ins. Budget for one core per plug-in callback. With adaptive DSP enabled, DriftOS groups tracks
that share a plug-in binary on one DSP thread and runs any same-binary send or master insert after those
tracks finish. It does not expose the CLAP thread pool.
[DriftOS audio settings](https://github.com/hdslave/DriftOS/blob/b7a419b8b5700136f8aabdd84d8534d232e061ae/README.md#L866-L895) ·
[DriftOS CLAP extensions](https://github.com/hdslave/DriftOS/blob/b7a419b8b5700136f8aabdd84d8534d232e061ae/src/plugin/clap/HostImpl.cpp#L255-L297)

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

- **Do expensive maths less often.** Cache coefficients and recalculate by sample count or when the parameter changes.
  The template updates each voice's filter and vibrato every 16 frames of that voice (`kControlFrames`). This keeps
  the result consistent when a host splits a block.
- **Use `float` in hot loops.** Cortex-A9 NEON can operate on four floats in a 128-bit vector. Keep `double` where
  the precision matters, such as an accumulated song position.
- **Sleep when the output will stay quiet.** Once voices, tails and pending changes have settled, return
  `CLAP_PROCESS_SLEEP`. The checker compares sleep and wake against continuous processing.

## Worked NEON example

Apply a constant gain to one planar channel for one span. The vector loop processes four samples at a time at
the buffer's natural float alignment. The last loop handles up to three remaining samples and serves as the
portable implementation on builds without NEON. Exact input/output aliasing works because each group is loaded
before its result is written. This is suitable for a declared in-place port pair.

```cpp
#include <cstdint>

#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

void applyGain(const float* input, float* output, std::uint32_t frames, float gain)
{
    std::uint32_t frame = 0;
#if defined(__ARM_NEON)
    const float32x4_t gains = vdupq_n_f32(gain);
    for (; frames - frame >= 4; frame += 4)
    {
        const float32x4_t samples = vld1q_f32(input + frame);
        vst1q_f32(output + frame, vmulq_f32(samples, gains));
    }
#endif
    for (; frame < frames; ++frame)
        output[frame] = input[frame] * gain;
}
```

For a 12-frame block with a gain event at frame 5, apply the old gain to frames 0–4 and the new gain to frames
5–11. Pass each channel's pointer plus the span's starting offset. Run the same test with splits that leave
one, two and three samples after the last vector. A stereo plug-in applies this loop to each channel. For a
feedback filter, consecutive samples depend on one another. Vectorize across independent channels, voices or
filter instances when their state can be packed efficiently.

To inspect the example, save it as `gain.cpp` and build it with the unit toolchain. Look for `vld1.32`,
`vmul.f32` on a vector register, and `vst1.32` in the four-sample loop.

```sh
arm-linux-gnueabi-g++ -O3 -march=armv7-a -mtune=cortex-a9 -mfpu=neon -mfloat-abi=softfp -c gain.cpp -o gain.o
arm-linux-gnueabi-objdump -d gain.o
```

Compare against the scalar result with normal finite samples at every span length from 1 to 64 and with
offset pointers and in-place buffers. For an ARM scalar reference, build the example with `-U__ARM_NEON`
to select its scalar path. For a real plug-in, also compare renders with meaningful automation and with
different block splits. Run the conformance checker on the finished binary.

## Floating-point behavior

ARMv7 NEON arithmetic flushes subnormals to zero, rounds to nearest and uses a default NaN. Scalar VFP honors
the thread's floating-point control register (FPSCR), including its rounding and flush-to-zero settings. DriftOS
enables flush-to-zero on its DSP threads. For other hosts and test harnesses, handle either setting. If the
plug-in changes the thread's floating-point controls, save them on entry and restore them on every return,
for example with a scoped guard. This matters in the gain example because with scalar flush-to-zero off,
subnormal results may survive in the scalar remainder. [Cortex-A9 NEON manual, FPSCR](https://documentation-service.arm.com/static/5e8e176afd977155116a3c45#page=25) ·
[DriftOS DSP thread setup](https://github.com/hdslave/DriftOS/blob/b7a419b8b5700136f8aabdd84d8534d232e061ae/src/base/threads/Spawn.cpp#L20-L42)

For filters and reverbs, test how the state decays with very quiet inputs and long tails. Run the scalar and
NEON paths with flush-to-zero on and off, and check the tail and sleep/wake behavior. If you clear tiny state,
do it after the input and tail are quiet enough for the algorithm to go idle. A scalar path can preserve the
caller's floating-point behavior where the kernel needs gradual underflow or a different rounding mode.

The unit toolchain enables NEON, and explicit intrinsics work with the template's default Release flags. GCC
requires relaxed floating-point rules (`-funsafe-math-optimizations` or `-ffast-math`) to auto-vectorize
ARMv7 float operations into NEON. If you experiment with those flags, start with the DSP file under test and
compare audio, including tails and event timing, before using them more widely. [GCC ARM options](https://gcc.gnu.org/onlinedocs/gcc/ARM-Options.html)

## Measuring

### Isolate the plug-in

Use a small host to time `process()` with a fixed preset, event stream and block sizes. The kit's
[host core](../conformance/host/kit_host.h) provides the CLAP setup. Exercise steady notes, simultaneous
note starts or steals, dense parameter events, and a release into silence. Keep the input and reference
render so the next build can repeat the comparison.

Measure every bundled preset, not only the default (SPEC 10.8): one with long releases, unison or a second oscillator
can cost several times as much. Hold or retrigger enough notes to reach the voice limit, wait for the release tails to
overlap, then strike a full chord in one block.
Record the mean, the 99.9th percentile and the worst callback for each preset: the mean decides how much room is left
for the other tracks, the worst one whether the chord crackles. Publish the heaviest preset's cost with the release.

If a preset is too heavy, make the code cheaper without changing its sound, or lower that preset's voices before its
first release. A lower-cost mode added later stays off by default and in every state and preset saved without it, so
that existing work sounds the same.

A desktop run can expose regressions on that desktop. Cortex-A9 QEMU can exercise the ARM binary and count
guest instructions, as in [Reverie's callback benchmark](https://github.com/hdslave/hdslave-Reverie-Synth/blob/003f9ee/docs/sp16-software-map.md#reproduce-the-comparison).
Measure elapsed time on the physical SP-16 for hardware headroom.

### On-unit A/B

1. **Save a fixed workload.** Use a project with a passage that can repeat for at least a minute. Include a
   busy pattern of simultaneous notes or retriggers, automation, and a quiet section long enough to hear the
   release. For an effect, use a fixed input sample or sequence. Include the sample tracks and other effects
   that would normally play alongside it. Use the same project, preset, and event timing for each run.
2. **Fix the setup.** Record the host revision, the two plug-in builds (SHA-256), sample rate, negotiated
   period size and count, output routes, and DSP scheduling settings. Change only the plug-in build. Relaunch
   between runs and use the same warm-up and playback duration. Repeat baseline, candidate, then baseline.
   Run that sequence with the plug-in panel closed and again with the same panel page open.
3. **Collect the log.** For DriftOS, set `audio_diagnostics=1` in the
   [stick configuration](https://github.com/hdslave/DriftOS/blob/b7a419b8b5700136f8aabdd84d8534d232e061ae/README.md#L876-L885)
   for each run. Exit via **UTILITY › SYSTEM › EXIT TO BOOTMENU** to write the timing summary. Copy the
   [app log](https://github.com/hdslave/DriftOS/blob/b7a419b8b5700136f8aabdd84d8534d232e061ae/docs/core3-ab.md#run-the-comparison)
   after each run, including the startup and shutdown lines. For another host, collect its equivalent counters.
4. **Compare timing and playback.** Record the number of measured periods, engine callback p99, p99.9 and
   maximum in microseconds, period-ready-to-write peaks, minimum MAIN queue depth, and underruns or
   recoveries on the routes used. Record any audible gaps and whether either baseline run showed them.
   The engine callback includes all tracks and effects. Compare period-ready time against the actual
   codec period in the log (about 1451 µs for 64 frames at 44.1 kHz), alongside queue depth and underruns.

From the DriftOS checkout, run its [log summarizer](https://github.com/hdslave/DriftOS/blob/b7a419b8b5700136f8aabdd84d8534d232e061ae/tests/bench/bench_sp16_codec.py)
for period-ready times, MAIN queue depth, xruns and route counters. Read the engine callback timings in the full log.

```sh
python3 tests/bench/bench_sp16_codec.py baseline.log candidate.log baseline-repeat.log
```

Treat a result close to the variation between baseline runs as inconclusive. A faster isolated callback can
still coincide with late audio in the full project, so keep both measurements with the build.

## Memory

The host and all plug-in instances share the unit's memory. Keep per-instance buffers to the sizes the DSP
needs. Allocate them in `activate` and release them in `deactivate` or `destroy`. Share immutable tables where
their lifetime can be managed safely across instances.
