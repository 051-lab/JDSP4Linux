[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [ValidateSet('Status', 'Enable', 'Restore')]
    [string] $Action,

    [Parameter(Mandatory)]
    [string] $JournalPath,

    [switch] $ConfirmBootConfigurationMutation
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Test-IsAdministrator {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = [Security.Principal.WindowsPrincipal]::new($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Get-TestSigningStatus {
    $output = bcdedit /enum '{current}' 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw 'Unable to query BCD test-signing state.'
    }
    return [PSCustomObject]@{
        enabled = [bool]($output -match 'testsigning\s+Yes')
        output = ($output -join [Environment]::NewLine)
    }
}

function Save-Journal {
    param([object] $Report)
    $parent = Split-Path -Parent $JournalPath
    if (-not [string]::IsNullOrWhiteSpace($parent)) {
        New-Item -ItemType Directory -Path $parent -Force | Out-Null
    }
    $Report | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $JournalPath -Encoding utf8
    $Report | ConvertTo-Json -Depth 6
}

$isAdministrator = Test-IsAdministrator
if (-not $isAdministrator) {
    throw 'Test-signing state operations must run in an elevated PowerShell process.'
}

$status = Get-TestSigningStatus
$secureBootEnabled = Confirm-SecureBootUEFI
$report = [ordered]@{
    schemaVersion = 1
    action = $Action
    generatedAtUtc = [DateTime]::UtcNow.ToString('o')
    isAdministrator = $isAdministrator
    secureBootEnabled = $secureBootEnabled
    previousTestSigningEnabled = $status.enabled
    currentTestSigningEnabled = $status.enabled
    mutationAttempted = $false
    bcdChanged = $false
    restartRequired = $false
    restored = $false
    bcdOutputBefore = $status.output
}

if ($Action -eq 'Status') {
    Save-Journal ([PSCustomObject] $report)
    exit 0
}

if (-not $ConfirmBootConfigurationMutation.IsPresent) {
    throw 'Enable and Restore require -ConfirmBootConfigurationMutation.'
}

if ($Action -eq 'Enable') {
    if ($secureBootEnabled) {
        throw 'Secure Boot is enabled; Windows will not allow this test-signing experiment.'
    }
    if ((Test-Path -LiteralPath $JournalPath -PathType Leaf) -and $status.enabled) {
        $existingJournal = Get-Content -LiteralPath $JournalPath -Raw | ConvertFrom-Json
        if ($existingJournal.action -eq 'Enable' -and $existingJournal.bcdChanged -eq $true) {
            $existingJournal | ConvertTo-Json -Depth 6
            exit 0
        }
    }
    if (-not $status.enabled) {
        $report.mutationAttempted = $true
        Save-Journal ([PSCustomObject] $report) | Out-Null
        bcdedit /set testsigning on | Out-Null
        if ($LASTEXITCODE -ne 0) {
            throw 'Failed to enable BCD test-signing state.'
        }
        $report.bcdChanged = $true
        $report.restartRequired = $true
    }
    $current = Get-TestSigningStatus
    $report.currentTestSigningEnabled = $current.enabled
    $report['bcdOutputAfter'] = $current.output
    $report['enabledAtUtc'] = [DateTime]::UtcNow.ToString('o')
    Save-Journal ([PSCustomObject] $report)
    exit 0
}

if (-not (Test-Path -LiteralPath $JournalPath -PathType Leaf)) {
    throw 'Restore requires the boot-state journal created by Enable.'
}
$enabledJournal = Get-Content -LiteralPath $JournalPath -Raw | ConvertFrom-Json
$previousTestSigningEnabled =
    [bool]([string]$enabledJournal.bcdOutputBefore -match 'testsigning\s+Yes')
if (-not $previousTestSigningEnabled) {
    $report.mutationAttempted = $true
    Save-Journal ([PSCustomObject] $report) | Out-Null
    bcdedit /set testsigning off | Out-Null
    if ($LASTEXITCODE -ne 0) {
        throw 'Failed to restore BCD test-signing state.'
    }
    $report.bcdChanged = $true
    $report.restartRequired = $true
}
$current = Get-TestSigningStatus
$report.previousTestSigningEnabled = $previousTestSigningEnabled
$report.currentTestSigningEnabled = $current.enabled
$report.restored = $true
$report['restoredAtUtc'] = [DateTime]::UtcNow.ToString('o')
$report['bcdOutputAfter'] = $current.output
Save-Journal ([PSCustomObject] $report)
