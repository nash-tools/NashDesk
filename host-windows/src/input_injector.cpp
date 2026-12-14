#include "input_injector.hpp"

#include "virtual_display.hpp"

#include <algorithm>
#include <vector>

namespace nashdesk::host {

namespace {

bool is_extended_vk(uint16_t vk) noexcept {
    switch (vk) {
        case VK_INSERT:
        case VK_DELETE:
        case VK_HOME:
        case VK_END:
        case VK_PRIOR:
        case VK_NEXT:
        case VK_LEFT:
        case VK_UP:
        case VK_RIGHT:
        case VK_DOWN:
        case VK_RCONTROL:
        case VK_RMENU:
        case VK_LWIN:
        case VK_RWIN:
        case VK_DIVIDE:
            return true;
        default:
            return false;
    }
}

void append_vk_event(std::vector<INPUT>& inputs, uint16_t vk, bool key_up) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    in.ki.dwFlags = key_up ? KEYEVENTF_KEYUP : 0;
    if (is_extended_vk(vk)) {
        in.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    }
    inputs.push_back(in);
}

} // namespace

bool InputInjector::initialize(const std::wstring& virtual_gdi_name) {
    shutdown();
    virtual_gdi_name_ = virtual_gdi_name;
    refresh_monitor_rect();

    touch_device_ = CreateSyntheticPointerDevice(
        PT_TOUCH,
        nashdesk::protocol::kMaxTouchContacts,
        POINTER_FEEDBACK_DEFAULT);
    return touch_device_ != nullptr;
}

void InputInjector::shutdown() {
    if (touch_device_) {
        DestroySyntheticPointerDevice(touch_device_);
        touch_device_ = nullptr;
    }
    for (auto& s : slots_) {
        s = ActiveSlot{};
    }
}

void InputInjector::set_virtual_display_name(const std::wstring& virtual_gdi_name) {
    virtual_gdi_name_ = virtual_gdi_name;
    last_rect_query_ms_ = 0;
    refresh_monitor_rect();
}

void InputInjector::refresh_monitor_rect() {
    if (virtual_gdi_name_.empty()) {
        return;
    }
    if (auto r = VirtualDisplayManager::query_live_monitor_rect(virtual_gdi_name_)) {
        monitor_rect_ = *r;
        last_rect_query_ms_ = GetTickCount64();
    }
}

void InputInjector::inject_touch_batch(std::span<const nashdesk::protocol::TouchContact> contacts) {
    if (!touch_device_ || contacts.empty()) {
        return;
    }

    // Re-query monitor RECT periodically (every 500ms) so rearranging displays in Settings stays aligned
    const uint64_t now_ms = GetTickCount64();
    if (now_ms - last_rect_query_ms_ > 500 ||
        monitor_rect_.right <= monitor_rect_.left ||
        monitor_rect_.bottom <= monitor_rect_.top) {
        refresh_monitor_rect();
    }

    const LONG mon_w = monitor_rect_.right - monitor_rect_.left;
    const LONG mon_h = monitor_rect_.bottom - monitor_rect_.top;
    if (mon_w <= 0 || mon_h <= 0) {
        return;
    }

    std::vector<POINTER_TYPE_INFO> pti_list;
    pti_list.reserve(nashdesk::protocol::kMaxTouchContacts);

    std::array<bool, nashdesk::protocol::kMaxTouchContacts> touched_this_batch{};
    std::array<bool, nashdesk::protocol::kMaxTouchContacts> release_after_inject{};

    for (const auto& c : contacts) {
        int idx = -1;
        for (int i = 0; i < static_cast<int>(slots_.size()); ++i) {
            if (slots_[i].in_use && slots_[i].pointer_id == c.pointer_id) {
                idx = i;
                break;
            }
        }
        if (idx < 0) {
            for (int i = 0; i < static_cast<int>(slots_.size()); ++i) {
                if (!slots_[i].in_use) {
                    idx = i;
                    break;
                }
            }
        }
        if (idx < 0) {
            continue;
        }

        const float nx = std::clamp(c.norm_x, 0.0f, 1.0f);
        const float ny = std::clamp(c.norm_y, 0.0f, 1.0f);
        const LONG px = monitor_rect_.left + static_cast<LONG>(nx * static_cast<float>(mon_w - 1));
        const LONG py = monitor_rect_.top + static_cast<LONG>(ny * static_cast<float>(mon_h - 1));

        slots_[idx].in_use = true;
        slots_[idx].pointer_id = c.pointer_id;
        slots_[idx].x = px;
        slots_[idx].y = py;
        slots_[idx].pressure = std::clamp<UINT32>(c.pressure, 1u, 1024u);
        touched_this_batch[idx] = true;

        POINTER_TYPE_INFO pti{};
        pti.type = PT_TOUCH;
        pti.touchInfo.pointerInfo.pointerType = PT_TOUCH;
        pti.touchInfo.pointerInfo.pointerId = static_cast<UINT32>(idx);
        pti.touchInfo.pointerInfo.ptPixelLocation.x = px;
        pti.touchInfo.pointerInfo.ptPixelLocation.y = py;
        pti.touchInfo.touchMask = TOUCH_MASK_CONTACTAREA | TOUCH_MASK_PRESSURE;
        pti.touchInfo.pressure = slots_[idx].pressure;
        pti.touchInfo.rcContact.left = px - 4;
        pti.touchInfo.rcContact.top = py - 4;
        pti.touchInfo.rcContact.right = px + 4;
        pti.touchInfo.rcContact.bottom = py + 4;

        using nashdesk::protocol::TouchAction;
        const auto act = static_cast<TouchAction>(c.action);
        if (act == TouchAction::Down) {
            pti.touchInfo.pointerInfo.pointerFlags =
                POINTER_FLAG_DOWN | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT;
        } else if (act == TouchAction::Move) {
            pti.touchInfo.pointerInfo.pointerFlags =
                POINTER_FLAG_UPDATE | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT;
        } else if (act == TouchAction::Up) {
            pti.touchInfo.pointerInfo.pointerFlags = POINTER_FLAG_UP;
            release_after_inject[idx] = true;
        } else {
            pti.touchInfo.pointerInfo.pointerFlags = POINTER_FLAG_UP | POINTER_FLAG_CANCELED;
            release_after_inject[idx] = true;
        }

        pti_list.push_back(pti);
    }

    // Keep any other active contacts alive in this multi-touch frame
    for (int i = 0; i < static_cast<int>(slots_.size()); ++i) {
        if (slots_[i].in_use && !touched_this_batch[i]) {
            POINTER_TYPE_INFO pti{};
            pti.type = PT_TOUCH;
            pti.touchInfo.pointerInfo.pointerType = PT_TOUCH;
            pti.touchInfo.pointerInfo.pointerId = static_cast<UINT32>(i);
            pti.touchInfo.pointerInfo.ptPixelLocation.x = slots_[i].x;
            pti.touchInfo.pointerInfo.ptPixelLocation.y = slots_[i].y;
            pti.touchInfo.pointerInfo.pointerFlags =
                POINTER_FLAG_UPDATE | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT;
            pti.touchInfo.touchMask = TOUCH_MASK_CONTACTAREA | TOUCH_MASK_PRESSURE;
            pti.touchInfo.pressure = slots_[i].pressure;
            pti.touchInfo.rcContact.left = slots_[i].x - 4;
            pti.touchInfo.rcContact.top = slots_[i].y - 4;
            pti.touchInfo.rcContact.right = slots_[i].x + 4;
            pti.touchInfo.rcContact.bottom = slots_[i].y + 4;
            pti_list.push_back(pti);
        }
    }

    if (!pti_list.empty()) {
        InjectSyntheticPointerInput(
            touch_device_, pti_list.data(), static_cast<UINT32>(pti_list.size()));
    }

    for (int i = 0; i < static_cast<int>(slots_.size()); ++i) {
        if (release_after_inject[i]) {
            slots_[i] = ActiveSlot{};
        }
    }
}

void InputInjector::inject_key_event(const nashdesk::protocol::DecodedKeyEvent& ev) {
    using nashdesk::protocol::KeyEventType;
    const auto type = static_cast<KeyEventType>(ev.header.event_type);

    std::vector<INPUT> inputs;
    if (type == KeyEventType::UnicodeText) {
        if (ev.utf8_text.empty()) {
            return;
        }
        const int wide_len = MultiByteToWideChar(
            CP_UTF8, 0, ev.utf8_text.data(), static_cast<int>(ev.utf8_text.size()), nullptr, 0);
        if (wide_len <= 0) {
            return;
        }
        std::wstring wide(static_cast<size_t>(wide_len), L'\0');
        MultiByteToWideChar(
            CP_UTF8, 0, ev.utf8_text.data(), static_cast<int>(ev.utf8_text.size()), wide.data(), wide_len);

        inputs.reserve(wide.size() * 2);
        for (wchar_t ch : wide) {
            INPUT down{};
            down.type = INPUT_KEYBOARD;
            down.ki.wScan = static_cast<WORD>(ch);
            down.ki.dwFlags = KEYEVENTF_UNICODE;
            inputs.push_back(down);

            INPUT up = down;
            up.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
            inputs.push_back(up);
        }
    } else {
        const uint8_t mods = ev.header.modifiers;
        const bool press_mods = (type == KeyEventType::VkTap) && (mods != 0);
        if (press_mods) {
            if (mods & nashdesk::protocol::kModCtrl) append_vk_event(inputs, VK_CONTROL, false);
            if (mods & nashdesk::protocol::kModAlt) append_vk_event(inputs, VK_MENU, false);
            if (mods & nashdesk::protocol::kModShift) append_vk_event(inputs, VK_SHIFT, false);
            if (mods & nashdesk::protocol::kModWin) append_vk_event(inputs, VK_LWIN, false);
        }

        if (type == KeyEventType::VkDown) {
            append_vk_event(inputs, ev.header.vk_code, false);
        } else if (type == KeyEventType::VkUp) {
            append_vk_event(inputs, ev.header.vk_code, true);
        } else if (type == KeyEventType::VkTap) {
            append_vk_event(inputs, ev.header.vk_code, false);
            append_vk_event(inputs, ev.header.vk_code, true);
        }

        if (press_mods) {
            if (mods & nashdesk::protocol::kModWin) append_vk_event(inputs, VK_LWIN, true);
            if (mods & nashdesk::protocol::kModShift) append_vk_event(inputs, VK_SHIFT, true);
            if (mods & nashdesk::protocol::kModAlt) append_vk_event(inputs, VK_MENU, true);
            if (mods & nashdesk::protocol::kModCtrl) append_vk_event(inputs, VK_CONTROL, true);
        }
    }

    if (!inputs.empty()) {
        SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
    }
}

void InputInjector::snap_cursor_to_virtual_display() {
    refresh_monitor_rect();
    if (monitor_rect_.right <= monitor_rect_.left || monitor_rect_.bottom <= monitor_rect_.top) {
        return;
    }
    POINT pt{};
    if (GetCursorPos(&pt)) {
        if (PtInRect(&monitor_rect_, pt)) {
            return;
        }
    }
    const int cx = (monitor_rect_.left + monitor_rect_.right) / 2;
    const int cy = (monitor_rect_.top + monitor_rect_.bottom) / 2;
    SetCursorPos(cx, cy);
}

void InputInjector::inject_mouse_input(const nashdesk::protocol::MouseInputPayload& mi) {
    using namespace nashdesk::protocol;
    if (mi.flags & 0x01u) {
        snap_cursor_to_virtual_display();
    }

    std::vector<INPUT> inputs;
    if (mi.dx != 0 || mi.dy != 0) {
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.dx = mi.dx;
        in.mi.dy = mi.dy;
        in.mi.dwFlags = MOUSEEVENTF_MOVE;
        inputs.push_back(in);
    }
    if (mi.button_flags & kMouseLeftDown) {
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
        inputs.push_back(in);
    }
    if (mi.button_flags & kMouseLeftUp) {
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = MOUSEEVENTF_LEFTUP;
        inputs.push_back(in);
    }
    if (mi.button_flags & kMouseRightDown) {
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = MOUSEEVENTF_RIGHTDOWN;
        inputs.push_back(in);
    }
    if (mi.button_flags & kMouseRightUp) {
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = MOUSEEVENTF_RIGHTUP;
        inputs.push_back(in);
    }
    if (mi.button_flags & kMouseMiddleDown) {
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = MOUSEEVENTF_MIDDLEDOWN;
        inputs.push_back(in);
    }
    if (mi.button_flags & kMouseMiddleUp) {
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = MOUSEEVENTF_MIDDLEUP;
        inputs.push_back(in);
    }
    if (mi.wheel_delta != 0) {
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.mouseData = static_cast<DWORD>(static_cast<int32_t>(mi.wheel_delta));
        in.mi.dwFlags = MOUSEEVENTF_WHEEL;
        inputs.push_back(in);
    }
    if (mi.hwheel_delta != 0) {
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.mouseData = static_cast<DWORD>(static_cast<int32_t>(mi.hwheel_delta));
        in.mi.dwFlags = MOUSEEVENTF_HWHEEL;
        inputs.push_back(in);
    }

    if (!inputs.empty()) {
        SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
    }
}

} // namespace nashdesk::host
