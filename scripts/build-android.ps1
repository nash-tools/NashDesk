<#
.SYNOPSIS
    Builds the NashDesk Android client APK (arm64-v8a ONLY) and verifies native ABI contents.
#>
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')]
    [string]$Variant = 'Debug'
)

$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path -Parent $PSScriptRoot
$androidDir = Join-Path $repoRoot 'client-android'

# Override stale JAVA_HOME if pointing to missing jdk-21.0.8
$jdkPath = 'C:\Program Files\Android\openjdk\jdk-21.0.13.1'
if (-not (Test-Path "$jdkPath\bin\java.exe")) {
    throw "Expected OpenJDK 21 at $jdkPath"
}
$env:JAVA_HOME = $jdkPath
$env:ANDROID_HOME = 'C:\Program Files (x86)\Android\android-sdk'
$env:ANDROID_SDK_ROOT = $env:ANDROID_HOME
$env:PATH = "$jdkPath\bin;$env:ANDROID_HOME\platform-tools;$env:PATH"

# Ensure local.properties exists
$localProps = Join-Path $androidDir 'local.properties'
if (-not (Test-Path $localProps)) {
    [System.IO.File]::WriteAllText($localProps, "sdk.dir=C\:\\Program Files (x86)\\Android\\android-sdk`r`n")
}

# Locate Gradle (prefer wrapper if present, else cached Gradle 9.1 / 9.2)
$gradlew = Join-Path $androidDir 'gradlew.bat'
$gradleCmd = $null
if (Test-Path $gradlew) {
    $gradleCmd = $gradlew
} else {
    $cached = Get-ChildItem "$env:USERPROFILE\.gradle\wrapper\dists" -Recurse -Filter 'gradle.bat' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $cached) {
        throw 'No gradlew.bat or cached Gradle binary found.'
    }
    $gradleCmd = $cached.FullName
}

$gradleArgs = @("assemble$Variant", '--no-daemon')

# If running behind local sandbox proxy with SSL_CERT_FILE, wire JVM proxy & truststore cleanly
if ($env:https_proxy -match 'http://([^:]+):(\d+)') {
    $pHost = $Matches[1]
    $pPort = $Matches[2]
    $jvmOpts = "-Dhttp.proxyHost=$pHost -Dhttp.proxyPort=$pPort -Dhttps.proxyHost=$pHost -Dhttps.proxyPort=$pPort"
    if ($env:SSL_CERT_FILE -and (Test-Path $env:SSL_CERT_FILE)) {
        $trustStore = Join-Path $androidDir '.gradle\proxy_truststore.jks'
        New-Item -ItemType Directory -Path (Split-Path -Parent $trustStore) -Force | Out-Null
        if (-not (Test-Path $trustStore)) {
            Copy-Item "$jdkPath\lib\security\cacerts" $trustStore -Force
            & "$jdkPath\bin\keytool.exe" -importcert -noprompt -trustcacerts -alias sandboxproxy -file $env:SSL_CERT_FILE -keystore $trustStore -storepass changeit | Out-Null
        }
        $jvmOpts += " -Djavax.net.ssl.trustStore=`"$trustStore`" -Djavax.net.ssl.trustStorePassword=changeit"
    }
    $env:GRADLE_OPTS = $jvmOpts
}

Push-Location $androidDir
try {
    & $gradleCmd @gradleArgs
    if ($LASTEXITCODE -ne 0) {
        throw "Gradle build failed with exit code $LASTEXITCODE"
    }
} finally {
    Pop-Location
}

$apkSub = if ($Variant -eq 'Release') { 'release' } else { 'debug' }
$apkFile = Get-ChildItem (Join-Path $androidDir "app\build\outputs\apk\$apkSub") -Filter '*.apk' | Select-Object -First 1
if (-not $apkFile) {
    throw "Built APK not found under app\build\outputs\apk\$apkSub"
}

Write-Host "Built APK: $($apkFile.FullName)" -ForegroundColor Green

# Verify ONLY arm64-v8a native libs exist in the APK
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [System.IO.Compression.ZipFile]::OpenRead($apkFile.FullName)
try {
    $libEntries = $zip.Entries | Where-Object { $_.FullName -like 'lib/*' } | Select-Object -ExpandProperty FullName
    Write-Host '=== Native libraries in APK ===' -ForegroundColor Cyan
    $libEntries | ForEach-Object { Write-Host "  $_" }
    $nonArm64 = $libEntries | Where-Object { $_ -notlike 'lib/arm64-v8a/*' }
    if ($nonArm64) {
        throw "ABI violation: found non-arm64-v8a libraries: $($nonArm64 -join ', ')"
    }
    if (-not ($libEntries | Where-Object { $_ -like 'lib/arm64-v8a/libnashdesk_client.so' })) {
        throw 'Missing lib/arm64-v8a/libnashdesk_client.so in APK!'
    }
    Write-Host 'ABI Check PASSED: arm64-v8a ONLY.' -ForegroundColor Green
} finally {
    $zip.Dispose()
}
