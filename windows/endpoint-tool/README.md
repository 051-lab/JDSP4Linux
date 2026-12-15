# Render Endpoint Inspector

`jamesdsp_endpoint_inspector` is a read-only deployment prerequisite for the
APO gate. It enumerates Windows render endpoints through `MMDevice`, probes
whether each endpoint accepts stereo IEEE `float32` in shared mode at its mix
sample rate, reports the documented system-effects association properties, and
captures each existing `FxProperties` registry subtree as typed raw bytes.

It deliberately does not attach, enable, disable, or remove the JamesDSP APO.
Existing machines can contain nested vendor-specific endpoint FX state. The
byte-exact snapshot provides evidence for a future restoration design; no
development installer is allowed to mutate endpoint registration yet.
`jamesDspEndpointEffectVisibleViaPropertyStore` is intentionally limited to
the public property-store view and is not an installation claim when registry
FX properties are hidden from that API.

## Build And Run

From a Visual Studio 2022 x64 developer PowerShell:

```powershell
cmake -S windows/endpoint-tool -B build/windows-endpoint-tool -G "Visual Studio 17 2022" -A x64
cmake --build build/windows-endpoint-tool --config Release
ctest --test-dir build/windows-endpoint-tool -C Release --output-on-failure
build/windows-endpoint-tool/Release/jamesdsp_endpoint_inspector.exe --output build/windows-endpoint-tool/endpoint-snapshot.json
```

The JSON output has `"readOnly": true` and
`"registrationMutationEnabled": false` so it cannot be mistaken for an
installation manifest.

## Dry-Run Attachment Assessment

The tool can generate a selected-endpoint manifest without changing Windows:

```powershell
build/windows-endpoint-tool/Release/jamesdsp_endpoint_inspector.exe `
  --plan-attachment "{0.0.0.00000000}.{endpoint-guid}" `
  build/windows-apo/Release/JamesDspApo.dll `
  --output build/windows-endpoint-tool/attachment-plan.json
```

The plan records a byte-exact `FxProperties` backup with a diagnostic
`fxBackupTreeFingerprint`, a stable `associationPreconditionFingerprint`
covering the documented FX association values, and whether an experimental
`PKEY_CompositeFX_EndpointEffectClsid` append would avoid replacing an
existing single endpoint effect. It always writes
`"writeCapableToolEnabled": false` and `"readyToApply": false`: Microsoft's
supported APO deployment model is driver-associated, and endpoint registry
attachment still needs a proven registration, restore, and audio-engine
restart procedure.

Before any later experiment, the captured precondition can be checked again:

```powershell
build/windows-endpoint-tool/Release/jamesdsp_endpoint_inspector.exe `
  --verify-association-current "{0.0.0.00000000}.{endpoint-guid}" "<associationPreconditionFingerprint>"
```

This command returns failure if the association-relevant FX values have
changed since the manifest was made. The full-tree `--verify-current` command
is retained only as a diagnostic because driver-managed volatile FX values may
change during normal operation.
