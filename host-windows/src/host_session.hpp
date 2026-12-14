#pragma once

#include "clipboard_sync.hpp"
#include "dxgi_capture.hpp"
#include "input_injector.hpp"
#include "mdns_advertiser.hpp"
#include "nvenc_encoder.hpp"
#include "pairing_store.hpp"
#include "udp_sender.hpp"
#include "virtual_display.hpp"
#include "win_raii.hpp"

#include "nashdesk/protocol/crypto.hpp"
#include "nashdesk/protocol/udp_transport.hpp"
#include "nashdesk/protocol/wire_types.hpp"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace nashdesk::host {

enum class HostState {
    Stopped,
    Listening,
    Streaming,
};

struct HostUiSnapshot {
    HostState state = HostState::Stopped;
    std::string pin;
    std::string local_ips;
    std::string connected_device;
    uint32_t bitrate_bps = nashdesk::protocol::kDefaultBitrateBps;
    uint16_t fps = 0;
    size_t paired_count = 0;
    std::string last_status;
};

class HostSession {
public:
    using StatusCallback = std::function<void(const HostUiSnapshot&)>;

    HostSession() = default;
    ~HostSession() { stop(); }

    HostSession(const HostSession&) = delete;
    HostSession& operator=(const HostSession&) = delete;

    bool start(StatusCallback cb, std::string& error_out);
    void stop();

    void disconnect_client(nashdesk::protocol::DisconnectReason reason);
    void reset_paired_devices();
    void rotate_pin();

    HostUiSnapshot snapshot() const;

    // Headless Phase 3 verification helper: attach VDD, capture & encode N frames, verify SPS/VUI.
    static int run_headless_benchmark(int target_frames);

private:
    void accept_loop();
    void handle_client(UniqueSocket client_sock, sockaddr_in peer_addr);
    void stream_loop(
        uint32_t session_id,
        const std::wstring& vdd_gdi_name,
        nashdesk::protocol::crypto::AeadChannel& aead,
        std::mutex& tcp_tx_mu,
        SOCKET tcp_sock);
    void emit_status(const std::string& status_msg);

    WsaSession wsa_;
    PairingStore pairing_store_;
    MdnsAdvertiser mdns_;
    UdpSender udp_sender_;
    UniqueSocket listen_sock_;

    std::thread accept_thread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> client_active_{false};
    std::atomic<bool> stop_client_{false};
    std::atomic<bool> pending_pli_{false};
    std::atomic<uint32_t> pending_bitrate_bps_{0};
    std::atomic<bool> pending_orientation_change_{false};
    std::atomic<uint16_t> target_width_{nashdesk::protocol::kTargetWidth};
    std::atomic<uint16_t> target_height_{nashdesk::protocol::kTargetHeight};
    std::atomic<uint16_t> target_refresh_hz_{nashdesk::protocol::kTargetRefreshHz};

    mutable std::mutex state_mu_;
    StatusCallback status_cb_;
    HostState state_ = HostState::Stopped;
    std::string connected_device_;
    uint32_t current_bitrate_bps_ = nashdesk::protocol::kDefaultBitrateBps;
    uint16_t current_fps_ = 0;
    std::string last_status_ = "Idle";
};

} // namespace nashdesk::host
