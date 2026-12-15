# Windows Core Validation Gate

This target proves that the vendored JamesDSP core can be built and exercised
on Windows before a Windows Audio Processing Object (APO) is implemented.
It intentionally has no Qt or audio endpoint dependencies.

## Build

From a Visual Studio developer PowerShell:

```powershell
cmake -S windows/core-validation -B build/windows-core-validation -G "Visual Studio 17 2022" -A x64
cmake --build build/windows-core-validation --config Release
ctest --test-dir build/windows-core-validation -C Release --output-on-failure
```

The test synthesizes stereo audio and validates bypass, gain, tone EQ,
GraphicEQ, compressor, convolver, reverb, stereo/tube modeling, DDC, and
LiveProg processing. It also creates two core instances simultaneously as a
first check for the state-swap strategy required by an APO.

## Gate Criteria

- An x64 MSVC release build completes.
- All validation scenarios return finite output and expected audible changes.
- The dual-instance scenario completes without shared-state failure.
- Realtime audit findings in `../REALTIME_AUDIT.md` are addressed by the APO
  architecture; passing this offline test alone does not make the core safe
  for `APOProcess`.
