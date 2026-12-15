# Controlled Activation Experiment Scaffold

This directory contains the controlled render-APO experiment tooling. The
package materializer remains mutation-disabled; the separate staged activation
runner performs only explicitly acknowledged development install and recovery
operations on a selected recoverable endpoint. It is not a public installer.

## Package Templates

`package/ComponentizedJamesDspApo.inx` models the componentized
`AudioProcessingObject` package documented by Microsoft. It registers
`JamesDspApo.dll` as an in-process COM EFX APO and records the same connection
and flag properties exposed by `JamesDspApo.cpp`. Both package templates are
restricted to the Windows 11 x64 target (`NTamd64.10.0...22000`).

`package/JamesDspAudioExtension.inx` models the owning audio-driver extension
side of the association. It deliberately contains placeholders for:

- the hardware ID of a recoverable audio device owned for testing;
- the full existing composite EFX list that must be preserved before adding
  the JamesDSP CLSID.

These remain `.inx` templates because they must be bound to a deliberately
selected test driver and signed before staging. The WDK is available for
static INF validation and catalog/signing work; no installation is performed
by this scaffold.

## Preflight Runner

Generate a dry-run endpoint manifest with `endpoint-tool`, then validate it:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File windows/activation-experiment/Invoke-JamesDspEndpointExperiment.ps1 `
  -Action Validate `
  -ManifestPath build/windows-endpoint-tool/realtek-attachment-plan.json `
  -EndpointInspectorPath build/windows-endpoint-tool/Release/jamesdsp_endpoint_inspector.exe `
  -ReportPath build/windows-endpoint-tool/activation-preflight.json
```

Validation checks the association precondition fingerprint again, confirms the
selected strategy preserves composite EFX entries, and reports unresolved
package or toolchain prerequisites. The full `FxProperties` backup is retained
for recovery evidence, but its diagnostic tree fingerprint is not an apply
precondition because vendor-managed volatile values can change normally.

Once a recoverable backing audio-device hardware ID has been selected, create
resolved package inputs without installing them:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File windows/activation-experiment/Invoke-JamesDspEndpointExperiment.ps1 `
  -Action Materialize `
  -ManifestPath build/windows-endpoint-tool/steam-attachment-plan.json `
  -EndpointInspectorPath build/windows-endpoint-tool/Release/jamesdsp_endpoint_inspector.exe `
  -HardwareId 'ROOT\SteamStreamingSpeakers' `
  -OutputDirectory build/windows-activation-experiment/steam `
  -ReportPath build/windows-activation-experiment/steam/materialize-report.json
```

This substitutes only verified association data and copies the already built
DLL into a package input directory, then executes WDK `InfVerif` on both
generated INF files. It does not stage, sign, or install any driver.

For catalog generation, use a local Windows output path. `Inf2Cat` normalizes
the WSL UNC path casing and cannot reopen DLLs stored on the case-sensitive
Linux filesystem:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File windows/activation-experiment/Invoke-JamesDspEndpointExperiment.ps1 `
  -Action Materialize `
  -ManifestPath build/windows-endpoint-tool/steam-attachment-plan.json `
  -EndpointInspectorPath build/windows-endpoint-tool/Release/jamesdsp_endpoint_inspector.exe `
  -HardwareId 'ROOT\SteamStreamingSpeakers' `
  -OutputDirectory "$env:TEMP\JamesDspApoSteamPackage" `
  -GenerateCatalogs
```

`-Action Apply` and `-Action Restore` are present to define the experiment
interface, but they fail deliberately. No registry write or package install
implementation exists until componentized packaging and recovery testing can
be performed on a disposable or recoverable playback device.

## Catalog Signing Boundary

Once an appropriate development code-signing certificate already exists,
catalogs may be signed without installing the driver:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File windows/activation-experiment/Invoke-JamesDspEndpointExperiment.ps1 `
  -Action Sign `
  -ManifestPath build/windows-endpoint-tool/steam-attachment-plan.json `
  -EndpointInspectorPath build/windows-endpoint-tool/Release/jamesdsp_endpoint_inspector.exe `
  -HardwareId 'ROOT\SteamStreamingSpeakers' `
  -OutputDirectory "$env:TEMP\JamesDspApoSteamPackage" `
  -CertificateThumbprint '<existing-code-signing-certificate-thumbprint>'
```

This action requires an explicit existing certificate. It does not create or
trust certificates, enable Windows test-signing, or stage packages through
`pnputil`.

For an artifact-only signing proof, generate a short-lived certificate directly
in the package output directory and sign both catalogs without importing it
into a certificate store:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File windows/activation-experiment/Invoke-JamesDspEndpointExperiment.ps1 `
  -Action SignEphemeral `
  -ManifestPath build/windows-endpoint-tool/steam-attachment-plan.json `
  -EndpointInspectorPath build/windows-endpoint-tool/Release/jamesdsp_endpoint_inspector.exe `
  -HardwareId 'ROOT\SteamStreamingSpeakers' `
  -OutputDirectory "$env:TEMP\JamesDspApoSteamSignedArtifacts" `
  -ReportPath "$env:TEMP\JamesDspApoSteamSignedArtifacts\sign-report.json"
```

`SignEphemeral` emits an encrypted development `.pfx` and its public `.cer`
next to the signed catalogs. Unless `-EphemeralPfxPassword` is supplied, the
PFX password is generated for that invocation and deliberately not retained.
This proves catalog signing only: the certificate is untrusted, and no driver
package or endpoint is changed.

## Staged Activation Boundary

`Invoke-JamesDspStagedActivation.ps1` consumes a `SignEphemeral` report and
implements a journaled development install/restore path. Its `Preflight`
action is read-only:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File windows/activation-experiment/Invoke-JamesDspStagedActivation.ps1 `
  -Action Preflight `
  -SignedArtifactReportPath "$env:TEMP\JamesDspApoSteamSignedArtifacts\sign-report.json" `
  -EndpointInspectorPath build/windows-endpoint-tool/Release/jamesdsp_endpoint_inspector.exe `
  -JournalPath "$env:TEMP\JamesDspApoSteamSignedArtifacts\activation-journal.json"
```

`Install` is intentionally rejected unless it is executed elevated, the
endpoint association fingerprint still matches, Windows test-signing is
already enabled, and all three explicit mutation acknowledgement switches are
provided:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File windows/activation-experiment/Invoke-JamesDspStagedActivation.ps1 `
  -Action Install `
  -SignedArtifactReportPath "$env:TEMP\JamesDspApoSteamSignedArtifacts\sign-report.json" `
  -EndpointInspectorPath build/windows-endpoint-tool/Release/jamesdsp_endpoint_inspector.exe `
  -JournalPath "$env:TEMP\JamesDspApoSteamSignedArtifacts\activation-journal.json" `
  -ConfirmMachineMutation -AcceptDevelopmentCertificateTrust -AcceptTestSigningRequirement
```

The install path adds the ephemeral certificate to `LocalMachine\Root` and
`LocalMachine\TrustedPublisher`, verifies the signed catalogs under that
trust, stages the component APO package, installs the extension package, then
applies the component APO package again so it binds to the child device
created by the extension. It writes progress to the journal after each
mutation so that a partial failure can be restored.

If an experiment stopped after the extension created its child but before the
APO package bound to it, `BindComponent` completes only that binding operation
after confirming the two packages and temporary trust entries are already
present:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File windows/activation-experiment/Invoke-JamesDspStagedActivation.ps1 `
  -Action BindComponent `
  -SignedArtifactReportPath "$env:TEMP\JamesDspApoSteamSignedArtifacts\sign-report.json" `
  -EndpointInspectorPath build/windows-endpoint-tool/Release/jamesdsp_endpoint_inspector.exe `
  -JournalPath "$env:TEMP\JamesDspApoSteamSignedArtifacts\binding-journal.json" `
  -ConfirmMachineMutation
```

Microsoft requires test-signing boot state for this test-signed driver-package
experiment. `Invoke-JamesDspTestSigning.ps1` journals and restores only this
experiment's BCD test-signing setting. Its `Enable` action requires elevation
and explicit acknowledgement, and a reboot is required before package
installation:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File windows/activation-experiment/Invoke-JamesDspTestSigning.ps1 `
  -Action Enable `
  -JournalPath "$env:TEMP\JamesDspApoSteamSignedArtifacts\test-signing-journal.json" `
  -ConfirmBootConfigurationMutation
```

After reboot, provide that journal to `Install`; the runner rejects package
mutation until it confirms the boot occurred after test-signing was enabled:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File windows/activation-experiment/Invoke-JamesDspStagedActivation.ps1 `
  -Action Install `
  -SignedArtifactReportPath "$env:TEMP\JamesDspApoSteamSignedArtifacts\sign-report.json" `
  -EndpointInspectorPath build/windows-endpoint-tool/Release/jamesdsp_endpoint_inspector.exe `
  -JournalPath "$env:TEMP\JamesDspApoSteamSignedArtifacts\activation-journal.json" `
  -TestSigningJournalPath "$env:TEMP\JamesDspApoSteamSignedArtifacts\test-signing-journal.json" `
  -ConfirmMachineMutation -AcceptDevelopmentCertificateTrust -AcceptTestSigningRequirement
```

After installation, validate package presence, temporary certificate trust,
and the expected JamesDSP composite endpoint-effects association before
attempting audio playback:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File windows/activation-experiment/Invoke-JamesDspStagedActivation.ps1 `
  -Action ValidateInstalled `
  -SignedArtifactReportPath "$env:TEMP\JamesDspApoSteamSignedArtifacts\sign-report.json" `
  -EndpointInspectorPath build/windows-endpoint-tool/Release/jamesdsp_endpoint_inspector.exe `
  -JournalPath "$env:TEMP\JamesDspApoSteamSignedArtifacts\installed-validation.json"
```

After any attempted install, run the matching elevated restore before
restoring test-signing. Supply the controlled parent device instance ID so
the restore also removes exact experiment-owned values from its topology
interfaces:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File windows/activation-experiment/Invoke-JamesDspStagedActivation.ps1 `
  -Action Restore `
  -SignedArtifactReportPath "$env:TEMP\JamesDspApoSteamSignedArtifacts\sign-report.json" `
  -EndpointInspectorPath build/windows-endpoint-tool/Release/jamesdsp_endpoint_inspector.exe `
  -JournalPath "$env:TEMP\JamesDspApoSteamSignedArtifacts\activation-journal.json" `
  -TargetDeviceInstanceId 'ROOT\SteamStreamingSpeakers\0000' `
  -ConfirmMachineMutation
```

Restore removes the extension and component APO packages recorded for this
experiment, removes only the imported ephemeral certificate, cleans only
known JamesDSP topology-interface values, and verifies whether the original
endpoint association fingerprint has returned.

The live Windows experiment found that removing the extension does not remove
values already copied into the protected MMDevice endpoint store. If restore
reports a fingerprint failure after package and interface cleanup, recreate
only the controlled endpoint from an exported copy of its original signed
driver:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File windows/activation-experiment/Invoke-JamesDspStagedActivation.ps1 `
  -Action RecreateEndpoint `
  -SignedArtifactReportPath "$env:TEMP\JamesDspApoSteamSignedArtifacts\sign-report.json" `
  -EndpointInspectorPath build/windows-endpoint-tool/Release/jamesdsp_endpoint_inspector.exe `
  -JournalPath "$env:TEMP\JamesDspApoSteamSignedArtifacts\recreate-journal.json" `
  -TargetDeviceInstanceId 'ROOT\SteamStreamingSpeakers\0000' `
  -TargetHardwareId 'ROOT\SteamStreamingSpeakers' `
  -OriginalEndpointDriverInfPath '<exported-original-driver-inf>' `
  -DevConPath '<wdk-x64-devcon.exe>' `
  -ConfirmMachineMutation
```

Export the selected endpoint's original driver package before installation.
`RecreateEndpoint` is recovery for a deliberately selected expendable test
endpoint, not a public uninstall design.

Finally, restore the original BCD state and reboot again:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File windows/activation-experiment/Invoke-JamesDspTestSigning.ps1 `
  -Action Restore `
  -JournalPath "$env:TEMP\JamesDspApoSteamSignedArtifacts\test-signing-journal.json" `
  -ConfirmBootConfigurationMutation
```

On the current development host, the guarded experiment was executed after
reboot on `Steam Streaming Speakers`. The APO component bound successfully and
its composite endpoint-effects association became visible. A shared-mode
loopback probe captured an unchanged `0.199996` peak for a `0.2` signal where
the fixed `-6 dB` APO would produce approximately `0.100237`, so this run did
not demonstrate active APO processing. Package/certificate removal alone left
copied MMDevice association values; controlled recreation from the original
Valve driver restored a clean endpoint fingerprint. The original BCD
`testsigning`-off configuration has been restored and requires a final reboot
to take effect in the running session.
