#include "tray_app.hpp"

#include <shellapi.h>

#include <sstream>

namespace nashdesk::host {

namespace {

constexpr UINT kTrayCallbackMsg = WM_APP + 1;
constexpr UINT kUiRefreshMsg = WM_APP + 2;
constexpr UINT kTrayIconId = 1001;

constexpr UINT kCmdShowStatus = 2001;
constexpr UINT kCmdRotatePin = 2002;
constexpr UINT kCmdDisconnect = 2003;
constexpr UINT kCmdResetPaired = 2004;
constexpr UINT kCmdExit = 2005;

constexpr int kBtnRotatePin = 3001;
constexpr int kBtnDisconnect = 3002;
constexpr int kBtnResetPaired = 3003;

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) {
        return {};
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) {
        return {};
    }
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

bool is_process_elevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    TOKEN_ELEVATION elev{};
    DWORD sz = sizeof(elev);
    const BOOL ok = GetTokenInformation(token, TokenElevation, &elev, sizeof(elev), &sz);
    CloseHandle(token);
    return ok && elev.TokenIsElevated != 0;
}

} // namespace

TrayApp::TrayApp(HostSession& session) : session_(session) {}

TrayApp::~TrayApp() {
    if (tray_added_ && hwnd_) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hwnd_;
        nid.uID = kTrayIconId;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        tray_added_ = false;
    }
}

bool TrayApp::create(HINSTANCE instance) {
    instance_ = instance;

    constexpr int kAppIconResId = 101;
    auto large_icon = static_cast<HICON>(LoadImageW(
        instance_,
        MAKEINTRESOURCEW(kAppIconResId),
        IMAGE_ICON,
        GetSystemMetrics(SM_CXICON),
        GetSystemMetrics(SM_CYICON),
        LR_DEFAULTCOLOR | LR_SHARED));
    auto small_icon = static_cast<HICON>(LoadImageW(
        instance_,
        MAKEINTRESOURCEW(kAppIconResId),
        IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON),
        GetSystemMetrics(SM_CYSMICON),
        LR_DEFAULTCOLOR | LR_SHARED));
    if (!large_icon) {
        large_icon = LoadIconW(nullptr, IDI_APPLICATION);
    }
    if (!small_icon) {
        small_icon = large_icon;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = TrayApp::wnd_proc;
    wc.hInstance = instance_;
    wc.hIcon = large_icon;
    wc.hIconSm = small_icon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = L"NashDeskHostTrayWnd";
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        0,
        wc.lpszClassName,
        L"NashDesk Host",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        420,
        290,
        nullptr,
        nullptr,
        instance_,
        this);
    if (!hwnd_) {
        return false;
    }

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = kTrayCallbackMsg;
    nid.hIcon = small_icon;
    wcscpy_s(nid.szTip, L"NashDesk v1.0.0 Host");
    tray_added_ = (Shell_NotifyIconW(NIM_ADD, &nid) != FALSE);

    return true;
}

int TrayApp::run_message_loop() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

void TrayApp::update_ui(const HostUiSnapshot& snap) {
    if (hwnd_) {
        PostMessageW(hwnd_, kUiRefreshMsg, 0, 0);
    }
    (void)snap;
}

LRESULT CALLBACK TrayApp::wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    TrayApp* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<TrayApp*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<TrayApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        return self->handle_message(msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT TrayApp::handle_message(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case kTrayCallbackMsg: {
            if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) {
                show_context_menu();
            } else if (lp == WM_LBUTTONDBLCLK || lp == WM_LBUTTONUP) {
                show_status_window();
            }
            return 0;
        }
        case kUiRefreshMsg: {
            const auto snap = session_.snapshot();
            refresh_status_window_text(snap);

            NOTIFYICONDATAW nid{};
            nid.cbSize = sizeof(nid);
            nid.hWnd = hwnd_;
            nid.uID = kTrayIconId;
            nid.uFlags = NIF_TIP;
            std::wstring tip = L"NashDesk v1 | Auto-Connect Ready | IP: " + utf8_to_wide(snap.local_ips);
            if (tip.size() >= 127) {
                tip.resize(126);
            }
            wcscpy_s(nid.szTip, tip.c_str());
            Shell_NotifyIconW(NIM_MODIFY, &nid);
            return 0;
        }
        case WM_COMMAND: {
            switch (LOWORD(wp)) {
                case kCmdShowStatus:
                    show_status_window();
                    break;
                case kCmdRotatePin:
                case kBtnRotatePin:
                    session_.rotate_pin();
                    break;
                case kCmdDisconnect:
                case kBtnDisconnect:
                    session_.disconnect_client(nashdesk::protocol::DisconnectReason::UserRequested);
                    break;
                case kCmdResetPaired:
                case kBtnResetPaired:
                    session_.reset_paired_devices();
                    break;
                case kCmdExit:
                    session_.stop();
                    DestroyWindow(hwnd_);
                    break;
                default:
                    break;
            }
            return 0;
        }
        case WM_POWERBROADCAST: {
            if (wp == PBT_APMSUSPEND) {
                session_.disconnect_client(nashdesk::protocol::DisconnectReason::HostSleep);
                std::string log;
                VirtualDisplayManager::detach(log);
            }
            return TRUE;
        }
        case WM_CLOSE:
            ShowWindow(hwnd_, SW_HIDE);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd_, msg, wp, lp);
    }
}

void TrayApp::show_context_menu() {
    const auto snap = session_.snapshot();
    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }
    const std::wstring header = L"PIN: " + utf8_to_wide(snap.pin) + L"  (" + utf8_to_wide(snap.local_ips) + L")";
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, header.c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdShowStatus, L"Show Status & Pairing PIN");
    AppendMenuW(menu, MF_STRING, kCmdRotatePin, L"Rotate 6-Digit PIN");
    AppendMenuW(menu, MF_STRING | (snap.state == HostState::Streaming ? 0u : MF_GRAYED), kCmdDisconnect, L"Disconnect Client");
    AppendMenuW(menu, MF_STRING, kCmdResetPaired, L"Reset Paired Devices");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdExit, L"Exit NashDesk Host");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd_, nullptr);
    DestroyMenu(menu);
}

void TrayApp::show_status_window() {
    if (!status_label_) {
        status_label_ = CreateWindowExW(
            0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT,
            14, 12, 380, 175, hwnd_, nullptr, instance_, nullptr);
        CreateWindowExW(
            0, L"BUTTON", L"Rotate PIN", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            14, 198, 105, 30, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kBtnRotatePin)), instance_, nullptr);
        CreateWindowExW(
            0, L"BUTTON", L"Disconnect", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            130, 198, 105, 30, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kBtnDisconnect)), instance_, nullptr);
        CreateWindowExW(
            0, L"BUTTON", L"Reset Paired", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            246, 198, 120, 30, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kBtnResetPaired)), instance_, nullptr);
        status_hwnd_ = hwnd_;
    }

    refresh_status_window_text(session_.snapshot());
    ShowWindow(hwnd_, SW_SHOW);
    SetForegroundWindow(hwnd_);
}

void TrayApp::refresh_status_window_text(const HostUiSnapshot& snap) {
    if (!status_label_) {
        return;
    }
    const wchar_t* state_str = L"Stopped";
    if (snap.state == HostState::Listening) state_str = L"Listening (LAN Ready)";
    if (snap.state == HostState::Streaming) state_str = L"Streaming (2712x1220 @ 120Hz)";

    std::wostringstream oss;
    oss << L"NashDesk v1 Windows Host\n"
        << L"State: " << state_str << L"\n"
        << L"Elevated Mode: " << (is_process_elevated() ? L"Yes (Admin/UIPI OK)" : L"No (Standard User)") << L"\n"
        << L"LAN IPv4: " << utf8_to_wide(snap.local_ips) << L" (TCP " << nashdesk::protocol::kDefaultControlPort
        << L" / UDP " << nashdesk::protocol::kDefaultVideoPort << L")\n"
        << L"LAN Auto-Connect: Enabled (No PIN Required)\n"
        << L"Client: " << (snap.connected_device.empty() ? L"None" : utf8_to_wide(snap.connected_device)) << L"\n"
        << L"Bitrate: " << (snap.bitrate_bps / 1'000'000u) << L" Mbps | FPS: " << snap.fps << L"\n"
        << L"Last: " << utf8_to_wide(snap.last_status);

    SetWindowTextW(status_label_, oss.str().c_str());
}

} // namespace nashdesk::host
