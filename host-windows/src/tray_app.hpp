#pragma once

#include "host_session.hpp"

#include <windows.h>

namespace nashdesk::host {

class TrayApp {
public:
    explicit TrayApp(HostSession& session);
    ~TrayApp();

    TrayApp(const TrayApp&) = delete;
    TrayApp& operator=(const TrayApp&) = delete;

    bool create(HINSTANCE instance);
    int run_message_loop();
    void update_ui(const HostUiSnapshot& snap);

private:
    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT handle_message(UINT msg, WPARAM wp, LPARAM lp);
    void show_context_menu();
    void show_status_window();
    void refresh_status_window_text(const HostUiSnapshot& snap);

    HostSession& session_;
    HINSTANCE instance_ = nullptr;
    HWND hwnd_ = nullptr;
    HWND status_hwnd_ = nullptr;
    HWND status_label_ = nullptr;
    bool tray_added_ = false;
};

} // namespace nashdesk::host
