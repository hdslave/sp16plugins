# Changelog

## 0.2 (unreleased)

- The conformance kit ([conformance/](conformance/README.md)), built to the SPEC 0.2 rules:
  - `sixteen-conformance.clap`, a strict test plug-in (four plug-ins in one file) that records every host call,
    checks it against the SPEC and reports what the host broke through a test-only `sixteen_conformance_report()`
    (`conformance/include/sixteen/conformance.h`);
  - `sixteen-check`, a strict host that drives each plug-in of a `.clap` by the SPEC and reports by section, with
    `--unit` for the binary rules of SPEC 1.2 and 1.3;
  - self-tests: the checker passes the strict plug-in; broken variants of it fail their sections; a broken host's
    breaches show in the strict plug-in's report;
  - CMake builds for macOS, Linux and the unit (`cmake/sp16-unit.cmake`).
- The CLAP 1.2.9 headers in `third_party/clap/` (unmodified, MIT).
- SPEC 7.2: a `params-v1:` writer writes each value with 17 significant digits.

## 0.1 (2026-11-28, draft)

- The standard (SPEC.md): binary, shared folders, audio, notes, transport, parameters and encoders, state
  (`params-v1:`), presets (the user-preset file format), the screen extension, threads, sleep, BYPASS, versioning.
- `include/sixteen/screen.h` (`org.sixteen.screen/2`, from freesp16's plug-in SDK) and
  `include/sixteen/screen-v1.h` (`org.sixteen.screen/1`, frozen).
