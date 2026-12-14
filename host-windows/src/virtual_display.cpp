#include "virtual_display.hpp"

#include <cfgmgr32.h>
#include <devguid.h>
#include <setupapi.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <cwctype>
#include <thread>
#include <vector>

namespace nashdesk::host {

namespace {

constexpr int kDisplayConfigGetDpiScale = -3;
constexpr int kDisplayConfigSetDpiScale = -4;
constexpr std::array<int, 12> kDpiSteps = {100, 125, 150, 175, 200, 225, 250, 300, 350, 400, 450, 500};

struct DisplayConfigSourceDpiScaleGet {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    int32_t min_scale_rel;
    int32_t cur_scale_rel;
    int32_t max_scale_rel;
};

struct DisplayConfigSourceDpiScaleSet {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    int32_t scale_rel;
};

std::wstring to_lower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return s;
}

bool contains_ci(const std::wstring& haystack, const wchar_t* needle) {
    return to_lower(haystack).find(to_lower(needle)) != std::wstring::npos;
}

struct DevInfoGuard {
    HDEVINFO handle = INVALID_HANDLE_VALUE;
    ~DevInfoGuard() {
        if (handle != INVALID_HANDLE_VALUE) {
            SetupDiDestroyDeviceInfoList(handle);
        }
    }
};

bool find_mtt_vdd_devinfo(DevInfoGuard& out_info, SP_DEVINFO_DATA& out_data, bool& out_is_enabled) {
    out_info.handle = SetupDiGetClassDevsW(&GUID_DEVCLASS_DISPLAY, nullptr, nullptr, DIGCF_PRESENT);
    if (out_info.handle == INVALID_HANDLE_VALUE) {
        return false;
    }

    SP_DEVINFO_DATA dev_data{};
    dev_data.cbSize = sizeof(SP_DEVINFO_DATA);

    for (DWORD i = 0; SetupDiEnumDeviceInfo(out_info.handle, i, &dev_data); ++i) {
        DWORD reg_type = 0;
        DWORD required_bytes = 0;
        SetupDiGetDeviceRegistryPropertyW(
            out_info.handle, &dev_data, SPDRP_HARDWAREID, &reg_type, nullptr, 0, &required_bytes);
        if (required_bytes == 0) {
            continue;
        }

        std::vector<wchar_t> buf(required_bytes / sizeof(wchar_t) + 2, L'\0');
        if (!SetupDiGetDeviceRegistryPropertyW(
                out_info.handle,
                &dev_data,
                SPDRP_HARDWAREID,
                &reg_type,
                reinterpret_cast<PBYTE>(buf.data()),
                required_bytes,
                nullptr)) {
            continue;
        }

        bool matched = false;
        for (const wchar_t* p = buf.data(); *p != L'\0'; p += wcslen(p) + 1) {
            if (contains_ci(p, L"Root\\MttVDD") || contains_ci(p, L"MttVDD")) {
                matched = true;
                break;
            }
        }

        if (!matched) {
            continue;
        }

        ULONG status = 0;
        ULONG problem = 0;
        out_is_enabled = false;
        if (CM_Get_DevNode_Status(&status, &problem, dev_data.DevInst, 0) == CR_SUCCESS) {
            out_is_enabled = ((status & DN_HAS_PROBLEM) == 0) && (problem != CM_PROB_DISABLED);
        }

        out_data = dev_data;
        return true;
    }

    return false;
}

bool set_mtt_vdd_enabled(bool enable, std::string& log_out) {
    DevInfoGuard guard;
    SP_DEVINFO_DATA dev_data{};
    bool currently_enabled = false;
    if (!find_mtt_vdd_devinfo(guard, dev_data, currently_enabled)) {
        log_out = "MTT VDD PnP device (Root\\MttVDD) not found.";
        return false;
    }

    if (currently_enabled == enable) {
        log_out = enable ? "MTT VDD already enabled." : "MTT VDD already disabled.";
        return true;
    }

    SP_PROPCHANGE_PARAMS params{};
    params.ClassInstallHeader.cbSize = sizeof(SP_CLASSINSTALL_HEADER);
    params.ClassInstallHeader.InstallFunction = DIF_PROPERTYCHANGE;
    params.StateChange = enable ? DICS_ENABLE : DICS_DISABLE;
    params.Scope = DICS_FLAG_GLOBAL;
    params.HwProfile = 0;

    if (!SetupDiSetClassInstallParamsW(
            guard.handle, &dev_data, &params.ClassInstallHeader, sizeof(params))) {
        log_out = "SetupDiSetClassInstallParamsW failed (" + std::to_string(GetLastError()) + ").";
        return false;
    }

    if (!SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, guard.handle, &dev_data)) {
        log_out = "SetupDiCallClassInstaller(DIF_PROPERTYCHANGE) failed (" + std::to_string(GetLastError()) + ").";
        return false;
    }

    log_out = enable ? "Enabled Root\\MttVDD." : "Disabled Root\\MttVDD.";
    return true;
}

std::optional<VirtualDisplayInfo> find_active_mtt_display() {
    uint32_t path_count = 0;
    uint32_t mode_count = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    if (path_count == 0) {
        return std::nullopt;
    }

    std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
    if (QueryDisplayConfig(
            QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(), &mode_count, modes.data(), nullptr) !=
        ERROR_SUCCESS) {
        return std::nullopt;
    }

    for (uint32_t i = 0; i < path_count; ++i) {
        DISPLAYCONFIG_TARGET_DEVICE_NAME tgt{};
        tgt.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
        tgt.header.size = sizeof(tgt);
        tgt.header.adapterId = paths[i].targetInfo.adapterId;
        tgt.header.id = paths[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&tgt.header) != ERROR_SUCCESS) {
            continue;
        }

        DISPLAYCONFIG_ADAPTER_NAME adp{};
        adp.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADAPTER_NAME;
        adp.header.size = sizeof(adp);
        adp.header.adapterId = paths[i].sourceInfo.adapterId;
        DisplayConfigGetDeviceInfo(&adp.header);

        const std::wstring friendly = tgt.monitorFriendlyDeviceName;
        const std::wstring mon_path = tgt.monitorDevicePath;
        const std::wstring adp_path = adp.adapterDevicePath;

        const bool is_mtt =
            contains_ci(mon_path, L"MTT1337") ||
            contains_ci(mon_path, L"MttVDD") ||
            contains_ci(adp_path, L"MttVDD") ||
            contains_ci(friendly, L"VDD by MTT") ||
            contains_ci(friendly, L"MttVDD");

        if (!is_mtt) {
            continue;
        }

        DISPLAYCONFIG_SOURCE_DEVICE_NAME src{};
        src.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        src.header.size = sizeof(src);
        src.header.adapterId = paths[i].sourceInfo.adapterId;
        src.header.id = paths[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&src.header) != ERROR_SUCCESS) {
            continue;
        }

        DEVMODEW dm{};
        dm.dmSize = sizeof(DEVMODEW);
        EnumDisplaySettingsExW(src.viewGdiDeviceName, ENUM_CURRENT_SETTINGS, &dm, 0);

        VirtualDisplayInfo info{};
        info.gdi_device_name = src.viewGdiDeviceName;
        info.adapter_luid = paths[i].sourceInfo.adapterId;
        info.source_id = paths[i].sourceInfo.id;
        info.width = dm.dmPelsWidth;
        info.height = dm.dmPelsHeight;
        info.refresh_hz = dm.dmDisplayFrequency;
        return info;
    }

    return std::nullopt;
}

bool set_dpi_scale_percent(LUID adapter_luid, uint32_t source_id, int target_percent) {
    int target_idx = -1;
    for (size_t i = 0; i < kDpiSteps.size(); ++i) {
        if (kDpiSteps[i] == target_percent) {
            target_idx = static_cast<int>(i);
            break;
        }
    }
    if (target_idx < 0) {
        return false;
    }

    DisplayConfigSourceDpiScaleGet get_pkt{};
    get_pkt.header.type = static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(kDisplayConfigGetDpiScale);
    get_pkt.header.size = sizeof(get_pkt);
    get_pkt.header.adapterId = adapter_luid;
    get_pkt.header.id = source_id;
    if (DisplayConfigGetDeviceInfo(&get_pkt.header) != ERROR_SUCCESS) {
        return false;
    }

    const int recommended_idx = -get_pkt.min_scale_rel;
    int desired_rel = target_idx - recommended_idx;
    desired_rel = std::clamp(desired_rel, get_pkt.min_scale_rel, get_pkt.max_scale_rel);

    DisplayConfigSourceDpiScaleSet set_pkt{};
    set_pkt.header.type = static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(kDisplayConfigSetDpiScale);
    set_pkt.header.size = sizeof(set_pkt);
    set_pkt.header.adapterId = adapter_luid;
    set_pkt.header.id = source_id;
    set_pkt.scale_rel = desired_rel;
    return DisplayConfigSetDeviceInfo(&set_pkt.header) == ERROR_SUCCESS;
}

} // namespace

bool VirtualDisplayManager::cleanup_orphaned_display(std::string& log_out) {
    DevInfoGuard guard;
    SP_DEVINFO_DATA dev_data{};
    bool currently_enabled = false;
    if (!find_mtt_vdd_devinfo(guard, dev_data, currently_enabled)) {
        log_out = "MTT VDD not installed; no orphan cleanup needed.";
        return true;
    }
    if (!currently_enabled) {
        log_out = "MTT VDD already disabled (clean state).";
        return true;
    }
    return set_mtt_vdd_enabled(false, log_out);
}

std::optional<VirtualDisplayInfo> VirtualDisplayManager::attach_and_configure(
    uint32_t width,
    uint32_t height,
    uint32_t refresh_hz,
    int dpi_percent,
    std::string& log_out) {
    if (!set_mtt_vdd_enabled(true, log_out)) {
        return std::nullopt;
    }

    std::optional<VirtualDisplayInfo> found;
    for (int i = 0; i < 25; ++i) {
        found = find_active_mtt_display();
        if (found.has_value()) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    if (!found.has_value()) {
        log_out = "MTT VDD enabled, but active DisplayConfig path was not found.";
        return std::nullopt;
    }

    DEVMODEW dm{};
    dm.dmSize = sizeof(DEVMODEW);
    if (!EnumDisplaySettingsExW(found->gdi_device_name.c_str(), ENUM_CURRENT_SETTINGS, &dm, 0)) {
        log_out = "EnumDisplaySettingsExW failed on virtual display.";
        return std::nullopt;
    }

    dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY | DM_BITSPERPEL;
    dm.dmPelsWidth = width;
    dm.dmPelsHeight = height;
    dm.dmDisplayFrequency = refresh_hz;
    dm.dmBitsPerPel = 32;

    const LONG rc = ChangeDisplaySettingsExW(
        found->gdi_device_name.c_str(), &dm, nullptr, CDS_UPDATEREGISTRY, nullptr);
    if (rc != DISP_CHANGE_SUCCESSFUL) {
        log_out = "ChangeDisplaySettingsExW failed (" + std::to_string(rc) + ").";
        return std::nullopt;
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    found = find_active_mtt_display();
    if (!found.has_value()) {
        log_out = "Virtual display disappeared after mode change.";
        return std::nullopt;
    }

    if (set_dpi_scale_percent(found->adapter_luid, found->source_id, dpi_percent)) {
        found->dpi_percent = dpi_percent;
    }

    log_out = "Attached MTT VDD " + std::to_string(found->width) + "x" +
              std::to_string(found->height) + "@" + std::to_string(found->refresh_hz) + "Hz";
    return found;
}

bool VirtualDisplayManager::switch_resolution(
    const std::wstring& gdi_device_name,
    uint32_t width,
    uint32_t height,
    uint32_t refresh_hz,
    int dpi_percent,
    std::string& log_out) {
    DEVMODEW dm{};
    dm.dmSize = sizeof(DEVMODEW);
    if (!EnumDisplaySettingsExW(gdi_device_name.c_str(), ENUM_CURRENT_SETTINGS, &dm, 0)) {
        log_out = "EnumDisplaySettingsExW failed during switch_resolution.";
        return false;
    }

    dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY | DM_BITSPERPEL;
    dm.dmPelsWidth = width;
    dm.dmPelsHeight = height;
    dm.dmDisplayFrequency = refresh_hz;
    dm.dmBitsPerPel = 32;

    const LONG rc = ChangeDisplaySettingsExW(
        gdi_device_name.c_str(), &dm, nullptr, CDS_UPDATEREGISTRY, nullptr);
    if (rc != DISP_CHANGE_SUCCESSFUL) {
        log_out = "ChangeDisplaySettingsExW switch failed (" + std::to_string(rc) + ").";
        return false;
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    if (auto found = find_active_mtt_display()) {
        set_dpi_scale_percent(found->adapter_luid, found->source_id, dpi_percent);
    }
    log_out = "Switched MTT VDD -> " + std::to_string(width) + "x" + std::to_string(height) +
              "@" + std::to_string(refresh_hz) + "Hz";
    return true;
}

bool VirtualDisplayManager::detach(std::string& log_out) {
    return set_mtt_vdd_enabled(false, log_out);
}

std::optional<RECT> VirtualDisplayManager::query_live_monitor_rect(const std::wstring& gdi_device_name) {
    struct SearchCtx {
        const std::wstring* target;
        std::optional<RECT> rect;
    } ctx{&gdi_device_name, std::nullopt};

    EnumDisplayMonitors(
        nullptr,
        nullptr,
        [](HMONITOR mon, HDC, LPRECT, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<SearchCtx*>(lp);
            MONITORINFOEXW mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(mon, &mi)) {
                if (_wcsicmp(mi.szDevice, c->target->c_str()) == 0) {
                    c->rect = mi.rcMonitor;
                    return FALSE;
                }
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));

    return ctx.rect;
}

} // namespace nashdesk::host
