<#
.SYNOPSIS
    Builds the NashDesk Windows 11 host engine (Release x64) using Visual Studio 2026 Enterprise MSVC + Ninja.
#>
[CmdletBinding()]
param(
    [ValidateSet('Release', 'Debug')]
    [string]$Config = 'Release'
)

$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path -Parent $PSScriptRoot
$vsDevCmd = 'C:\Program Files\Microsoft Visual Studio\2026\Enterprise\Common7\Tools\VsDevCmd.bat'
$cmakeExe = 'C:\Program Files\Microsoft Visual Studio\2026\Enterprise\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$ninjaExe = 'C:\Program Files\Microsoft Visual Studio\2026\Enterprise\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'

$srcDir = Join-Path $repoRoot 'host-windows'
$buildDir = Join-Path $repoRoot "build-host-$($Config.ToLower())"

$cmd = "`"$vsDevCmd`" -arch=amd64 -host_arch=amd64 && `"$cmakeExe`" -S `"$srcDir`" -B `"$buildDir`" -G Ninja -DCMAKE_MAKE_PROGRAM=`"$ninjaExe`" -DCMAKE_BUILD_TYPE=$Config && `"$cmakeExe`" --build `"$buildDir`""
cmd /c $cmd
if ($LASTEXITCODE -ne 0) {
    throw "Host build failed with exit code $LASTEXITCODE"
}

$exePath = Join-Path $buildDir 'nashdesk_host.exe'
Write-Host "Built: $exePath" -ForegroundColor Green
