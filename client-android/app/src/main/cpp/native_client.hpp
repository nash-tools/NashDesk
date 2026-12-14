#pragma once

#include "nashdesk/protocol/crypto.hpp"
#include "nashdesk/protocol/udp_transport.hpp"
#include "nashdesk/protocol/wire_types.hpp"

#include <android/native_window.h>
#include <media/NdkMediaCodec.h>

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace nashdesk::client {

struct ClientStatsSnapshot {
    bool connected = false;
    uint16_t rx_fps = 0;
    uint16_t decode_fps = 0;
    uint32_t rtt_us = 0;
    uint32_t decode_us = 0;
    uint32_t host_encode_us = 0;
    uint32_t bitrate_bps = nashdesk::protocol::kDefaultBitrateBps;
    uint32_t pli_count = 0;
    uint64_t last_frame_rx_ms = 0;
    std::string status_text;
};

struct ConnectConfig {
    std::string host_ip;
    uint16_t control_port = nashdesk::protocol::kDefaultControlPort;
    std::string device_name;
    std::string pin_digits;
    bool use_token = false;
    std::array<uint8_t, nashdesk::protocol::kTokenIdBytes> token_id{};
    std::array<uint8_t, nashdesk::protocol::kKeyBytes> token_secret{};
};

class NativeClient {
public:
    using TokenIssuedCallback = std::function<void(
        std::span<const uint8_t, nashdesk::protocol::kTokenIdBytes>,
        std::span<const uint8_t, nashdesk::protocol::kKeyBytes>)>;
    using DisconnectedCallback = std::function<void(const std::string& reason)>;
    using ClipboardReceivedCallback = std::function<void(uint8_t format, std::span<const uint8_t> data)>;

    NativeClient() = default;
    ~NativeClient() { stop(); }

    NativeClient(const NativeClient&) = delete;
    NativeClient& operator=(const NativeClient&) = delete;

    void set_surface(ANativeWindow* window);
    bool start(
        const ConnectConfig& cfg,
        TokenIssuedCallback on_token,
        DisconnectedCallback on_disconnect,
        ClipboardReceivedCallback on_clipboard);
    void stop();

    void send_touch_batch(std::span<const nashdesk::protocol::TouchContact> contacts);
    void send_key_event(const nashdesk::protocol::KeyEventHeader& hdr, std::string_view utf8_text);
    void send_mouse_input(const nashdesk::protocol::MouseInputPayload& mi);
    void send_clipboard(nashdesk::protocol::ClipboardFormat format, std::span<const uint8_t> data);
    void set_orientation(uint16_t width, uint16_t height, uint16_t refresh_hz);
    void set_bitrate(uint32_t bitrate_bps);
    void request_idr();

    ClientStatsSnapshot get_stats() const;

private:
    void session_thread_fn(
        ConnectConfig cfg,
        TokenIssuedCallback on_token,
        DisconnectedCallback on_disconnect,
        ClipboardReceivedCallback on_clipboard);
    void udp_rx_thread_fn(uint32_t session_id);
    void decode_thread_fn();

    bool send_encrypted(nashdesk::protocol::ControlMsgType type, std::span<const uint8_t> payload);
    void send_bitrate_update(uint32_t target_bps);
    void push_decode_frame(nashdesk::protocol::ReassembledFrame&& frame);
    void close_sockets();

    std::mutex surface_mu_;
    ANativeWindow* window_ = nullptr;
    bool surface_dirty_ = false;
    bool codec_reconfig_dirty_ = false;
    std::atomic<uint16_t> codec_width_{nashdesk::protocol::kTargetWidth};
    std::atomic<uint16_t> codec_height_{nashdesk::protocol::kTargetHeight};
    std::atomic<uint32_t> user_max_bitrate_bps_{nashdesk::protocol::kDefaultBitrateBps};
    std::atomic<uint32_t> active_target_bitrate_bps_{nashdesk::protocol::kDefaultBitrateBps};

    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};
    std::atomic<int> tcp_sock_{-1};
    std::atomic<int> udp_sock_{-1};
    uint16_t local_udp_port_ = 0;

    std::mutex aead_tx_mu_;
    std::unique_ptr<nashdesk::protocol::crypto::AeadChannel> aead_;

    std::mutex decode_mu_;
    std::condition_variable decode_cv_;
    std::deque<nashdesk::protocol::ReassembledFrame> decode_queue_;

    std::thread session_thr_;
    std::thread udp_thr_;
    std::thread decode_thr_;

    mutable std::mutex stats_mu_;
    ClientStatsSnapshot stats_{};
};

} // namespace nashdesk::client
