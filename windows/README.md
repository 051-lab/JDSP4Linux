# Windows APO Port Status

This tree is the first gated implementation milestone for a Windows 11 x64
community APO port of JDSP4Linux. It is not a Windows release and does not
install an APO on an endpoint.

## Completed Gate: Windows DSP Core

`core-validation` builds the vendored JamesDSP C engine with MSVC and runs
deterministic offline cases for bypass, gain, tone EQ, GraphicEQ, compressor,
convolver, reverb, stereo/tube effects, DDC, LiveProg, and two simultaneous
prepared DSP instances.

## Blocked Gate: Render APO

`apo` builds `JamesDspApo.dll`, a minimal render system-effects APO scaffold:

- x64 Windows SDK `CBaseAudioProcessingObject` implementation;
- one stereo IEEE `float32` input/output connection;
- a fixed audible `-6 dB` effect with `IAudioSystemEffects3` enable/bypass;
- versioned system-effects initialization support for the Windows audio
  engine's endpoint-effects contract;
- a realtime processing loop with no allocation, logging, file I/O, parsing,
  Qt interaction, or waiting;
- a smoke test that executes enabled processing and bypass in memory.

`endpoint-tool` builds a read-only render endpoint inspector. It reports
visible Windows FX association properties and probes whether each endpoint
supports stereo shared-mode IEEE `float32` at its mix rate. Because FX
properties may not be visible through the endpoint property-store API, it also
captures each existing endpoint `FxProperties` registry subtree as typed raw
bytes. It intentionally sets `registrationMutationEnabled` to false and does
not change endpoint state.

The endpoint tool also generates a dry-run attachment assessment for a
selected endpoint. That manifest includes a deterministic FX-state
association fingerprint, full restore evidence with a diagnostic full-tree
fingerprint, and a non-overwriting composite-EFX strategy assessment. Its
verification command detects association-state drift before a future
experiment without depending on volatile driver settings. No write-capable
path is enabled: supported deployment is still driver-associated and an
experimental attachment mechanism is not yet validated.

See `DEPLOYMENT_GATE.md` for the supported-model boundary and the executed
endpoint experiment result.

`activation-experiment` contains componentized APO/driver-extension `.inx`
templates plus a mutation-disabled preflight runner and guarded staged
activation/recovery runner. It was exercised on the recoverable
`Steam Streaming Speakers` endpoint and has since restored that endpoint. WDK
validation and unsigned catalog generation pass for a materialized
software-backed candidate package. Its
`SignEphemeral` action also passes: it generates a file-only short-lived
development certificate and signs both catalogs without importing trust state
or staging a package.

A separate staged-activation runner provides guarded, journaled certificate
trust, package staging, interface cleanup, and controlled endpoint-recreation
recovery for that candidate. The test-signed package was installed after a
reboot on `Steam Streaming Speakers`: component association was established,
but a shared-mode probe captured unchanged audio rather than the minimal
APO's expected `-6 dB` gain. Uninstall also left association values copied
into the audio-service-owned MMDevice store, requiring recreation of the
controlled endpoint from its original Valve driver package for full cleanup.

The controlled endpoint is restored to its original association fingerprint,
the Audio4Linux packages and temporary trust entries are removed, and BCD now
records `testsigning No` pending a final reboot. Because realtime playback was
not demonstrated and uninstall-only restoration did not pass, the Qt
controller port is not started under this APO track.

## Current Blocker For Full DSP In The APO

The vendored engine is usable offline on Windows, but its current float entry
point is not ready for direct realtime use in an APO. `pfloat32` can reallocate
when an input block grows and invokes convolution refresh logic whenever the
buffer frame count changes. Windows audio callbacks may deliver varying frame
counts, so the full DSP chain remains outside `APOProcess` until a prepared
fixed-capacity process path or equivalent safe host is implemented and tested.

The Qt controller port should not begin unless a future APO spike resolves
both callback execution/measurement and nondestructive endpoint restoration.
