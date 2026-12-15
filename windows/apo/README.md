# JamesDSP Render APO Spike

This directory contains the gated Windows Audio Processing Object spike. It is
not an installer and must not yet be associated with a playback endpoint.

## Scope

- `JamesDspApo.dll` is an x64 system-effects APO scaffold using the Microsoft
  `CBaseAudioProcessingObject` API without ATL.
- The callback accepts one stereo IEEE `float32` stream and applies a fixed
  `-6 dB` gain when its reported system effect is enabled.
- `IAudioSystemEffects3` provides effect discovery and master enable/bypass
  control without allocations, logging, file access, or synchronization in
  `APOProcess`.
- A TraceLogging ETW provider records non-realtime COM/APO lifecycle events
  such as class-object creation, object construction/destruction,
  initialization payload/result, and system-effect control calls. `APOProcess`
  remains uninstrumented.
- `Initialize` accepts the versioned `APOInitSystemEffects`,
  `APOInitSystemEffects2`, and Windows 11 `APOInitSystemEffects3` structures
  supplied by the audio engine.
- Unsupported formats are rejected during format negotiation rather than
  being processed as if supported.

The full JamesDSP processing routine is intentionally not called from
`APOProcess`. Its current float processing path can perform block-size refresh
work from the processing call when the engine supplies a different frame
count; that behavior must be removed from the callback path or validated under
a prepared-state host before realtime DSP effects can be enabled.

## Build And Smoke Test

From a Visual Studio 2022 x64 developer PowerShell:

```powershell
cmake -S windows/apo -B build/windows-apo -G "Visual Studio 17 2022" -A x64
cmake --build build/windows-apo --config Release
ctest --test-dir build/windows-apo -C Release --output-on-failure
```

## APO Load Telemetry

Provider:

- Name: `Audio4Linux.JamesDspApo`
- GUID: `{f23d0f61-5461-4c6a-9f28-470d6f100e7a}`

For a local smoke-test proof:

```powershell
$traceDir = "$env:TEMP\JamesDspApoTraceProof"
New-Item -ItemType Directory -Path $traceDir -Force | Out-Null
logman start JamesDspApoSmokeTrace `
  -p '{f23d0f61-5461-4c6a-9f28-470d6f100e7a}' 0xFFFFFFFF 0x5 `
  -o "$traceDir\smoke.etl" -ets
build/windows-apo/Release/apo_smoke_test.exe `
  build/windows-apo/Release/JamesDspApo.dll
logman stop JamesDspApoSmokeTrace -ets
tracerpt "$traceDir\smoke.etl" -of CSV -o "$traceDir\smoke.csv" -y
Select-String "$traceDir\smoke.csv" `
  -Pattern 'DllGetClassObject|ApoConstructed|InitializeBegin|InitializeEnd'
```

The next endpoint experiment should start an ETW session before installing or
playing audio, then inspect whether `audiodg.exe` emits `DllGetClassObject`,
`ApoConstructed`, and `InitializeEnd`. Absence of those events means Windows
did not load the APO. Presence of those events with unchanged loopback output
means the failure is later in enablement, processing-mode negotiation, or
measurement ordering.

## Gate Still Open

The companion `../endpoint-tool` target can enumerate format support and
visible FX associations without modifying an endpoint. Before endpoint
installation is added, this DLL must receive:

- a positive endpoint-load trace from `audiodg.exe` on a disposable or
  recoverable Windows 11 endpoint;
- callback or measurement evidence proving the fixed `-6 dB` processing path
  affects shared-mode playback;
- a JamesDSP host strategy that avoids block refresh, parsing, locks, and
  allocation in the processing thread.
