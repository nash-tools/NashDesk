#pragma once

#include "nashdesk/protocol/wire_types.hpp"

#include <windows.h>

#include <array>
#include <cstdint>
#include <span>
#include <string>

namespace nashdesk::host {

class InputInjector {
public:
    InputInjector() = default;
    ~InputInjector() { shutdown(); }

    InputInjector(const InputInjector&) = delete;
    InputInjector& operator=(const InputInjector&) = delete;

    bool initialize(const std::wstring& virtual_gdi_name);
    void shutdown();

    void set_virtual_display_name(const std::wstring& virtual_gdi_name);
    void refresh_monitor_rect();

    void inject_touch_batch(std::span<const nashdesk::protocol::TouchContact> contacts);
    void inject_key_event(const nashdesk::protocol::DecodedKeyEvent& ev);
    void inject_mouse_input(const nashdesk::protocol::MouseInputPayload& mi);
    void snap_cursor_to_virtual_display();

private:
    struct ActiveSlot {
        bool in_use = false;
        uint32_t pointer_id = 0;
        LONG x = 0;
        LONG y = 0;
        UINT32 pressure = 512;
    };

    HSYNTHETICPOINTERDEVICE touch_device_ = nullptr;
    std::wstring virtual_gdi_name_;
    RECT monitor_rect_{};
    uint64_t last_rect_query_ms_ = 0;
    std::array<ActiveSlot, nashdesk::protocol::kMaxTouchContacts> slots_{};
};

} // namespace nashdesk::host
