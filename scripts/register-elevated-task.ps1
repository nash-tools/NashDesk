#Requires -RunAsAdministrator
<#
.SYNOPSIS
    Registers an elevated Scheduled Task ("NashDeskHostElevated") and Desktop shortcut
    so NashDesk Host can run with highest privileges (UIPI touch/keyboard + MTT VDD control).
#>
[CmdletBinding()]
param(
    [string]$ExePath = 'D:\GitHub\nas-tools\NashDesk\build-host-release\nashdesk_host.exe',
    [switch]$Unregister
)

$ErrorActionPreference = 'Stop'
$taskName = 'NashDeskHostElevated'

if ($Unregister) {
    Unregister-ScheduledTask -TaskName $taskName -Confirm:$false -ErrorAction SilentlyContinue
    Write-Host "Unregistered scheduled task $taskName." -ForegroundColor Yellow
    exit 0
}

if (-not (Test-Path $ExePath)) {
    throw "Executable not found: $ExePath. Run scripts/build-host.ps1 first."
}

$action = New-ScheduledTaskAction -Execute $ExePath
$trigger = New-ScheduledTaskTrigger -AtLogOn -User "$env:USERDOMAIN\$env:USERNAME"
$principal = New-ScheduledTaskPrincipal -UserId "$env:USERDOMAIN\$env:USERNAME" -LogonType Interactive -RunLevel Highest
$settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit (New-TimeSpan -Seconds 0)

Register-ScheduledTask -TaskName $taskName -Action $action -Trigger $trigger -Principal $principal -Settings $settings -Force | Out-Null
Write-Host "Registered elevated task '$taskName' for $ExePath." -ForegroundColor Green
Write-Host "Launch anytime via: schtasks /run /tn $taskName" -ForegroundColor Cyan
