[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [ValidateSet('Preflight', 'Install', 'BindComponent', 'ValidateInstalled', 'Restore', 'CleanupAssociation', 'RecreateEndpoint')]
    [string] $Action,

    [Parameter(Mandatory)]
    [string] $SignedArtifactReportPath,

    [Parameter(Mandatory)]
    [string] $EndpointInspectorPath,

    [Parameter(Mandatory)]
    [string] $JournalPath,

    [string] $TestSigningJournalPath,

    [string] $TargetDeviceInstanceId,

    [string] $TargetHardwareId,

    [string] $OriginalEndpointDriverInfPath,

    [string] $DevConPath,

    [switch] $ConfirmMachineMutation,

    [switch] $AcceptDevelopmentCertificateTrust,

    [switch] $AcceptTestSigningRequirement
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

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

function Test-IsAdministrator {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = [Security.Principal.WindowsPrincipal]::new($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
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
        [AllowEmptyString()]
        [string] $Detail
    )

    $Checks.Add([PSCustomObject]@{
        name = $Name
        passed = $Passed
        detail = $Detail
    })
}

function Get-JamesDspPackages {
    $pnputilOutput = pnputil /enum-drivers 2>&1
    $records = (($pnputilOutput -join [Environment]::NewLine) -split '(\r?\n){2,}') |
        Where-Object { $_ -match 'Provider Name:\s+Audio4Linux Community' }
    return @($records | ForEach-Object {
        $published = if ($_ -match 'Published Name:\s+(\S+)') { $Matches[1] } else { '' }
        $original = if ($_ -match 'Original Name:\s+(\S+)') { $Matches[1] } else { '' }
        [PSCustomObject]@{
            publishedName = $published
            originalName = $original
        }
    } | Where-Object { -not [string]::IsNullOrWhiteSpace($_.publishedName) })
}

function Test-CertificatePresent {
    param([string] $StoreName, [string] $Thumbprint)
    return Test-Path -LiteralPath "Cert:\LocalMachine\$StoreName\$Thumbprint"
}

function Test-ApoChildBound {
    $candidate = Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue |
        Where-Object {
            $_.FriendlyName -eq 'JamesDSP Community Endpoint Effects APO' -and
            $_.Class -eq 'AudioProcessingObject'
        } |
        Select-Object -First 1
    if ($null -eq $candidate) {
        return $false
    }
    $provider = Get-PnpDeviceProperty -InstanceId $candidate.InstanceId -ErrorAction SilentlyContinue |
        Where-Object KeyName -eq 'DEVPKEY_Device_DriverProvider' |
        Select-Object -First 1
    return $null -ne $provider -and $provider.Data -eq 'Audio4Linux Community'
}

function Test-EndpointAssociationFingerprint {
    param(
        [string] $OriginalEndpointId,
        [string] $EndpointName,
        [string] $ExpectedFingerprint
    )

    $savedErrorPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    $directOutput = & $resolvedInspector --verify-association-current `
        $OriginalEndpointId $ExpectedFingerprint 2>&1
    $directPassed = $LASTEXITCODE -eq 0
    $ErrorActionPreference = $savedErrorPreference
    if ($directPassed) {
        return [PSCustomObject]@{
            passed = $true
            endpointId = $OriginalEndpointId
            detail = ($directOutput -join [Environment]::NewLine)
        }
    }

    $snapshotPath = Join-Path ([System.IO.Path]::GetTempPath()) `
        ("jamesdsp-endpoint-restore-{0}.json" -f [Guid]::NewGuid().ToString('N'))
    try {
        & $resolvedInspector --output $snapshotPath | Out-Null
        if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $snapshotPath -PathType Leaf)) {
            return [PSCustomObject]@{
                passed = $false
                endpointId = $OriginalEndpointId
                detail = ($directOutput -join [Environment]::NewLine)
            }
        }
        $snapshot = Get-Content -LiteralPath $snapshotPath -Raw | ConvertFrom-Json
        $matchingEndpoints = @($snapshot.endpoints | Where-Object {
            $_.displayName -eq $EndpointName -and $_.state -eq 'active'
        })
        foreach ($endpoint in $matchingEndpoints) {
            $savedErrorPreference = $ErrorActionPreference
            $ErrorActionPreference = 'Continue'
            $replacementOutput = & $resolvedInspector --verify-association-current `
                $endpoint.id $ExpectedFingerprint 2>&1
            $replacementPassed = $LASTEXITCODE -eq 0
            $ErrorActionPreference = $savedErrorPreference
            if ($replacementPassed) {
                return [PSCustomObject]@{
                    passed = $true
                    endpointId = $endpoint.id
                    detail = "Endpoint was regenerated; verified replacement ID $($endpoint.id). $($replacementOutput -join [Environment]::NewLine)"
                }
            }
        }
        return [PSCustomObject]@{
            passed = $false
            endpointId = $OriginalEndpointId
            detail = "Original endpoint verification failed and no active replacement named '$EndpointName' matched the expected fingerprint."
        }
    }
    finally {
        Remove-Item -LiteralPath $snapshotPath -Force -ErrorAction SilentlyContinue
    }
}

function Remove-ControlledInterfaceAssociationValues {
    param([Parameter(Mandatory)][string] $DeviceInstanceId)

    if ([string]::IsNullOrWhiteSpace($DeviceInstanceId)) {
        throw 'Interface association cleanup requires an explicit target device instance ID.'
    }

    $deviceToken = $DeviceInstanceId.Replace('\', '#')
    $expectedValues = [ordered]@{
        '{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},0' =
            '{00000000-0000-0000-0000-000000000000}'
        '{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},15' =
            '{4CB4E385-CB8D-4E13-BED8-4846431CBB7D}'
        '{D3993A3F-99C2-4402-B5EC-A92A0367664B},7' =
            '{C18E2F7E-933D-4965-B7D1-1EEF228D2AF3}'
    }
    $interfaceClasses = @(
        '{6994AD04-93EF-11D0-A3CC-00A0C9223196}',
        '{DDA54A40-1E4C-11D1-A050-405705C10000}'
    )
    $removedValues = [System.Collections.Generic.List[object]]::new()

    foreach ($classId in $interfaceClasses) {
        $fxPath = "HKLM:\SYSTEM\CurrentControlSet\Control\DeviceClasses\$classId\##?#$deviceToken#$classId\#Topology\Device Parameters\FX\0"
        if (-not (Test-Path -LiteralPath $fxPath -PathType Container)) {
            continue
        }
        $fxProperties = Get-ItemProperty -LiteralPath $fxPath
        foreach ($entry in $expectedValues.GetEnumerator()) {
            $property = $fxProperties.PSObject.Properties[$entry.Key]
            if ($null -eq $property) {
                continue
            }
            $actualValue = $property.Value
            $actualStrings = @($actualValue | ForEach-Object { [string] $_ })
            if ($actualStrings.Count -ne 1 -or
                -not $actualStrings[0].Equals([string] $entry.Value,
                    [StringComparison]::OrdinalIgnoreCase)) {
                throw "Refusing to remove unexpected endpoint FX value '$($entry.Key)' at '$fxPath'."
            }
            Remove-ItemProperty -LiteralPath $fxPath -Name $entry.Key
            $removedValues.Add([PSCustomObject]@{
                path = $fxPath
                name = $entry.Key
                value = $actualStrings[0]
            })
        }
    }

    return @($removedValues)
}

function Restart-ControlledEndpoint {
    param([Parameter(Mandatory)][string] $DeviceInstanceId)

    $restartOutput = pnputil.exe /restart-device $DeviceInstanceId 2>&1
    $restartExitCode = $LASTEXITCODE
    if ($restartExitCode -ne 0) {
        throw "Failed to restart controlled endpoint device '$DeviceInstanceId': $($restartOutput -join [Environment]::NewLine)"
    }
    Start-Sleep -Seconds 2
    return [PSCustomObject]@{
        deviceInstanceId = $DeviceInstanceId
        output = ($restartOutput -join [Environment]::NewLine)
    }
}

function Write-Report {
    param([object] $Report)
    $parent = Split-Path -Parent $JournalPath
    if (-not [string]::IsNullOrWhiteSpace($parent)) {
        New-Item -ItemType Directory -Path $parent -Force | Out-Null
    }
    $Report | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $JournalPath -Encoding utf8
    $Report | ConvertTo-Json -Depth 8
}

function Save-Journal {
    param([object] $Report)
    $parent = Split-Path -Parent $JournalPath
    if (-not [string]::IsNullOrWhiteSpace($parent)) {
        New-Item -ItemType Directory -Path $parent -Force | Out-Null
    }
    $Report | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $JournalPath -Encoding utf8
}

$resolvedArtifactReport = (Resolve-Path -LiteralPath $SignedArtifactReportPath).Path
$resolvedInspector = (Resolve-Path -LiteralPath $EndpointInspectorPath).Path
$artifact = Get-Content -LiteralPath $resolvedArtifactReport -Raw | ConvertFrom-Json
$checks = [System.Collections.Generic.List[object]]::new()
$isAdministrator = Test-IsAdministrator
$signToolPath = Find-Tool 'signtool.exe'
$pnputilPath = (Get-Command 'pnputil.exe' -ErrorAction SilentlyContinue).Source

$certificate = $artifact.ephemeralCertificate
$certificateThumbprint = [string] $certificate.thumbprint
$certificatePath = [string] $certificate.cerPath
$componentInf = @($artifact.materializedPaths | Where-Object {
    [System.IO.Path]::GetFileName($_) -ieq 'ComponentizedJamesDspApo.inf'
}) | Select-Object -First 1
$extensionInf = @($artifact.materializedPaths | Where-Object {
    [System.IO.Path]::GetFileName($_) -ieq 'JamesDspAudioExtension.inf'
}) | Select-Object -First 1
$apoDll = @($artifact.materializedPaths | Where-Object {
    [System.IO.Path]::GetFileName($_) -ieq 'JamesDspApo.dll'
}) | Select-Object -First 1

Add-Check $checks 'artifact.action' ($artifact.action -eq 'SignEphemeral') `
    "Signed artifact action is $($artifact.action)."
Add-Check $checks 'artifact.ready' `
    ($artifact.packageInputsReady -eq $true -and $artifact.packageMutationPerformed -eq $false -and $artifact.certificateStoreMutationPerformed -eq $false) `
    'Artifact report must describe validated packages produced without prior machine mutation.'
Add-Check $checks 'artifact.componentInf' (Test-Path -LiteralPath $componentInf -PathType Leaf) `
    "Component INF is $componentInf."
Add-Check $checks 'artifact.extensionInf' (Test-Path -LiteralPath $extensionInf -PathType Leaf) `
    "Extension INF is $extensionInf."
Add-Check $checks 'artifact.apoDll' (Test-Path -LiteralPath $apoDll -PathType Leaf) `
    "APO DLL is $apoDll."
Add-Check $checks 'artifact.certificate' (Test-Path -LiteralPath $certificatePath -PathType Leaf) `
    "Signing certificate file is $certificatePath."
Add-Check $checks 'tooling.signtool' ($null -ne $signToolPath) "Found: $signToolPath"
Add-Check $checks 'tooling.pnputil' ($null -ne $pnputilPath) "Found: $pnputilPath"

foreach ($catalogPath in @($artifact.signedArtifactPaths)) {
    $signature = Get-AuthenticodeSignature -LiteralPath $catalogPath
    $matchesSigner =
        $null -ne $signature.SignerCertificate -and
        $signature.SignerCertificate.Thumbprint -eq $certificateThumbprint
    Add-Check $checks "artifact.signer.$([System.IO.Path]::GetFileName($catalogPath))" `
        $matchesSigner "Catalog signer thumbprint is $($signature.SignerCertificate.Thumbprint)."
}

$currentPackages = @(Get-JamesDspPackages)
$expectsOriginalState = $Action -in @('Preflight', 'Install')
if ($expectsOriginalState) {
    $endpointVerification = Test-EndpointAssociationFingerprint `
        $artifact.endpointId $artifact.endpointName $artifact.associationPreconditionFingerprint
    Add-Check $checks 'endpoint.fingerprintCurrent' $endpointVerification.passed $endpointVerification.detail
    Add-Check $checks 'machine.noExistingJamesDspPackages' ($currentPackages.Count -eq 0) `
        "Found $($currentPackages.Count) staged Audio4Linux Community driver package(s)."
    Add-Check $checks 'machine.certificateNotAlreadyRootTrusted' `
        (-not (Test-CertificatePresent 'Root' $certificateThumbprint)) `
        'The artifact certificate must not pre-exist in LocalMachine Root for a fresh install.'
    Add-Check $checks 'machine.certificateNotAlreadyPublisherTrusted' `
        (-not (Test-CertificatePresent 'TrustedPublisher' $certificateThumbprint)) `
        'The artifact certificate must not pre-exist in LocalMachine TrustedPublisher for a fresh install.'
}

$testSigningEnabled = $false
$testSigningDetail = 'Not queried without an elevated Install action.'
$testSigningRebootObserved = $false
$testSigningRebootDetail = 'Not queried without an elevated Install action.'
if ($Action -eq 'Install' -and $isAdministrator) {
    $savedErrorPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    $bootOutput = bcdedit /enum '{current}' 2>&1
    $bootExit = $LASTEXITCODE
    $ErrorActionPreference = $savedErrorPreference
    $testSigningEnabled = $bootExit -eq 0 -and [bool]($bootOutput -match 'testsigning\s+Yes')
    $testSigningDetail = $bootOutput -join [Environment]::NewLine
    if (-not [string]::IsNullOrWhiteSpace($TestSigningJournalPath) -and
        (Test-Path -LiteralPath $TestSigningJournalPath -PathType Leaf)) {
        $bootJournal = Get-Content -LiteralPath $TestSigningJournalPath -Raw | ConvertFrom-Json
        $bootJournalEnabled =
            [bool]([string]$bootJournal.bcdOutputAfter -match 'testsigning\s+Yes')
        if ($bootJournal.action -eq 'Enable' -and
            $bootJournalEnabled -and
            $null -ne $bootJournal.enabledAtUtc) {
            $lastBootUtc = (Get-CimInstance Win32_OperatingSystem).LastBootUpTime.ToUniversalTime()
            $enabledAtUtc = [DateTimeOffset]::Parse($bootJournal.enabledAtUtc).UtcDateTime
            $testSigningRebootObserved = $lastBootUtc -gt $enabledAtUtc
            $testSigningRebootDetail =
                "Last boot UTC=$($lastBootUtc.ToString('o')); test-signing enabled UTC=$($enabledAtUtc.ToString('o'))."
        }
        else {
            $testSigningRebootDetail = 'The supplied boot-state journal is not a successful Enable result.'
        }
    }
}

$journal = [ordered]@{
    schemaVersion = 1
    action = $Action
    generatedAtUtc = [DateTime]::UtcNow.ToString('o')
    endpointId = $artifact.endpointId
    endpointName = $artifact.endpointName
    associationPreconditionFingerprint = $artifact.associationPreconditionFingerprint
    certificateThumbprint = $certificateThumbprint
    certificatePath = $certificatePath
    signedArtifactReportPath = $resolvedArtifactReport
    isAdministrator = $isAdministrator
    machineMutationConfirmed = $ConfirmMachineMutation.IsPresent
    certificateTrustAccepted = $AcceptDevelopmentCertificateTrust.IsPresent
    testSigningRequirementAccepted = $AcceptTestSigningRequirement.IsPresent
    testSigningEnabled = $testSigningEnabled
    testSigningRebootObserved = $testSigningRebootObserved
    packagesBefore = $currentPackages
    packagesAfter = @()
    certificateAddedToRoot = $false
    certificateAddedToTrustedPublisher = $false
    installAttempted = $false
    restoreAttempted = $false
    checks = $checks
}

if ($Action -eq 'Preflight') {
    Write-Report ([PSCustomObject] $journal)
    if (@($checks | Where-Object { -not $_.passed }).Count -ne 0) {
        exit 1
    }
    exit 0
}

if ($Action -eq 'Install') {
    Add-Check $checks 'install.administrator' $isAdministrator `
        'Installation must run in an elevated PowerShell process.'
    Add-Check $checks 'install.explicitConfirmation' $ConfirmMachineMutation.IsPresent `
        'Installation requires -ConfirmMachineMutation.'
    Add-Check $checks 'install.certificateTrustAccepted' $AcceptDevelopmentCertificateTrust.IsPresent `
        'Installation requires -AcceptDevelopmentCertificateTrust.'
    Add-Check $checks 'install.testSigningRequirementAccepted' $AcceptTestSigningRequirement.IsPresent `
        'Installation requires -AcceptTestSigningRequirement.'
    Add-Check $checks 'install.testSigningEnabled' $testSigningEnabled $testSigningDetail
    Add-Check $checks 'install.testSigningRebootObserved' $testSigningRebootObserved `
        $testSigningRebootDetail

    if (@($checks | Where-Object { -not $_.passed }).Count -ne 0) {
        Write-Report ([PSCustomObject] $journal)
        exit 1
    }

    $journal.installAttempted = $true
    Save-Journal ([PSCustomObject] $journal)
    try {
        certutil.exe -addstore -f Root $certificatePath | Out-Null
        if ($LASTEXITCODE -ne 0) {
            throw 'Failed to add the development certificate to LocalMachine Root.'
        }
        $journal.certificateAddedToRoot = $true
        Save-Journal ([PSCustomObject] $journal)

        certutil.exe -addstore -f TrustedPublisher $certificatePath | Out-Null
        if ($LASTEXITCODE -ne 0) {
            throw 'Failed to add the development certificate to LocalMachine TrustedPublisher.'
        }
        $journal.certificateAddedToTrustedPublisher = $true
        Save-Journal ([PSCustomObject] $journal)

        foreach ($catalogPath in @($artifact.signedArtifactPaths)) {
            & $signToolPath verify /v /pa $catalogPath | Out-Null
            if ($LASTEXITCODE -ne 0) {
                throw "Trusted signature validation failed for $catalogPath."
            }
        }

        pnputil.exe /add-driver $componentInf | Out-Null
        if ($LASTEXITCODE -ne 0) {
            throw 'Failed to stage the componentized APO package.'
        }
        $journal.packagesAfter = @(Get-JamesDspPackages)
        Save-Journal ([PSCustomObject] $journal)

        pnputil.exe /add-driver $extensionInf /install | Out-Null
        if ($LASTEXITCODE -ne 0) {
            throw 'Failed to install the audio extension package.'
        }
        $componentBindingOutput = pnputil.exe /add-driver $componentInf /install 2>&1
        $componentBindingExit = $LASTEXITCODE
        $componentBound = Test-ApoChildBound
        Add-Check $checks 'install.componentChildBound' $componentBound `
            ($componentBindingOutput -join [Environment]::NewLine)
        if ($componentBindingExit -ne 0 -and -not $componentBound) {
            throw 'Failed to bind the componentized APO package after creation of its PnP child.'
        }
        $journal.packagesAfter = @(Get-JamesDspPackages)
        Write-Report ([PSCustomObject] $journal)
        exit 0
    }
    catch {
        $journal.packagesAfter = @(Get-JamesDspPackages)
        $journal['installFailure'] = $_.Exception.Message
        Save-Journal ([PSCustomObject] $journal)
        throw
    }
}

if ($Action -eq 'BindComponent') {
    Add-Check $checks 'bind.administrator' $isAdministrator `
        'Component binding must run in an elevated PowerShell process.'
    Add-Check $checks 'bind.explicitConfirmation' $ConfirmMachineMutation.IsPresent `
        'Component binding requires -ConfirmMachineMutation.'
    Add-Check $checks 'bind.componentPackagePresent' `
        (@($currentPackages | Where-Object { $_.originalName -ieq 'ComponentizedJamesDspApo.inf' }).Count -eq 1) `
        'The staged componentized APO package must already exist.'
    Add-Check $checks 'bind.extensionPackagePresent' `
        (@($currentPackages | Where-Object { $_.originalName -ieq 'JamesDspAudioExtension.inf' }).Count -eq 1) `
        'The installed extension package must already exist.'
    Add-Check $checks 'bind.certificateRootTrusted' `
        (Test-CertificatePresent 'Root' $certificateThumbprint) `
        'The experiment certificate must already be trusted in LocalMachine Root.'
    Add-Check $checks 'bind.certificatePublisherTrusted' `
        (Test-CertificatePresent 'TrustedPublisher' $certificateThumbprint) `
        'The experiment certificate must already be trusted in LocalMachine TrustedPublisher.'
    if (@($checks | Where-Object { -not $_.passed }).Count -ne 0) {
        Write-Report ([PSCustomObject] $journal)
        exit 1
    }
    $componentBindingOutput = pnputil.exe /add-driver $componentInf /install 2>&1
    $componentBindingExit = $LASTEXITCODE
    $componentBound = Test-ApoChildBound
    Add-Check $checks 'bind.componentChildBound' $componentBound `
        ($componentBindingOutput -join [Environment]::NewLine)
    if ($componentBindingExit -ne 0 -and -not $componentBound) {
        throw 'Failed to bind the staged componentized APO package.'
    }
    $journal.packagesAfter = @(Get-JamesDspPackages)
    $journal['componentBindingCompleted'] = $true
    Write-Report ([PSCustomObject] $journal)
    exit 0
}

if ($Action -eq 'ValidateInstalled') {
    $componentPackagePresent = @($currentPackages | Where-Object {
        $_.originalName -ieq 'ComponentizedJamesDspApo.inf'
    }).Count -eq 1
    $extensionPackagePresent = @($currentPackages | Where-Object {
        $_.originalName -ieq 'JamesDspAudioExtension.inf'
    }).Count -eq 1
    Add-Check $checks 'validate.componentPackagePresent' $componentPackagePresent `
        'Exactly one staged componentized JamesDSP APO package is required.'
    Add-Check $checks 'validate.extensionPackagePresent' $extensionPackagePresent `
        'Exactly one installed JamesDSP audio extension package is required.'
    Add-Check $checks 'validate.certificateRootTrusted' `
        (Test-CertificatePresent 'Root' $certificateThumbprint) `
        'The experiment certificate must be present in LocalMachine Root while installed.'
    Add-Check $checks 'validate.certificatePublisherTrusted' `
        (Test-CertificatePresent 'TrustedPublisher' $certificateThumbprint) `
        'The experiment certificate must be present in LocalMachine TrustedPublisher while installed.'

    $installedAssessmentPath = Join-Path (Split-Path -Parent $JournalPath) 'installed-endpoint-assessment.json'
    Remove-Item -LiteralPath $installedAssessmentPath -Force -ErrorAction SilentlyContinue
    $savedErrorPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    $assessmentOutput = & $resolvedInspector --plan-attachment `
        $artifact.endpointId $apoDll --output $installedAssessmentPath 2>&1
    $assessmentPassed = Test-Path -LiteralPath $installedAssessmentPath -PathType Leaf
    if (-not $assessmentPassed) {
        $snapshotPath = Join-Path (Split-Path -Parent $JournalPath) 'installed-endpoint-snapshot.json'
        & $resolvedInspector --output $snapshotPath | Out-Null
        if (Test-Path -LiteralPath $snapshotPath -PathType Leaf) {
            $snapshot = Get-Content -LiteralPath $snapshotPath -Raw | ConvertFrom-Json
            $activeReplacement = @($snapshot.endpoints | Where-Object {
                $_.displayName -eq $artifact.endpointName -and $_.state -eq 'active'
            }) | Select-Object -First 1
            if ($null -ne $activeReplacement) {
                $assessmentOutput = & $resolvedInspector --plan-attachment `
                    $activeReplacement.id $apoDll --output $installedAssessmentPath 2>&1
                $assessmentPassed = Test-Path -LiteralPath $installedAssessmentPath -PathType Leaf
            }
        }
    }
    $ErrorActionPreference = $savedErrorPreference
    Add-Check $checks 'validate.endpointAssessmentGenerated' $assessmentPassed `
        ($assessmentOutput -join [Environment]::NewLine)
    if ($assessmentPassed) {
        $installedAssessment = Get-Content -LiteralPath $installedAssessmentPath -Raw | ConvertFrom-Json
        Add-Check $checks 'validate.endpointCompositeAssociation' `
            ($installedAssessment.assessment.jamesDspAlreadyInCompositeList -eq $true -and
             $installedAssessment.assessment.strategy -eq 'alreadyListedInCompositeEndpointEffects') `
            "Installed endpoint strategy is $($installedAssessment.assessment.strategy)."
    }
    $journal.packagesAfter = $currentPackages
    Write-Report ([PSCustomObject] $journal)
    if (@($checks | Where-Object { -not $_.passed }).Count -ne 0) {
        exit 1
    }
    exit 0
}

if ($Action -eq 'CleanupAssociation') {
    Add-Check $checks 'cleanup.administrator' $isAdministrator `
        'Association cleanup must run in an elevated PowerShell process.'
    Add-Check $checks 'cleanup.explicitConfirmation' $ConfirmMachineMutation.IsPresent `
        'Association cleanup requires -ConfirmMachineMutation.'
    Add-Check $checks 'cleanup.targetDeviceInstanceId' `
        (-not [string]::IsNullOrWhiteSpace($TargetDeviceInstanceId)) `
        'Association cleanup requires -TargetDeviceInstanceId for the controlled endpoint.'
    Add-Check $checks 'cleanup.noJamesDspPackages' ($currentPackages.Count -eq 0) `
        "Found $($currentPackages.Count) staged Audio4Linux Community driver package(s)."
    Add-Check $checks 'cleanup.certificateNotRootTrusted' `
        (-not (Test-CertificatePresent 'Root' $certificateThumbprint)) `
        'The experiment certificate must already be absent from LocalMachine Root.'
    Add-Check $checks 'cleanup.certificateNotPublisherTrusted' `
        (-not (Test-CertificatePresent 'TrustedPublisher' $certificateThumbprint)) `
        'The experiment certificate must already be absent from LocalMachine TrustedPublisher.'
    if (@($checks | Where-Object { -not $_.passed }).Count -ne 0) {
        Write-Report ([PSCustomObject] $journal)
        exit 1
    }

    $interfaceValues = @(Remove-ControlledInterfaceAssociationValues $TargetDeviceInstanceId)
    $journal['interfaceAssociationCleanup'] = $interfaceValues
    $removedValueCount = $interfaceValues.Count
    Add-Check $checks 'cleanup.valuesRemoved' ($removedValueCount -gt 0) `
        "Removed $removedValueCount experiment-owned endpoint FX value(s)."
    if ($removedValueCount -gt 0) {
        $journal['endpointRestart'] = Restart-ControlledEndpoint $TargetDeviceInstanceId
    }
    $cleanupVerification = Test-EndpointAssociationFingerprint `
        $artifact.endpointId $artifact.endpointName $artifact.associationPreconditionFingerprint
    Add-Check $checks 'cleanup.endpointFingerprint' $cleanupVerification.passed $cleanupVerification.detail
    Write-Report ([PSCustomObject] $journal)
    if (@($checks | Where-Object { -not $_.passed }).Count -ne 0) {
        exit 1
    }
    exit 0
}

if ($Action -eq 'RecreateEndpoint') {
    Add-Check $checks 'recreate.administrator' $isAdministrator `
        'Endpoint recreation must run in an elevated PowerShell process.'
    Add-Check $checks 'recreate.explicitConfirmation' $ConfirmMachineMutation.IsPresent `
        'Endpoint recreation requires -ConfirmMachineMutation.'
    Add-Check $checks 'recreate.targetDeviceInstanceId' `
        (-not [string]::IsNullOrWhiteSpace($TargetDeviceInstanceId)) `
        'Endpoint recreation requires -TargetDeviceInstanceId for the controlled endpoint.'
    Add-Check $checks 'recreate.targetHardwareId' `
        (-not [string]::IsNullOrWhiteSpace($TargetHardwareId)) `
        'Endpoint recreation requires the original endpoint hardware ID.'
    Add-Check $checks 'recreate.originalDriverInf' `
        (-not [string]::IsNullOrWhiteSpace($OriginalEndpointDriverInfPath) -and
         (Test-Path -LiteralPath $OriginalEndpointDriverInfPath -PathType Leaf)) `
        'Endpoint recreation requires an exported original endpoint driver INF.'
    Add-Check $checks 'recreate.devcon' `
        (-not [string]::IsNullOrWhiteSpace($DevConPath) -and
         (Test-Path -LiteralPath $DevConPath -PathType Leaf)) `
        'Endpoint recreation requires devcon.exe from the Windows Driver Kit.'
    Add-Check $checks 'recreate.noJamesDspPackages' ($currentPackages.Count -eq 0) `
        "Found $($currentPackages.Count) staged Audio4Linux Community driver package(s)."
    Add-Check $checks 'recreate.certificateNotRootTrusted' `
        (-not (Test-CertificatePresent 'Root' $certificateThumbprint)) `
        'The experiment certificate must already be absent from LocalMachine Root.'
    Add-Check $checks 'recreate.certificateNotPublisherTrusted' `
        (-not (Test-CertificatePresent 'TrustedPublisher' $certificateThumbprint)) `
        'The experiment certificate must already be absent from LocalMachine TrustedPublisher.'
    if (@($checks | Where-Object { -not $_.passed }).Count -ne 0) {
        Write-Report ([PSCustomObject] $journal)
        exit 1
    }

    $removeOutput = & $DevConPath remove "@$TargetDeviceInstanceId" 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw "Failed to remove controlled endpoint device '$TargetDeviceInstanceId': $($removeOutput -join [Environment]::NewLine)"
    }
    Start-Sleep -Seconds 2
    $installOutput = & $DevConPath install $OriginalEndpointDriverInfPath $TargetHardwareId 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw "Failed to recreate controlled endpoint from its original driver: $($installOutput -join [Environment]::NewLine)"
    }
    Start-Sleep -Seconds 3
    $journal['endpointRecreation'] = [PSCustomObject]@{
        removedDeviceInstanceId = $TargetDeviceInstanceId
        originalDriverInfPath = $OriginalEndpointDriverInfPath
        targetHardwareId = $TargetHardwareId
        removalOutput = ($removeOutput -join [Environment]::NewLine)
        installationOutput = ($installOutput -join [Environment]::NewLine)
    }
    $recreateVerification = Test-EndpointAssociationFingerprint `
        $artifact.endpointId $artifact.endpointName $artifact.associationPreconditionFingerprint
    Add-Check $checks 'recreate.endpointFingerprint' $recreateVerification.passed $recreateVerification.detail
    Write-Report ([PSCustomObject] $journal)
    if (-not $recreateVerification.passed) {
        exit 1
    }
    exit 0
}

if (-not (Test-Path -LiteralPath $JournalPath -PathType Leaf)) {
    throw 'Restore requires the installation journal path created by Install.'
}
$installedJournal = Get-Content -LiteralPath $JournalPath -Raw | ConvertFrom-Json
Add-Check $checks 'restore.administrator' $isAdministrator `
    'Restore must run in an elevated PowerShell process.'
Add-Check $checks 'restore.explicitConfirmation' $ConfirmMachineMutation.IsPresent `
    'Restore requires -ConfirmMachineMutation.'
Add-Check $checks 'restore.installJournal' ($installedJournal.installAttempted -eq $true) `
    'Restore requires a journal from an attempted installation.'
if (@($checks | Where-Object { -not $_.passed -and $_.name -notlike 'endpoint.fingerprintCurrent' -and $_.name -notlike 'machine.*' }).Count -ne 0) {
    Write-Report ([PSCustomObject] $journal)
    exit 1
}

$journal.restoreAttempted = $true
$installedPackages = @(Get-JamesDspPackages)
$journal.packagesBefore = $installedPackages
Save-Journal ([PSCustomObject] $journal)
foreach ($package in @($installedPackages | Where-Object {
    $_.originalName -ieq 'JamesDspAudioExtension.inf'
})) {
    pnputil.exe /delete-driver $package.publishedName /uninstall | Out-Null
    if ($LASTEXITCODE -ne 0) {
        throw "Failed to remove extension driver package $($package.publishedName)."
    }
    $journal.packagesAfter = @(Get-JamesDspPackages)
    Save-Journal ([PSCustomObject] $journal)
}
foreach ($package in @(Get-JamesDspPackages | Where-Object {
    $_.originalName -ieq 'ComponentizedJamesDspApo.inf'
})) {
    pnputil.exe /delete-driver $package.publishedName /uninstall | Out-Null
    if ($LASTEXITCODE -ne 0) {
        throw "Failed to remove componentized APO package $($package.publishedName)."
    }
    $journal.packagesAfter = @(Get-JamesDspPackages)
    Save-Journal ([PSCustomObject] $journal)
}
if ($installedJournal.certificateAddedToTrustedPublisher -eq $true -and
    (Test-CertificatePresent 'TrustedPublisher' $installedJournal.certificateThumbprint)) {
    certutil.exe -delstore TrustedPublisher $installedJournal.certificateThumbprint | Out-Null
    if ($LASTEXITCODE -ne 0) {
        throw 'Failed to remove the development certificate from LocalMachine TrustedPublisher.'
    }
    Save-Journal ([PSCustomObject] $journal)
}
if ($installedJournal.certificateAddedToRoot -eq $true -and
    (Test-CertificatePresent 'Root' $installedJournal.certificateThumbprint)) {
    certutil.exe -delstore Root $installedJournal.certificateThumbprint | Out-Null
    if ($LASTEXITCODE -ne 0) {
        throw 'Failed to remove the development certificate from LocalMachine Root.'
    }
    Save-Journal ([PSCustomObject] $journal)
}
if (-not [string]::IsNullOrWhiteSpace($TargetDeviceInstanceId)) {
    $interfaceValues = @(Remove-ControlledInterfaceAssociationValues $TargetDeviceInstanceId)
    $journal['interfaceAssociationCleanup'] = $interfaceValues
    if ($interfaceValues.Count -gt 0) {
        $journal['endpointRestart'] = Restart-ControlledEndpoint $TargetDeviceInstanceId
    }
    Save-Journal ([PSCustomObject] $journal)
}
$journal.packagesAfter = @(Get-JamesDspPackages)
$restoreVerification = Test-EndpointAssociationFingerprint `
    $installedJournal.endpointId $installedJournal.endpointName $installedJournal.associationPreconditionFingerprint
Add-Check $checks 'restore.endpointFingerprint' $restoreVerification.passed $restoreVerification.detail
Write-Report ([PSCustomObject] $journal)
if (-not $restoreVerification.passed -or $journal.packagesAfter.Count -ne 0) {
    exit 1
}
