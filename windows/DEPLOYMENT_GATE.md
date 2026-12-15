# Render APO Deployment Gate

## Supported Model

Microsoft documents system-effects APO association as part of audio-device
driver/component registration. For Windows 10 release 1803 and later,
`PKEY_CompositeFX_EndpointEffectClsid` identifies multiple endpoint effects
in a `REG_MULTI_SZ`; its documented example is an INF `HKR,FX\0` registration
entry, not an application-owned global endpoint installer.

This project therefore treats direct MMDevice `FxProperties` modification as
an experimental compatibility test only. It is not enabled in the development
tool and must not become a public installation mechanism without successful
recovery and compatibility testing.

## Implemented Prerequisites

`endpoint-tool` now provides:

- read-only endpoint enumeration and stereo shared-mode `float32` probing;
- byte-exact snapshots of each endpoint `FxProperties` subtree;
- a diagnostic full-tree fingerprint and a stable association-value
  fingerprint to reject a stale attachment plan without depending on
  vendor-managed volatile state;
- a dry-run selected-endpoint assessment that proposes only a composite-EFX
  append/create strategy;
- refusal when a candidate would replace an existing single endpoint effect.

`activation-experiment` contains componentized INF templates, artifact
signing/preflight tooling, and a guarded staged activation runner for an
explicitly selected recoverable endpoint.

WDK `10.0.26100.6584` has been installed on the development machine. A
materialized package targeting the software-backed `Steam Streaming Speakers`
device (`ROOT\SteamStreamingSpeakers`) passes `InfVerif`, and `Inf2Cat`
generates unsigned catalogs when run from a Windows-local output directory.
Catalog signing is exposed only as an artifact operation requiring an explicit
existing certificate thumbprint, or as `SignEphemeral`, which creates a
short-lived certificate file in the package output directory. The ephemeral
path signs and identifies both catalog signers successfully without importing
the certificate into a trust store or staging/installing either package.

The separate staged-activation runner implements the first machine-affecting
step. It requires elevation, explicit acknowledgement flags, current
association-fingerprint validation, and already-enabled Windows test-signing
before importing the development certificate or invoking `pnputil`. It
journals each certificate/package mutation and implements corresponding
package removal, certificate removal, topology-interface cleanup, endpoint
recreation recovery, and association-fingerprint verification. A companion
test-signing helper journals and restores the original BCD state.

The staged runner also exposes `ValidateInstalled`, a read-only post-install
gate requiring both experiment packages, the temporary certificate trust
entries, and a live endpoint assessment reporting the JamesDSP CLSID in the
composite EFX list before playback testing begins.

On the current Windows 11 development host, the active `Speaker (Realtek(R)
Audio)` endpoint already contains a two-entry composite endpoint-effects list.
The dry-run assessment preserves those entries and would append JamesDSP only
as a future experiment. An endpoint exposing a legacy single EFX entry was
correctly refused.

## Executed Gate Result

On May 25, 2026, the signed development package was tested after a
test-signing reboot on the software-backed `Steam Streaming Speakers`
endpoint:

1. The extension-created APO child enumerated as `SWC\A4L&CID_JDSP_EFX`;
   binding the component package after child creation produced a started
   `AudioProcessingObject` device from the Audio4Linux package.
2. Topology-interface registration caused the expected JamesDSP CLSID to
   appear in the selected endpoint's composite endpoint-effects association.
3. A WASAPI shared-mode render/loopback probe submitted a `0.2` peak and
   captured `0.199996`; the minimal APO's fixed `-6 dB` path would have
   yielded about `0.100237`. This observation is not alone proof of callback
   ordering, but it provides no evidence that the APO processed playback.
4. Package and certificate removal did not clear copied MMDevice association
   values. Exact topology-interface cleanup was safe, but the audio-owned
   MMDevice store retained the copied values until the controlled Steam
   endpoint was recreated from its exported original Valve driver package.
5. After recreation, the active endpoint matched the original association
   fingerprint `3858e54119470044`, no JamesDSP CLSID remained under the
   endpoint/interface stores, and no Audio4Linux packages or development
   certificate trust entries remained. BCD was restored to `testsigning No`;
   a final reboot is required to exit the booted test-signing session.

## Gate Decision

The render-APO product track does not advance to the Qt controller port.
Although componentized registration can be applied to the test endpoint, this
spike did not demonstrate audio processing and did not show uninstall-only
restoration suitable for a community installer. Further APO work must first
establish reliable callback execution/measurement and a non-destructive
endpoint restoration strategy.

## Next Diagnostic

`JamesDspApo.dll` now exposes the TraceLogging provider
`Audio4Linux.JamesDspApo` (`{f23d0f61-5461-4c6a-9f28-470d6f100e7a}`) for
non-realtime lifecycle events. A smoke-test trace proves the provider emits
class-factory, construction, initialization, effect-control, and destruction
events. The next selected-endpoint experiment should collect that provider
while playback starts; this will separate registration failure from successful
APO load with later processing or measurement failure.

## Primary References

- Microsoft, *Implementing Audio Processing Objects*:  
  <https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-audio-processing-objects>
- Microsoft, *PKEY_CompositeFX_EndpointEffectClsid*:  
  <https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/pkey-compositefx-endpointeffectclsid>
- Microsoft SYSVAD APO sample:  
  <https://github.com/microsoft/Windows-driver-samples/tree/main/audio/sysvad/APO>
