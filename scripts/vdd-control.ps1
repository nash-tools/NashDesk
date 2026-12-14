#Requires -RunAsAdministrator
<#
.SYNOPSIS
    Manages the NashDesk MTT Virtual Display Driver lifecycle (Attach, Configure, Detach, Status)
    identifying the virtual monitor strictly by PnP / DisplayConfig device identity (never by monitor index).
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('Status', 'Attach', 'Configure', 'Detach')]
    [string]$Action,

    [int]$Width = 2712,
    [int]$Height = 1220,
    [int]$RefreshHz = 120,
    [ValidateSet(100, 125, 150, 175, 200, 225, 250, 300)]
    [int]$DpiPercent = 200
)

$ErrorActionPreference = 'Stop'

$NativeDisplayHelper = @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;

public static class NashDeskDisplayNative
{
    public const int QDC_ONLY_ACTIVE_PATHS = 0x00000002;
    public const int DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME = 1;
    public const int DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME = 2;
    public const int DISPLAYCONFIG_DEVICE_INFO_GET_ADAPTER_NAME = 4;
    public const int DISPLAYCONFIG_DEVICE_INFO_GET_DPI_SCALE = -3;
    public const int DISPLAYCONFIG_DEVICE_INFO_SET_DPI_SCALE = -4;

    public const uint CDS_UPDATEREGISTRY = 0x00000001;
    public const uint CDS_NORESET = 0x10000000;
    public const uint CDS_RESET = 0x40000000;
    public const int DISP_CHANGE_SUCCESSFUL = 0;

    public const uint DM_PELSWIDTH = 0x00080000;
    public const uint DM_PELSHEIGHT = 0x00100000;
    public const uint DM_DISPLAYFREQUENCY = 0x00400000;
    public const uint DM_BITSPERPEL = 0x00040000;
    public const int ENUM_CURRENT_SETTINGS = -1;

    [StructLayout(LayoutKind.Sequential)]
    public struct LUID { public uint LowPart; public int HighPart; }

    [StructLayout(LayoutKind.Sequential)]
    public struct DISPLAYCONFIG_RATIONAL { public uint Numerator; public uint Denominator; }

    [StructLayout(LayoutKind.Sequential)]
    public struct DISPLAYCONFIG_PATH_SOURCE_INFO
    {
        public LUID adapterId;
        public uint id;
        public uint modeInfoIdx;
        public uint statusFlags;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct DISPLAYCONFIG_PATH_TARGET_INFO
    {
        public LUID adapterId;
        public uint id;
        public uint modeInfoIdx;
        public uint outputTechnology;
        public uint rotation;
        public uint scaling;
        public DISPLAYCONFIG_RATIONAL refreshRate;
        public uint scanLineOrdering;
        public bool targetAvailable;
        public uint statusFlags;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct DISPLAYCONFIG_PATH_INFO
    {
        public DISPLAYCONFIG_PATH_SOURCE_INFO sourceInfo;
        public DISPLAYCONFIG_PATH_TARGET_INFO targetInfo;
        public uint flags;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct DISPLAYCONFIG_MODE_INFO
    {
        public uint infoType;
        public uint id;
        public LUID adapterId;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 48)]
        public byte[] data;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct DISPLAYCONFIG_DEVICE_INFO_HEADER
    {
        public int type;
        public uint size;
        public LUID adapterId;
        public uint id;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    public struct DISPLAYCONFIG_SOURCE_DEVICE_NAME
    {
        public DISPLAYCONFIG_DEVICE_INFO_HEADER header;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)]
        public string viewGdiDeviceName;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    public struct DISPLAYCONFIG_TARGET_DEVICE_NAME
    {
        public DISPLAYCONFIG_DEVICE_INFO_HEADER header;
        public uint flags;
        public uint outputTechnology;
        public ushort edidManufactureId;
        public ushort edidProductCodeId;
        public uint connectorInstance;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 64)]
        public string monitorFriendlyDeviceName;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)]
        public string monitorDevicePath;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    public struct DISPLAYCONFIG_ADAPTER_NAME
    {
        public DISPLAYCONFIG_DEVICE_INFO_HEADER header;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)]
        public string adapterDevicePath;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct DISPLAYCONFIG_SOURCE_DPI_SCALE_GET
    {
        public DISPLAYCONFIG_DEVICE_INFO_HEADER header;
        public int minScaleRel;
        public int curScaleRel;
        public int maxScaleRel;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct DISPLAYCONFIG_SOURCE_DPI_SCALE_SET
    {
        public DISPLAYCONFIG_DEVICE_INFO_HEADER header;
        public int scaleRel;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    public struct DEVMODEW
    {
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)]
        public string dmDeviceName;
        public ushort dmSpecVersion;
        public ushort dmDriverVersion;
        public ushort dmSize;
        public ushort dmDriverExtra;
        public uint dmFields;
        public int dmPositionX;
        public int dmPositionY;
        public uint dmDisplayOrientation;
        public uint dmDisplayFixedOutput;
        public short dmColor;
        public short dmDuplex;
        public short dmYResolution;
        public short dmTTOption;
        public short dmCollate;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)]
        public string dmFormName;
        public ushort dmLogPixels;
        public uint dmBitsPerPel;
        public uint dmPelsWidth;
        public uint dmPelsHeight;
        public uint dmDisplayFlags;
        public uint dmDisplayFrequency;
        public uint dmICMMethod;
        public uint dmICMIntent;
        public uint dmMediaType;
        public uint dmDitherType;
        public uint dmReserved1;
        public uint dmReserved2;
        public uint dmPanningWidth;
        public uint dmPanningHeight;
    }

    [DllImport("user32.dll")]
    public static extern int GetDisplayConfigBufferSizes(uint flags, out uint numPathArrayElements, out uint numModeInfoArrayElements);

    [DllImport("user32.dll")]
    public static extern int QueryDisplayConfig(
        uint flags,
        ref uint numPathArrayElements,
        [Out] DISPLAYCONFIG_PATH_INFO[] pathArray,
        ref uint numModeInfoArrayElements,
        [Out] DISPLAYCONFIG_MODE_INFO[] modeInfoArray,
        IntPtr currentTopologyId);

    [DllImport("user32.dll")]
    public static extern int DisplayConfigGetDeviceInfo(ref DISPLAYCONFIG_SOURCE_DEVICE_NAME requestPacket);

    [DllImport("user32.dll")]
    public static extern int DisplayConfigGetDeviceInfo(ref DISPLAYCONFIG_TARGET_DEVICE_NAME requestPacket);

    [DllImport("user32.dll")]
    public static extern int DisplayConfigGetDeviceInfo(ref DISPLAYCONFIG_ADAPTER_NAME requestPacket);

    [DllImport("user32.dll")]
    public static extern int DisplayConfigGetDeviceInfo(ref DISPLAYCONFIG_SOURCE_DPI_SCALE_GET requestPacket);

    [DllImport("user32.dll")]
    public static extern int DisplayConfigSetDeviceInfo(ref DISPLAYCONFIG_SOURCE_DPI_SCALE_SET setPacket);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern bool EnumDisplaySettingsExW(string lpszDeviceName, int iModeNum, ref DEVMODEW lpDevMode, uint dwFlags);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int ChangeDisplaySettingsExW(string lpszDeviceName, ref DEVMODEW lpDevMode, IntPtr hwnd, uint dwflags, IntPtr lParam);

    public class ActiveDisplaySummary
    {
        public string GdiDeviceName { get; set; }
        public string MonitorFriendlyName { get; set; }
        public string MonitorDevicePath { get; set; }
        public string AdapterDevicePath { get; set; }
        public uint Width { get; set; }
        public uint Height { get; set; }
        public uint RefreshHz { get; set; }
        public int DpiPercent { get; set; }
        public int PosX { get; set; }
        public int PosY { get; set; }
        public LUID AdapterId { get; set; }
        public uint SourceId { get; set; }
    }

    private static readonly int[] DpiSteps = new[] { 100, 125, 150, 175, 200, 225, 250, 300, 350, 400, 450, 500 };

    public static List<ActiveDisplaySummary> GetActiveDisplays()
    {
        var result = new List<ActiveDisplaySummary>();
        uint pathCount, modeCount;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, out pathCount, out modeCount) != 0)
            return result;

        var paths = new DISPLAYCONFIG_PATH_INFO[pathCount];
        var modes = new DISPLAYCONFIG_MODE_INFO[modeCount];
        if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, ref pathCount, paths, ref modeCount, modes, IntPtr.Zero) != 0)
            return result;

        for (int i = 0; i < pathCount; i++)
        {
            var src = new DISPLAYCONFIG_SOURCE_DEVICE_NAME();
            src.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            src.header.size = (uint)Marshal.SizeOf(typeof(DISPLAYCONFIG_SOURCE_DEVICE_NAME));
            src.header.adapterId = paths[i].sourceInfo.adapterId;
            src.header.id = paths[i].sourceInfo.id;
            DisplayConfigGetDeviceInfo(ref src);

            var tgt = new DISPLAYCONFIG_TARGET_DEVICE_NAME();
            tgt.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
            tgt.header.size = (uint)Marshal.SizeOf(typeof(DISPLAYCONFIG_TARGET_DEVICE_NAME));
            tgt.header.adapterId = paths[i].targetInfo.adapterId;
            tgt.header.id = paths[i].targetInfo.id;
            DisplayConfigGetDeviceInfo(ref tgt);

            var adp = new DISPLAYCONFIG_ADAPTER_NAME();
            adp.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADAPTER_NAME;
            adp.header.size = (uint)Marshal.SizeOf(typeof(DISPLAYCONFIG_ADAPTER_NAME));
            adp.header.adapterId = paths[i].sourceInfo.adapterId;
            DisplayConfigGetDeviceInfo(ref adp);

            var dpiGet = new DISPLAYCONFIG_SOURCE_DPI_SCALE_GET();
            dpiGet.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_DPI_SCALE;
            dpiGet.header.size = (uint)Marshal.SizeOf(typeof(DISPLAYCONFIG_SOURCE_DPI_SCALE_GET));
            dpiGet.header.adapterId = paths[i].sourceInfo.adapterId;
            dpiGet.header.id = paths[i].sourceInfo.id;
            int dpiPct = 100;
            if (DisplayConfigGetDeviceInfo(ref dpiGet) == 0)
            {
                int recommendedIdx = -dpiGet.minScaleRel;
                int curIdx = recommendedIdx + dpiGet.curScaleRel;
                if (curIdx >= 0 && curIdx < DpiSteps.Length) dpiPct = DpiSteps[curIdx];
            }

            var dm = new DEVMODEW();
            dm.dmSize = (ushort)Marshal.SizeOf(typeof(DEVMODEW));
            EnumDisplaySettingsExW(src.viewGdiDeviceName, ENUM_CURRENT_SETTINGS, ref dm, 0);

            result.Add(new ActiveDisplaySummary
            {
                GdiDeviceName = src.viewGdiDeviceName,
                MonitorFriendlyName = tgt.monitorFriendlyDeviceName,
                MonitorDevicePath = tgt.monitorDevicePath,
                AdapterDevicePath = adp.adapterDevicePath,
                Width = dm.dmPelsWidth,
                Height = dm.dmPelsHeight,
                RefreshHz = dm.dmDisplayFrequency,
                DpiPercent = dpiPct,
                PosX = dm.dmPositionX,
                PosY = dm.dmPositionY,
                AdapterId = paths[i].sourceInfo.adapterId,
                SourceId = paths[i].sourceInfo.id
            });
        }
        return result;
    }

    public static bool SetDisplayMode(string gdiDeviceName, int width, int height, int refreshHz)
    {
        var dm = new DEVMODEW();
        dm.dmSize = (ushort)Marshal.SizeOf(typeof(DEVMODEW));
        if (!EnumDisplaySettingsExW(gdiDeviceName, ENUM_CURRENT_SETTINGS, ref dm, 0))
            return false;

        dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY | DM_BITSPERPEL;
        dm.dmPelsWidth = (uint)width;
        dm.dmPelsHeight = (uint)height;
        dm.dmDisplayFrequency = (uint)refreshHz;
        dm.dmBitsPerPel = 32;

        int rc = ChangeDisplaySettingsExW(gdiDeviceName, ref dm, IntPtr.Zero, CDS_UPDATEREGISTRY, IntPtr.Zero);
        return rc == DISP_CHANGE_SUCCESSFUL;
    }

    public static bool SetDpiScalePercent(LUID adapterId, uint sourceId, int targetPercent)
    {
        int targetIdx = Array.IndexOf(DpiSteps, targetPercent);
        if (targetIdx < 0) return false;

        var dpiGet = new DISPLAYCONFIG_SOURCE_DPI_SCALE_GET();
        dpiGet.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_DPI_SCALE;
        dpiGet.header.size = (uint)Marshal.SizeOf(typeof(DISPLAYCONFIG_SOURCE_DPI_SCALE_GET));
        dpiGet.header.adapterId = adapterId;
        dpiGet.header.id = sourceId;
        if (DisplayConfigGetDeviceInfo(ref dpiGet) != 0)
            return false;

        int recommendedIdx = -dpiGet.minScaleRel;
        int desiredRel = targetIdx - recommendedIdx;
        if (desiredRel < dpiGet.minScaleRel) desiredRel = dpiGet.minScaleRel;
        if (desiredRel > dpiGet.maxScaleRel) desiredRel = dpiGet.maxScaleRel;

        var dpiSet = new DISPLAYCONFIG_SOURCE_DPI_SCALE_SET();
        dpiSet.header.type = DISPLAYCONFIG_DEVICE_INFO_SET_DPI_SCALE;
        dpiSet.header.size = (uint)Marshal.SizeOf(typeof(DISPLAYCONFIG_SOURCE_DPI_SCALE_SET));
        dpiSet.header.adapterId = adapterId;
        dpiSet.header.id = sourceId;
        dpiSet.scaleRel = desiredRel;
        return DisplayConfigSetDeviceInfo(ref dpiSet) == 0;
    }
}
'@

if (-not ([System.Management.Automation.PSTypeName]'NashDeskDisplayNative').Type) {
    Add-Type -TypeDefinition $NativeDisplayHelper -Language CSharp
}

function Get-MttVddPnpDevice {
    Get-PnpDevice -Class Display -ErrorAction SilentlyContinue | Where-Object {
        ($_.HardwareID -join ',') -match 'Root\\MttVDD' -or $_.InstanceId -like 'ROOT\MTTVDD\*'
    } | Select-Object -First 1
}

function Find-MttVddDisplay {
    # Identify strictly by DisplayConfig Adapter/Monitor device identity (never monitor index)
    $displays = [NashDeskDisplayNative]::GetActiveDisplays()
    $displays | Where-Object {
        ($_.AdapterDevicePath -match 'MttVDD') -or
        ($_.MonitorDevicePath -match 'MTT1337|LNX0000|MttVDD|VDD') -or
        ($_.MonitorFriendlyName -match 'VDD by MTT|MttVDD|Virtual Display')
    } | Select-Object -First 1
}

function Query-MttVddPipeGpu {
    try {
        $pipe = New-Object System.IO.Pipes.NamedPipeClientStream('.', 'MTTVirtualDisplayPipe', [System.IO.Pipes.PipeDirection]::InOut)
        $pipe.Connect(1500)
        $cmd = [System.Text.Encoding]::Unicode.GetBytes("GETASSIGNEDGPU`0")
        $pipe.Write($cmd, 0, $cmd.Length)
        $pipe.Flush()
        $buf = New-Object byte[] 1024
        $readTask = $pipe.ReadAsync($buf, 0, $buf.Length)
        if ($readTask.Wait(1000) -and $readTask.Result -gt 0) {
            $txt = [System.Text.Encoding]::UTF8.GetString($buf, 0, $readTask.Result)
            $pipe.Dispose()
            return $txt.Trim()
        }
        $pipe.Dispose()
    } catch {
        return $null
    }
    return $null
}

switch ($Action) {
    'Status' {
        $pnp = Get-MttVddPnpDevice
        Write-Host '=== PnP Device (ROOT\MTTVDD) ===' -ForegroundColor Cyan
        if ($pnp) {
            $pnp | Select-Object Status, FriendlyName, InstanceId, Manufacturer | Format-Table -AutoSize
        } else {
            Write-Host 'MTT VDD PnP device not installed.' -ForegroundColor Yellow
        }

        Write-Host '=== Active Windows Displays ===' -ForegroundColor Cyan
        [NashDeskDisplayNative]::GetActiveDisplays() |
            Select-Object GdiDeviceName, MonitorFriendlyName, Width, Height, RefreshHz, DpiPercent, PosX, PosY, MonitorDevicePath, AdapterDevicePath |
            Format-Table -AutoSize

        $pipeGpu = Query-MttVddPipeGpu
        if ($pipeGpu) {
            Write-Host "=== MTT VDD Pipe GETASSIGNEDGPU ===" -ForegroundColor Cyan
            Write-Host $pipeGpu
        }
    }

    'Attach' {
        $pnp = Get-MttVddPnpDevice
        if (-not $pnp) {
            throw 'MTT VDD PnP device (ROOT\MTTVDD\*) is not installed. Run scripts/setup-vdd.ps1 first.'
        }
        if ($pnp.Status -ne 'OK') {
            Write-Host "Enabling $($pnp.InstanceId)..." -ForegroundColor Cyan
            $pnp | Enable-PnpDevice -Confirm:$false
        }

        $vdd = $null
        for ($i = 0; $i -lt 20; $i++) {
            Start-Sleep -Milliseconds 300
            $vdd = Find-MttVddDisplay
            if ($vdd) { break }
        }
        if (-not $vdd) {
            throw 'MTT VDD enabled, but virtual display did not appear in active DisplayConfig paths.'
        }

        Write-Host "Detected virtual display by identity: $($vdd.GdiDeviceName) ($($vdd.MonitorFriendlyName))" -ForegroundColor Green
        & $PSCommandPath -Action Configure -Width $Width -Height $Height -RefreshHz $RefreshHz -DpiPercent $DpiPercent
    }

    'Configure' {
        $vdd = Find-MttVddDisplay
        if (-not $vdd) {
            throw 'MTT VDD display is not currently active.'
        }
        $modeOk = [NashDeskDisplayNative]::SetDisplayMode($vdd.GdiDeviceName, $Width, $Height, $RefreshHz)
        if (-not $modeOk) {
            throw "ChangeDisplaySettingsExW failed for $($vdd.GdiDeviceName) -> ${Width}x${Height}@${RefreshHz}Hz"
        }
        # Refresh DisplayConfig handles after mode change
        Start-Sleep -Milliseconds 300
        $vdd = Find-MttVddDisplay
        $dpiOk = [NashDeskDisplayNative]::SetDpiScalePercent($vdd.AdapterId, $vdd.SourceId, $DpiPercent)
        if (-not $dpiOk) {
            Write-Warning "Failed to set DPI scale to ${DpiPercent}% on $($vdd.GdiDeviceName)."
        }
        Start-Sleep -Milliseconds 200
        $updated = Find-MttVddDisplay
        Write-Host "Configured virtual display: $($updated.GdiDeviceName) -> $($updated.Width)x$($updated.Height) @ $($updated.RefreshHz)Hz, DPI=$($updated.DpiPercent)%" -ForegroundColor Green
    }

    'Detach' {
        $pnp = Get-MttVddPnpDevice
        if (-not $pnp) {
            Write-Host 'MTT VDD PnP device not present; nothing to detach.' -ForegroundColor Yellow
            exit 0
        }
        if ($pnp.Status -eq 'OK') {
            Write-Host "Detaching (disabling) $($pnp.InstanceId)..." -ForegroundColor Cyan
            $pnp | Disable-PnpDevice -Confirm:$false
            Start-Sleep -Seconds 1
        }
        $vdd = Find-MttVddDisplay
        if ($vdd) {
            Write-Warning "Virtual display $($vdd.GdiDeviceName) still appears active!"
        } else {
            Write-Host 'Virtual display cleanly detached. Active displays:' -ForegroundColor Green
            [NashDeskDisplayNative]::GetActiveDisplays() |
                Select-Object GdiDeviceName, MonitorFriendlyName, Width, Height, RefreshHz, DpiPercent |
                Format-Table -AutoSize
        }
    }
}
