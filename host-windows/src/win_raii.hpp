#pragma once

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <utility>

namespace nashdesk::host {

struct HandleCloser {
    void operator()(HANDLE h) const noexcept {
        if (h != nullptr && h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
        }
    }
};

class UniqueHandle {
public:
    UniqueHandle() = default;
    explicit UniqueHandle(HANDLE h) noexcept : h_(h) {}
    ~UniqueHandle() { reset(); }

    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;

    UniqueHandle(UniqueHandle&& other) noexcept : h_(std::exchange(other.h_, INVALID_HANDLE_VALUE)) {}
    UniqueHandle& operator=(UniqueHandle&& other) noexcept {
        if (this != &other) {
            reset();
            h_ = std::exchange(other.h_, INVALID_HANDLE_VALUE);
        }
        return *this;
    }

    HANDLE get() const noexcept { return h_; }
    bool valid() const noexcept { return h_ != nullptr && h_ != INVALID_HANDLE_VALUE; }
    explicit operator bool() const noexcept { return valid(); }

    void reset(HANDLE nh = INVALID_HANDLE_VALUE) noexcept {
        if (valid()) {
            CloseHandle(h_);
        }
        h_ = nh;
    }

private:
    HANDLE h_ = INVALID_HANDLE_VALUE;
};

class UniqueLibrary {
public:
    UniqueLibrary() = default;
    explicit UniqueLibrary(HMODULE mod) noexcept : mod_(mod) {}
    ~UniqueLibrary() { reset(); }

    UniqueLibrary(const UniqueLibrary&) = delete;
    UniqueLibrary& operator=(const UniqueLibrary&) = delete;

    UniqueLibrary(UniqueLibrary&& other) noexcept : mod_(std::exchange(other.mod_, nullptr)) {}
    UniqueLibrary& operator=(UniqueLibrary&& other) noexcept {
        if (this != &other) {
            reset();
            mod_ = std::exchange(other.mod_, nullptr);
        }
        return *this;
    }

    HMODULE get() const noexcept { return mod_; }
    explicit operator bool() const noexcept { return mod_ != nullptr; }

    void reset(HMODULE nmod = nullptr) noexcept {
        if (mod_ != nullptr) {
            FreeLibrary(mod_);
        }
        mod_ = nmod;
    }

private:
    HMODULE mod_ = nullptr;
};

class UniqueSocket {
public:
    UniqueSocket() = default;
    explicit UniqueSocket(SOCKET s) noexcept : s_(s) {}
    ~UniqueSocket() { reset(); }

    UniqueSocket(const UniqueSocket&) = delete;
    UniqueSocket& operator=(const UniqueSocket&) = delete;

    UniqueSocket(UniqueSocket&& other) noexcept : s_(std::exchange(other.s_, INVALID_SOCKET)) {}
    UniqueSocket& operator=(UniqueSocket&& other) noexcept {
        if (this != &other) {
            reset();
            s_ = std::exchange(other.s_, INVALID_SOCKET);
        }
        return *this;
    }

    SOCKET get() const noexcept { return s_; }
    bool valid() const noexcept { return s_ != INVALID_SOCKET; }
    explicit operator bool() const noexcept { return valid(); }

    void reset(SOCKET ns = INVALID_SOCKET) noexcept {
        if (s_ != INVALID_SOCKET) {
            closesocket(s_);
        }
        s_ = ns;
    }

private:
    SOCKET s_ = INVALID_SOCKET;
};

class WsaSession {
public:
    WsaSession() noexcept {
        WSADATA wsa{};
        ok_ = (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    }
    ~WsaSession() {
        if (ok_) {
            WSACleanup();
        }
    }
    WsaSession(const WsaSession&) = delete;
    WsaSession& operator=(const WsaSession&) = delete;
    bool ok() const noexcept { return ok_; }

private:
    bool ok_ = false;
};

} // namespace nashdesk::host
