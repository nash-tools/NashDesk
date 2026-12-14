<#
.SYNOPSIS
    Deploys the built NashDesk APK to the Redmi Note 14 Pro+ 5G via Wireless ADB.
#>
[CmdletBinding()]
param(
    [string]$Target = '',
    [ValidateSet('Debug', 'Release')]
    [string]$Variant = 'Debug'
)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
$env:PATH = "C:\Program Files (x86)\Android\android-sdk\platform-tools;$env:PATH"

if ($Target) {
    adb connect $Target | Out-Host
}

$devices = (adb devices) -split "`r?`n" | Where-Object { $_ -match '\tdevice$' }
if (-not $devices) {
    throw "No ADB device connected. Pass -Target <IP:PORT> from Wireless Debugging."
}

$serial = if ($Target) { $Target } else { ($devices[0] -split '\s+')[0] }
$apkSub = if ($Variant -eq 'Release') { 'release' } else { 'debug' }
$apkFile = Get-ChildItem (Join-Path $repoRoot "client-android\app\build\outputs\apk\$apkSub") -Filter '*.apk' | Select-Object -First 1
if (-not $apkFile) {
    throw "APK not found. Run scripts/build-android.ps1 -Variant $Variant first."
}

Write-Host "Installing $($apkFile.Name) to $serial..." -ForegroundColor Cyan
adb -s $serial install -r $apkFile.FullName | Out-Host
if ($LASTEXITCODE -ne 0) {
    throw "adb install failed with exit code $LASTEXITCODE"
}
Write-Host "Deployed com.nashdesk.client to $serial." -ForegroundColor Green
