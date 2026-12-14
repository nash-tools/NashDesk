#Requires -RunAsAdministrator
<#
.SYNOPSIS
    Configures scoped Windows Defender Firewall rules (Private profile only) for NashDesk v1.
#>
[CmdletBinding()]
param(
    [int]$ControlPort = 48200,
    [int]$VideoPort = 48201,
    [switch]$RemoveOnly
)

$ErrorActionPreference = 'Stop'

$ruleNames = @(
    'NashDesk-Control-TCP-In',
    'NashDesk-Control-TCP-Out',
    'NashDesk-Video-UDP-In',
    'NashDesk-Video-UDP-Out',
    'NashDesk-mDNS-UDP-In',
    'NashDesk-mDNS-UDP-Out'
)

foreach ($name in $ruleNames) {
    Get-NetFirewallRule -DisplayName $name -ErrorAction SilentlyContinue | Remove-NetFirewallRule -ErrorAction SilentlyContinue
}

if ($RemoveOnly) {
    Write-Host 'Removed all NashDesk firewall rules.' -ForegroundColor Yellow
    exit 0
}

$rules = @(
    @{ Name = 'NashDesk-Control-TCP-In';  Dir = 'Inbound';  Proto = 'TCP'; Port = $ControlPort; Desc = 'NashDesk encrypted control and input channel (Private LAN)' },
    @{ Name = 'NashDesk-Control-TCP-Out'; Dir = 'Outbound'; Proto = 'TCP'; Port = $ControlPort; Desc = 'NashDesk encrypted control and input channel (Private LAN)' },
    @{ Name = 'NashDesk-Video-UDP-In';    Dir = 'Inbound';  Proto = 'UDP'; Port = $VideoPort;   Desc = 'NashDesk low-latency video stream (Private LAN)' },
    @{ Name = 'NashDesk-Video-UDP-Out';   Dir = 'Outbound'; Proto = 'UDP'; Port = $VideoPort;   Desc = 'NashDesk low-latency video stream (Private LAN)' },
    @{ Name = 'NashDesk-mDNS-UDP-In';     Dir = 'Inbound';  Proto = 'UDP'; Port = 5353;         Desc = 'NashDesk mDNS LAN discovery (Private LAN)' },
    @{ Name = 'NashDesk-mDNS-UDP-Out';    Dir = 'Outbound'; Proto = 'UDP'; Port = 5353;         Desc = 'NashDesk mDNS LAN discovery (Private LAN)' }
)

foreach ($r in $rules) {
    New-NetFirewallRule `
        -DisplayName $r.Name `
        -Description $r.Desc `
        -Direction $r.Dir `
        -Action Allow `
        -Enabled True `
        -Profile Private `
        -Protocol $r.Proto `
        -LocalPort $r.Port | Out-Null
}

Write-Host 'Configured NashDesk Private-network firewall rules:' -ForegroundColor Green
Get-NetFirewallRule -DisplayName 'NashDesk-*' |
    Select-Object DisplayName, Direction, Action, Profile, Enabled |
    Format-Table -AutoSize
