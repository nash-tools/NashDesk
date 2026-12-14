#pragma once

#include <windows.h>

#include <cstdint>
#include <optional>
#include <string>

namespace nashdesk::host {

struct VirtualDisplayInfo {
    std::wstring gdi_device_name;
    LUID adapter_luid{};
    uint32_t source_id = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t refresh_hz = 0;
    int dpi_percent = 200;
};

class VirtualDisplayManager {
public:
    // Detects and disables any orphaned MTT VDD virtual monitor left enabled by a prior crash.
    static bool cleanup_orphaned_display(std::string& log_out);

    // Enables Root\MttVDD, identifies it by device identity, sets 2712x1220@120Hz and DPI 200%.
    static std::optional<VirtualDisplayInfo> attach_and_configure(
        uint32_t width,
        uint32_t height,
        uint32_t refresh_hz,
        int dpi_percent,
        std::string& log_out);

    // Switches resolution/refresh on an already-attached MTT VDD display (landscape <-> portrait).
    static bool switch_resolution(
        const std::wstring& gdi_device_name,
        uint32_t width,
        uint32_t height,
        uint32_t refresh_hz,
        int dpi_percent,
        std::string& log_out);

    // Disables Root\MttVDD so the RTX 5050 can return to idle.
    static bool detach(std::string& log_out);

    // Queries the live Windows virtual desktop RECT for the attached virtual display.
    static std::optional<RECT> query_live_monitor_rect(const std::wstring& gdi_device_name);
};

} // namespace nashdesk::host
