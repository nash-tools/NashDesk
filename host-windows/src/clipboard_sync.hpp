#pragma once

#include "nashdesk/protocol/wire_types.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace nashdesk::host {

class ClipboardSync {
public:
    using OutboundCallback = std::function<void(
        nashdesk::protocol::ClipboardFormat format,
        std::span<const uint8_t> data)>;

    ClipboardSync() = default;
    ~ClipboardSync() { stop(); }

    ClipboardSync(const ClipboardSync&) = delete;
    ClipboardSync& operator=(const ClipboardSync&) = delete;

    void start(OutboundCallback on_local_change);
    void stop();

    void apply_remote(
        nashdesk::protocol::ClipboardFormat format,
        std::span<const uint8_t> data);

private:
    void thread_main();
    void handle_local_clipboard_update();

    static uint64_t hash_payload(
        nashdesk::protocol::ClipboardFormat format,
        std::span<const uint8_t> data) noexcept;

    OutboundCallback callback_;
    std::thread worker_;
    std::atomic<bool> running_{false};
    std::atomic<void*> hwnd_{nullptr};
    std::atomic<uint32_t> thread_id_{0};

    std::mutex hash_mu_;
    uint64_t last_hash_ = 0;
};

} // namespace nashdesk::host
