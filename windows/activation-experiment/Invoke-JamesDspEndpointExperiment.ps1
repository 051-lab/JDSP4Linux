[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [ValidateSet('Validate', 'Materialize', 'Sign', 'SignEphemeral', 'Apply', 'Restore')]
    [string] $Action,

    [Parameter(Mandatory)]
    [string] $ManifestPath,

    [Parameter(Mandatory)]
    [string] $EndpointInspectorPath,

    [string] $PackageDirectory,

    [string] $ReportPath,

    [string] $HardwareId,

    [string] $OutputDirectory,

    [switch] $GenerateCatalogs,

    [string] $CertificateThumbprint,

    [string] $EphemeralPfxPassword
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# This is a deliberate compile-time gate for the first activation experiment.
$WriteImplementationEnabled = $false
if ([string]::IsNullOrWhiteSpace($PackageDirectory)) {
    $scriptDirectory = Split-Path -Parent $MyInvocation.MyCommand.Path
    $PackageDirectory = Join-Path $scriptDirectory 'package'
}

function Add-Check {
    param(
        [Parameter(Mandatory)]
        [AllowEmptyCollection()]
        [System.Collections.Generic.List[object]] $Checks,
        [Parameter(Mandatory)]
        [string] $Name,
        [Parameter(Mandatory)]
        [bool] $Passed,
        [Parameter(Mandatory)]
        [string] $Detail
    )

    $Checks.Add([PSCustomObject]@{
        name = $Name
        passed = $Passed
        detail = $Detail
    })
}

function Find-Tool {
    param([string] $Name)
    $command = Get-Command $Name -ErrorAction SilentlyContinue
    if ($null -ne $command) {
        return $command.Source
    }

    $kitsRoot = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10'
    if (Test-Path -LiteralPath $kitsRoot -PathType Container) {
        $matches = @(Get-ChildItem -LiteralPath $kitsRoot -Recurse -Filter $Name -File -ErrorAction SilentlyContinue)
        $match = $matches | Where-Object { $_.FullName -match '\\x64\\' } |
            Sort-Object FullName -Descending | Select-Object -First 1
        if ($null -eq $match) {
            $match = $matches | Where-Object { $_.FullName -match '\\x86\\' } |
                Sort-Object FullName -Descending | Select-Object -First 1
        }
        if ($null -ne $match) {
            return $match.FullName
        }
    }
    return $null
}

function Read-TextFile {
    param([string] $Path)
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        return ''
    }
    return Get-Content -LiteralPath $Path -Raw
}

function New-EphemeralCodeSigningCertificate {
    param(
        [Parameter(Mandatory)]
        [string] $OutputDirectory,
        [Parameter(Mandatory)]
        [string] $Password
    )

    $rsa = [System.Security.Cryptography.RSA]::Create(2048)
    try {
        $request = [System.Security.Cryptography.X509Certificates.CertificateRequest]::new(
            'CN=JamesDSP APO Ephemeral Artifact Signing',
            $rsa,
            [System.Security.Cryptography.HashAlgorithmName]::SHA256,
            [System.Security.Cryptography.RSASignaturePadding]::Pkcs1)
        $enhancedKeyUsages = [System.Security.Cryptography.OidCollection]::new()
        [void] $enhancedKeyUsages.Add(
            [System.Security.Cryptography.Oid]::new('1.3.6.1.5.5.7.3.3', 'Code Signing'))
        $request.CertificateExtensions.Add(
            [System.Security.Cryptography.X509Certificates.X509EnhancedKeyUsageExtension]::new(
                $enhancedKeyUsages, $false))
        $request.CertificateExtensions.Add(
            [System.Security.Cryptography.X509Certificates.X509KeyUsageExtension]::new(
                [System.Security.Cryptography.X509Certificates.X509KeyUsageFlags]::DigitalSignature,
                $false))

        $certificate = $request.CreateSelfSigned(
            [DateTimeOffset]::Now.AddMinutes(-5),
            [DateTimeOffset]::Now.AddDays(7))
        try {
            $pfxPath = Join-Path $OutputDirectory 'JamesDspEphemeralSigning.pfx'
            $cerPath = Join-Path $OutputDirectory 'JamesDspEphemeralSigning.cer'
            [System.IO.File]::WriteAllBytes(
                $pfxPath,
                $certificate.Export(
                    [System.Security.Cryptography.X509Certificates.X509ContentType]::Pfx,
                    $Password))
            [System.IO.File]::WriteAllBytes(
                $cerPath,
                $certificate.Export([System.Security.Cryptography.X509Certificates.X509ContentType]::Cert))
            return [PSCustomObject]@{
                pfxPath = $pfxPath
                cerPath = $cerPath
                thumbprint = $certificate.Thumbprint
                subject = $certificate.Subject
                notAfterUtc = $certificate.NotAfter.ToUniversalTime().ToString('o')
            }
        }
        finally {
            $certificate.Dispose()
        }
    }
    finally {
        $rsa.Dispose()
    }
}

$resolvedManifest = (Resolve-Path -LiteralPath $ManifestPath).Path
$resolvedInspector = (Resolve-Path -LiteralPath $EndpointInspectorPath).Path
$manifest = Get-Content -LiteralPath $resolvedManifest -Raw | ConvertFrom-Json
$checks = [System.Collections.Generic.List[object]]::new()

Add-Check $checks 'manifest.type' `
    ($manifest.manifestType -eq 'jamesdspExperimentalAttachmentDryRun') `
    "Manifest type is $($manifest.manifestType)."
Add-Check $checks 'manifest.readOnly' `
    ($manifest.readOnly -eq $true -and $manifest.writeCapableToolEnabled -eq $false) `
    'The input manifest must be generated by the read-only planner.'
Add-Check $checks 'endpoint.activeStereo' `
    ($manifest.endpoint.state -eq 'active' -and $manifest.endpoint.stereoFloat32SharedMode -eq 'supported') `
    "Endpoint state=$($manifest.endpoint.state), format=$($manifest.endpoint.stereoFloat32SharedMode)."
Add-Check $checks 'assessment.compositeOnly' `
    ($manifest.assessment.strategy -in @('appendToCompositeEndpointEffects', 'createCompositeEndpointEffectsList')) `
    "Strategy is $($manifest.assessment.strategy)."
Add-Check $checks 'assessment.experimentalCandidate' `
    ($manifest.assessment.candidateForExperimentalValidation -eq $true) `
    "Candidate=$($manifest.assessment.candidateForExperimentalValidation)."
Add-Check $checks 'apo.dll' `
    (Test-Path -LiteralPath $manifest.apo.dllPath -PathType Leaf) `
    "APO DLL path is $($manifest.apo.dllPath)."

$savedErrorPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$verifyOutput = & $resolvedInspector --verify-association-current `
    $manifest.endpoint.id $manifest.endpoint.associationPreconditionFingerprint 2>&1
$verifyPassed = $LASTEXITCODE -eq 0
$ErrorActionPreference = $savedErrorPreference
Add-Check $checks 'endpoint.fingerprintCurrent' $verifyPassed ($verifyOutput -join [Environment]::NewLine)

$componentTemplate = Join-Path $PackageDirectory 'ComponentizedJamesDspApo.inx'
$extensionTemplate = Join-Path $PackageDirectory 'JamesDspAudioExtension.inx'
$componentContents = Read-TextFile $componentTemplate
$extensionContents = Read-TextFile $extensionTemplate
Add-Check $checks 'package.componentTemplate' `
    (-not [string]::IsNullOrEmpty($componentContents)) `
    "Componentized APO template path is $componentTemplate."
Add-Check $checks 'package.extensionTemplate' `
    (-not [string]::IsNullOrEmpty($extensionContents)) `
    "Owning audio-driver extension template path is $extensionTemplate."
Add-Check $checks 'package.componentUsesDriverStore' `
    ($componentContents -match [regex]::Escape('%13%\JamesDspApo.dll')) `
    'Componentized APO COM registration must load its DLL from DriverStore.'

$hasHardwarePlaceholder = $extensionContents -match '\{\{TARGET_AUDIO_DEVICE_HARDWARE_ID\}\}'
$hasEffectsPlaceholder = $extensionContents -match '\{\{COMPOSITE_EFX_CLSIDS\}\}'

$inf2CatPath = Find-Tool 'inf2cat.exe'
$stampInfPath = Find-Tool 'stampinf.exe'
$signToolPath = Find-Tool 'signtool.exe'
$infVerifPath = Find-Tool 'infverif.exe'
Add-Check $checks 'tooling.inf2cat' ($null -ne $inf2CatPath) `
    "WDK inf2cat.exe is required to generate package catalogs. Found: $inf2CatPath"
Add-Check $checks 'tooling.stampinf' ($null -ne $stampInfPath) `
    "WDK stampinf.exe is required to finalize INF metadata. Found: $stampInfPath"
Add-Check $checks 'tooling.signtool' ($null -ne $signToolPath) `
    "signtool.exe is required to sign package artifacts. Found: $signToolPath"
Add-Check $checks 'tooling.infverif' ($null -ne $infVerifPath) `
    "infverif.exe is required to validate generated INF inputs. Found: $infVerifPath"
Add-Check $checks 'mutation.enabled' $WriteImplementationEnabled `
    'Endpoint apply/restore code is intentionally gated off for this milestone.'

$materializedPaths = @()
$signedArtifactPaths = @()
$ephemeralCertificate = $null
$materializationRequested = $Action -in @('Materialize', 'Sign', 'SignEphemeral')
$catalogsRequested = $GenerateCatalogs.IsPresent -or $Action -in @('Sign', 'SignEphemeral')
if ($materializationRequested) {
    $mayMaterialize =
        $manifest.assessment.candidateForExperimentalValidation -eq $true -and
        $manifest.assessment.strategy -in @('appendToCompositeEndpointEffects', 'createCompositeEndpointEffectsList') -and
        $verifyPassed -and
        -not [string]::IsNullOrWhiteSpace($HardwareId) -and
        -not [string]::IsNullOrWhiteSpace($OutputDirectory) -and
        -not [string]::IsNullOrEmpty($componentContents) -and
        -not [string]::IsNullOrEmpty($extensionContents)
    Add-Check $checks 'materialize.inputs' $mayMaterialize `
        'Materialization requires an eligible current manifest, explicit hardware ID, and output directory.'
    if ($mayMaterialize) {
        New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
        $compositeEntries = @($manifest.prospectiveCompositeEndpointEffectList | ForEach-Object {
            if ($_ -ieq $manifest.apo.clsid) {
                '%JDSP_EFX_CLSID%'
            }
            else {
                '"{0}"' -f $_
            }
        })
        $generatedComponent = Join-Path $OutputDirectory 'ComponentizedJamesDspApo.inf'
        $generatedExtension = Join-Path $OutputDirectory 'JamesDspAudioExtension.inf'
        $generatedDll = Join-Path $OutputDirectory 'JamesDspApo.dll'
        $resolvedExtension = $extensionContents.
            Replace('{{TARGET_AUDIO_DEVICE_HARDWARE_ID}}', $HardwareId).
            Replace('{{COMPOSITE_EFX_CLSIDS}}', ($compositeEntries -join ','))
        Set-Content -LiteralPath $generatedComponent -Value $componentContents -Encoding ascii
        Set-Content -LiteralPath $generatedExtension -Value $resolvedExtension -Encoding ascii
        Copy-Item -LiteralPath $manifest.apo.dllPath -Destination $generatedDll -Force
        $materializedPaths = @($generatedComponent, $generatedExtension, $generatedDll)
        Add-Check $checks 'package.targetDeviceSelected' `
            ($resolvedExtension -notmatch '\{\{TARGET_AUDIO_DEVICE_HARDWARE_ID\}\}') `
            "Generated extension targets explicit hardware ID $HardwareId."
        Add-Check $checks 'package.effectsListMaterialized' `
            ($resolvedExtension -notmatch '\{\{COMPOSITE_EFX_CLSIDS\}\}') `
            'Generated extension embeds the manifest composite EFX list.'
        if ($null -ne $infVerifPath) {
            $savedErrorPreference = $ErrorActionPreference
            $ErrorActionPreference = 'Continue'
            $componentVerification = & $infVerifPath /v $generatedComponent 2>&1
            $componentVerificationPassed = $LASTEXITCODE -eq 0
            $extensionVerification = & $infVerifPath /v $generatedExtension 2>&1
            $extensionVerificationPassed = $LASTEXITCODE -eq 0
            $ErrorActionPreference = $savedErrorPreference
            Add-Check $checks 'package.componentInfVerif' $componentVerificationPassed `
                ($componentVerification -join [Environment]::NewLine)
            Add-Check $checks 'package.extensionInfVerif' $extensionVerificationPassed `
                ($extensionVerification -join [Environment]::NewLine)
        }
        if ($catalogsRequested) {
            $localPackagePath = -not $OutputDirectory.StartsWith('\\')
            Add-Check $checks 'package.catalogLocalPath' $localPackagePath `
                'Inf2Cat requires a local Windows package path; WSL UNC paths fail after path normalization.'
            if ($localPackagePath -and $null -ne $inf2CatPath) {
                $savedErrorPreference = $ErrorActionPreference
                $ErrorActionPreference = 'Continue'
                $catalogOutput = & $inf2CatPath "/driver:$OutputDirectory" /os:10_X64 /verbose 2>&1
                $catalogPassed = $LASTEXITCODE -eq 0
                $ErrorActionPreference = $savedErrorPreference
                Add-Check $checks 'package.inf2cat' $catalogPassed ($catalogOutput -join [Environment]::NewLine)
                if ($Action -eq 'Sign') {
                    $certificateSupplied = -not [string]::IsNullOrWhiteSpace($CertificateThumbprint)
                    Add-Check $checks 'sign.certificateSupplied' $certificateSupplied `
                        'Sign requires an explicit existing code-signing certificate thumbprint.'
                    if ($catalogPassed -and $certificateSupplied -and $null -ne $signToolPath) {
                        $catalogPaths = @(
                            (Join-Path $OutputDirectory 'jamesdspapo.cat'),
                            (Join-Path $OutputDirectory 'jamesdspaudioextension.cat')
                        )
                        $savedErrorPreference = $ErrorActionPreference
                        $ErrorActionPreference = 'Continue'
                        $signOutput = & $signToolPath sign /v /fd SHA256 /sha1 $CertificateThumbprint @catalogPaths 2>&1
                        $signPassed = $LASTEXITCODE -eq 0
                        $ErrorActionPreference = $savedErrorPreference
                        Add-Check $checks 'sign.catalogs' $signPassed ($signOutput -join [Environment]::NewLine)
                        if ($signPassed) {
                            $signedArtifactPaths = $catalogPaths
                        }
                    }
                }
                elseif ($Action -eq 'SignEphemeral') {
                    $pfxPassword = $EphemeralPfxPassword
                    if ([string]::IsNullOrWhiteSpace($pfxPassword)) {
                        $pfxPassword = [Guid]::NewGuid().ToString('N')
                    }
                    $ephemeralCertificate = New-EphemeralCodeSigningCertificate `
                        -OutputDirectory $OutputDirectory -Password $pfxPassword
                    Add-Check $checks 'sign.ephemeralCertificateFileOnly' $true `
                        'Generated signing certificate files in the output directory only; no certificate store import was performed.'
                    if ($catalogPassed -and $null -ne $signToolPath) {
                        $catalogPaths = @(
                            (Join-Path $OutputDirectory 'jamesdspapo.cat'),
                            (Join-Path $OutputDirectory 'jamesdspaudioextension.cat')
                        )
                        $savedErrorPreference = $ErrorActionPreference
                        $ErrorActionPreference = 'Continue'
                        $signOutput = & $signToolPath sign /v /fd SHA256 /f $ephemeralCertificate.pfxPath `
                            /p $pfxPassword @catalogPaths 2>&1
                        $signPassed = $LASTEXITCODE -eq 0
                        $ErrorActionPreference = $savedErrorPreference
                        Add-Check $checks 'sign.catalogs' $signPassed ($signOutput -join [Environment]::NewLine)
                        if ($signPassed) {
                            $signedArtifactPaths = $catalogPaths
                            foreach ($catalogPath in $catalogPaths) {
                                $catalogSignature = Get-AuthenticodeSignature -LiteralPath $catalogPath
                                $matchesEphemeralSigner =
                                    $null -ne $catalogSignature.SignerCertificate -and
                                    $catalogSignature.SignerCertificate.Thumbprint -eq $ephemeralCertificate.thumbprint
                                Add-Check $checks "sign.signer.$([System.IO.Path]::GetFileName($catalogPath))" `
                                    $matchesEphemeralSigner `
                                    "Embedded signer thumbprint is $($catalogSignature.SignerCertificate.Thumbprint); trust is intentionally not established."
                            }
                        }
                    }
                }
            }
        }
    }
}
else {
    Add-Check $checks 'package.targetDeviceSelected' `
        (-not $hasHardwarePlaceholder) `
        'The template remains unbound until Materialize is used with a recoverable target driver.'
    Add-Check $checks 'package.effectsListMaterialized' `
        (-not $hasEffectsPlaceholder) `
        'The template must be materialized from a verified composite EFX manifest before packaging.'
}

$readinessChecksPassed = @($checks | Where-Object {
    -not $_.passed -and $_.name -notin @('mutation.enabled')
}).Count -eq 0
$report = [PSCustomObject]@{
    schemaVersion = 1
    action = $Action
    generatedAtUtc = [DateTime]::UtcNow.ToString('o')
    endpointId = $manifest.endpoint.id
    endpointName = $manifest.endpoint.displayName
    backupTreeFingerprint = $manifest.endpoint.fxBackupTreeFingerprint
    associationPreconditionFingerprint = $manifest.endpoint.associationPreconditionFingerprint
    mutationImplemented = $WriteImplementationEnabled
    certificateStoreMutationPerformed = $false
    packageMutationPerformed = $false
    packageInputsReady = $readinessChecksPassed
    applyAllowed = ($readinessChecksPassed -and $WriteImplementationEnabled)
    materializedPaths = $materializedPaths
    signedArtifactPaths = $signedArtifactPaths
    ephemeralCertificate = $ephemeralCertificate
    catalogsRequested = $catalogsRequested
    checks = $checks
}

if (-not [string]::IsNullOrWhiteSpace($ReportPath)) {
    $parent = Split-Path -Parent $ReportPath
    if (-not [string]::IsNullOrWhiteSpace($parent)) {
        New-Item -ItemType Directory -Path $parent -Force | Out-Null
    }
    $report | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $ReportPath -Encoding utf8
}

$report | ConvertTo-Json -Depth 6

if ($Action -in @('Apply', 'Restore')) {
    [Console]::Error.WriteLine('FAIL endpoint mutation is intentionally disabled until WDK packaging, a recoverable device target, and byte-exact restore execution are validated.')
    exit 3
}

if (-not $readinessChecksPassed) {
    exit 1
}
