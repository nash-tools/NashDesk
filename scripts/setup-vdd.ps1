#Requires -RunAsAdministrator
<#
.SYNOPSIS
    Installs MTT Virtual Display Driver (pinned strictly to GitHub Release 26.12.3, IddCx 1.11)
    and configures C:\VirtualDisplayDriver\vdd_settings.xml for NashDesk (RTX 5050, 2712x1220@120Hz).
#>
[CmdletBinding()]
param(
    [string]$InstallRoot = 'C:\VirtualDisplayDriver',
    [string]$GpuSpec = 'NVIDIA GeForce RTX 5050 Laptop GPU,1',
    [int]$Width = 2712,
    [int]$Height = 1220,
    [int]$RefreshHz = 120
)

$ErrorActionPreference = 'Stop'

# Pinned GitHub Release 26.12.3 (IddCx 1.11, SignPath-signed) — NEVER use WinGet 25.7.23
$VddUrl = 'https://github.com/VirtualDrivers/Virtual-Display-Driver/releases/download/26.12.3/VirtualDisplayDriver-x64.Driver.Only.zip'
$NefConUrl = 'https://github.com/nefarius/nefcon/releases/download/v1.14.0/nefcon_v1.14.0.zip'

function Invoke-VerifiedDownload {
    param([string]$Uri, [string]$OutFile)
    $parent = Split-Path -Parent $OutFile
    New-Item -ItemType Directory -Path $parent -Force | Out-Null

    $py = Get-Command python -ErrorAction SilentlyContinue
    if ($py) {
        $script = @"
import os, ssl, urllib.request
ca = os.environ.get('SSL_CERT_FILE') or os.environ.get('REQUESTS_CA_BUNDLE')
ctx = ssl.create_default_context(cafile=ca) if ca else ssl.create_default_context()
req = urllib.request.Request(r'$Uri', headers={'User-Agent': 'NashDesk-Setup'})
with urllib.request.urlopen(req, context=ctx, timeout=60) as resp, open(r'$OutFile', 'wb') as f:
    f.write(resp.read())
"@
        & $py.Source -c $script
        if ($LASTEXITCODE -eq 0 -and (Test-Path $OutFile)) {
            return
        }
    }
    Invoke-WebRequest -Uri $Uri -OutFile $OutFile -UseBasicParsing -ErrorAction Stop
}

New-Item -ItemType Directory -Path $InstallRoot -Force | Out-Null
$stageDir = Join-Path $InstallRoot 'staging_26.12.3'
$toolsDir = Join-Path $InstallRoot 'tools'
New-Item -ItemType Directory -Path $stageDir -Force | Out-Null
New-Item -ItemType Directory -Path $toolsDir -Force | Out-Null

# 1. Stage vdd_settings.xml BEFORE installing/enabling driver
$settingsPath = Join-Path $InstallRoot 'vdd_settings.xml'
$vddXml = @"
<?xml version='1.0' encoding='utf-8'?>
<vdd_settings>
    <monitors>
        <count>1</count>
    </monitors>
    <gpu>
        <friendlyname>$GpuSpec</friendlyname>
    </gpu>
    <global>
        <g_refresh_rate>$RefreshHz</g_refresh_rate>
        <g_refresh_rate>60</g_refresh_rate>
    </global>
    <resolutions>
        <resolution>
            <width>$Width</width>
            <height>$Height</height>
            <refresh_rate>$RefreshHz</refresh_rate>
        </resolution>
        <resolution>
            <width>$Width</width>
            <height>$Height</height>
            <refresh_rate>60</refresh_rate>
        </resolution>
        <resolution>
            <width>$Height</width>
            <height>$Width</height>
            <refresh_rate>$RefreshHz</refresh_rate>
        </resolution>
        <resolution>
            <width>$Height</width>
            <height>$Width</height>
            <refresh_rate>60</refresh_rate>
        </resolution>
    </resolutions>
    <logging>
        <SendLogsThroughPipe>true</SendLogsThroughPipe>
        <logging>false</logging>
        <debuglogging>false</debuglogging>
    </logging>
    <colour>
        <SDR10bit>false</SDR10bit>
        <HDRPlus>false</HDRPlus>
        <ColourFormat>RGB</ColourFormat>
    </colour>
    <cursor>
        <HardwareCursor>true</HardwareCursor>
        <CursorMaxX>128</CursorMaxX>
        <CursorMaxY>128</CursorMaxY>
        <AlphaCursorSupport>true</AlphaCursorSupport>
    </cursor>
    <edid_integration>
        <enabled>false</enabled>
        <auto_configure_from_edid>false</auto_configure_from_edid>
        <override_manual_settings>false</override_manual_settings>
        <fallback_on_error>true</fallback_on_error>
    </edid_integration>
    <hdr_advanced>
        <hdr10_static_metadata>
            <enabled>false</enabled>
        </hdr10_static_metadata>
        <color_primaries>
            <enabled>false</enabled>
        </color_primaries>
        <color_space>
            <enabled>false</enabled>
        </color_space>
    </hdr_advanced>
    <auto_resolutions>
        <enabled>false</enabled>
        <source_priority>manual</source_priority>
    </auto_resolutions>
    <color_advanced>
        <bit_depth_management>
            <auto_select_from_color_space>false</auto_select_from_color_space>
            <force_bit_depth>8</force_bit_depth>
            <fp16_surface_support>true</fp16_surface_support>
        </bit_depth_management>
    </color_advanced>
</vdd_settings>
"@
[System.IO.File]::WriteAllText($settingsPath, $vddXml, [System.Text.UTF8Encoding]::new($false))
Write-Host "Wrote $settingsPath" -ForegroundColor Cyan

# Ensure registry VDDPATH points to $InstallRoot
$regPath = 'HKLM:\SOFTWARE\MikeTheTech\VirtualDisplayDriver'
New-Item -Path $regPath -Force | Out-Null
New-ItemProperty -Path $regPath -Name 'VDDPATH' -Value $InstallRoot -PropertyType String -Force | Out-Null

# 2. Download and extract MTT VDD 26.12.3 & NefCon v1.14.0
$vddZip = Join-Path $stageDir 'VirtualDisplayDriver-x64.Driver.Only.zip'
$nefZip = Join-Path $stageDir 'nefcon_v1.14.0.zip'

Write-Host 'Downloading MTT VDD 26.12.3 driver-only package...' -ForegroundColor Cyan
Invoke-VerifiedDownload -Uri $VddUrl -OutFile $vddZip
Write-Host 'Downloading NefCon v1.14.0...' -ForegroundColor Cyan
Invoke-VerifiedDownload -Uri $NefConUrl -OutFile $nefZip

$driverExtract = Join-Path $stageDir 'driver'
$nefExtract = Join-Path $toolsDir 'nefcon'
Expand-Archive -Path $vddZip -DestinationPath $driverExtract -Force
Expand-Archive -Path $nefZip -DestinationPath $nefExtract -Force

$infFile = Get-ChildItem -Path $driverExtract -Recurse -Filter 'MttVDD.inf' | Select-Object -First 1
if (-not $infFile) {
    throw "MttVDD.inf not found inside $driverExtract"
}
$catFile = Get-ChildItem -Path $infFile.DirectoryName -Filter '*.cat' | Select-Object -First 1
$dllFile = Get-ChildItem -Path $infFile.DirectoryName -Filter 'MttVDD.dll' | Select-Object -First 1
$nefConExe = Get-ChildItem -Path $nefExtract -Recurse -Filter 'nefconw.exe' | Where-Object { $_.FullName -match '\\x64\\' } | Select-Object -First 1
if (-not $nefConExe) {
    throw "x64 nefconw.exe not found inside $nefExtract"
}

Write-Host "Driver INF: $($infFile.FullName)" -ForegroundColor Gray
if ($dllFile) {
    Write-Host "Driver DLL Version: $($dllFile.VersionInfo.FileVersion)" -ForegroundColor Gray
}

# 3. Verify signature & import SignPath cert to TrustedPublisher
if ($catFile) {
    $sig = Get-AuthenticodeSignature -FilePath $catFile.FullName
    Write-Host "Catalog Signature Status: $($sig.Status) | Subject: $($sig.SignerCertificate.Subject)" -ForegroundColor Gray
    if ($sig.SignerCertificate) {
        $certBytes = $sig.SignerCertificate.Export([System.Security.Cryptography.X509Certificates.X509ContentType]::Cert)
        $cerPath = Join-Path $stageDir "$($sig.SignerCertificate.Thumbprint).cer"
        [System.IO.File]::WriteAllBytes($cerPath, $certBytes)
        Import-Certificate -FilePath $cerPath -CertStoreLocation 'Cert:\LocalMachine\TrustedPublisher' | Out-Null
        Write-Host "Imported TrustedPublisher cert $($sig.SignerCertificate.Thumbprint)" -ForegroundColor Cyan
    }
}

# 4. Install Root\MttVDD if not already installed
$existing = Get-PnpDevice -Class Display -ErrorAction SilentlyContinue | Where-Object {
    ($_.HardwareID -join ',') -match 'Root\\MttVDD' -or $_.InstanceId -like 'ROOT\MTTVDD\*'
}
if (-not $existing) {
    Write-Host "Installing Root\MttVDD via nefconw.exe..." -ForegroundColor Cyan
    & $nefConExe.FullName install $infFile.FullName 'Root\MttVDD'
    if ($LASTEXITCODE -ne 0) {
        throw "nefconw.exe install failed with exit code $LASTEXITCODE"
    }
    Start-Sleep -Seconds 3
} else {
    Write-Host "Root\MttVDD already present ($($existing.InstanceId)); updating driver via pnputil..." -ForegroundColor Yellow
    pnputil /add-driver $infFile.FullName /install | Out-Host
}

$dev = Get-PnpDevice -Class Display -ErrorAction SilentlyContinue | Where-Object {
    ($_.HardwareID -join ',') -match 'Root\\MttVDD' -or $_.InstanceId -like 'ROOT\MTTVDD\*'
}
$dev | Select-Object Status, FriendlyName, InstanceId, Manufacturer | Format-Table -AutoSize
