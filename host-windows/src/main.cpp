#include "host_session.hpp"
#include "tray_app.hpp"
#include "win_raii.hpp"

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <io.h>

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR cmd_line, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    if (cmd_line && wcsstr(cmd_line, L"--benchmark-headless") != nullptr) {
        auto bind_std = [](DWORD std_id, FILE* stream, const char* mode) {
            HANDLE h = GetStdHandle(std_id);
            if (h != nullptr && h != INVALID_HANDLE_VALUE) {
                const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(h), _O_TEXT);
                if (fd != -1) {
                    FILE* fp = _fdopen(fd, mode);
                    if (fp) {
                        *stream = *fp;
                    }
                }
            }
        };
        if (GetStdHandle(STD_OUTPUT_HANDLE) == nullptr || GetStdHandle(STD_OUTPUT_HANDLE) == INVALID_HANDLE_VALUE) {
            if (AttachConsole(ATTACH_PARENT_PROCESS) || AllocConsole()) {
                FILE* fp = nullptr;
                freopen_s(&fp, "CONOUT$", "w", stdout);
                freopen_s(&fp, "CONOUT$", "w", stderr);
            }
        } else {
            bind_std(STD_OUTPUT_HANDLE, stdout, "w");
            bind_std(STD_ERROR_HANDLE, stderr, "w");
        }
        return nashdesk::host::HostSession::run_headless_benchmark(120);
    }

    nashdesk::host::UniqueHandle single_instance(
        CreateMutexW(nullptr, TRUE, L"Local\\NashDeskHostSingleInstance"));
    if (single_instance && GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBoxW(nullptr, L"NashDesk Host is already running in the system tray.", L"NashDesk", MB_OK | MB_ICONINFORMATION);
        return 0;
    }

    nashdesk::host::HostSession session;
    nashdesk::host::TrayApp tray(session);
    if (!tray.create(instance)) {
        return 1;
    }

    std::string err;
    if (!session.start([&tray](const nashdesk::host::HostUiSnapshot& snap) { tray.update_ui(snap); }, err)) {
        MessageBoxA(nullptr, err.c_str(), "NashDesk Host Startup Error", MB_OK | MB_ICONERROR);
        return 2;
    }

    const int rc = tray.run_message_loop();
    session.stop();
    return rc;
}
