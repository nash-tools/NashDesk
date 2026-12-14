#include "native_client.hpp"

#include <android/log.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstring>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "NashDeskNative", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "NashDeskNative", __VA_ARGS__)

namespace nashdesk::client {

namespace {

uint64_t now_us() noexcept {
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

uint64_t now_ms() noexcept {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

bool send_all(int fd, std::span<const uint8_t> data) {
    size_t sent = 0;
    while (sent < data.size()) {
        const ssize_t n = send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (n <= 0) {
            return false;
        }
        sent += static_cast<size_t>(n);
    }
    return true;
}

bool recv_exact(int fd, std::span<uint8_t> dst, const std::atomic<bool>& running, int timeout_ms) {
    size_t got = 0;
    const uint64_t deadline = timeout_ms > 0 ? (now_ms() + static_cast<uint64_t>(timeout_ms)) : 0;
    while (got < dst.size()) {
        if (!running.load()) {
            return false;
        }
        pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLIN;
        const int rc = poll(&pfd, 1, 100);
        if (rc < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (rc == 0) {
            if (timeout_ms > 0 && now_ms() >= deadline) {
                return false;
            }
            continue;
        }
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            return false;
        }
        const ssize_t n = recv(fd, dst.data() + got, dst.size() - got, 0);
        if (n <= 0) {
            return false;
        }
        got += static_cast<size_t>(n);
    }
    return true;
}

std::optional<std::vector<uint8_t>> recv_framed(int fd, const std::atomic<bool>& running, int timeout_ms) {
    uint8_t len_buf[4]{};
    if (!recv_exact(fd, len_buf, running, timeout_ms)) {
        return std::nullopt;
    }
    const uint32_t len = nashdesk::protocol::read_u32_le(len_buf);
    if (len == 0 || len > nashdesk::protocol::kMaxControlFrameBytes) {
        return std::nullopt;
    }
    std::vector<uint8_t> body(len);
    if (!recv_exact(fd, body, running, 5000)) {
        return std::nullopt;
    }
    return body;
}

AMediaCodec* create_hw_hevc_decoder() {
    // Prefer verified Qualcomm hardware low-latency HEVC decoder from Phase 0 audit
    AMediaCodec* codec = AMediaCodec_createCodecByName("c2.qti.hevc.decoder.low_latency");
    if (codec) {
        LOGI("Created Qualcomm c2.qti.hevc.decoder.low_latency");
        return codec;
    }
    codec = AMediaCodec_createCodecByName("c2.qti.hevc.decoder");
    if (codec) {
        LOGI("Fallback to Qualcomm c2.qti.hevc.decoder");
        return codec;
    }
    LOGE("Qualcomm hardware HEVC decoder unavailable; refusing software fallback.");
    return nullptr;
}

} // namespace

void NativeClient::set_surface(ANativeWindow* window) {
    {
        std::lock_guard<std::mutex> lock(surface_mu_);
        if (window_ == window) {
            return;
        }
        if (window_) {
            ANativeWindow_release(window_);
            window_ = nullptr;
        }
        if (window) {
            ANativeWindow_acquire(window);
            window_ = window;
        }
        surface_dirty_ = true;
    }
    decode_cv_.notify_all();
}

bool NativeClient::start(
    const ConnectConfig& cfg,
    TokenIssuedCallback on_token,
    DisconnectedCallback on_disconnect,
    ClipboardReceivedCallback on_clipboard) {
    stop();
    codec_width_.store(nashdesk::protocol::kTargetWidth);
    codec_height_.store(nashdesk::protocol::kTargetHeight);
    user_max_bitrate_bps_.store(nashdesk::protocol::kDefaultBitrateBps);
    active_target_bitrate_bps_.store(nashdesk::protocol::kDefaultBitrateBps);
    {
        std::lock_guard<std::mutex> lock(stats_mu_);
        stats_ = ClientStatsSnapshot{};
        stats_.status_text = "Connecting...";
    }
    running_.store(true);
    session_thr_ = std::thread(
        &NativeClient::session_thread_fn,
        this,
        cfg,
        std::move(on_token),
        std::move(on_disconnect),
        std::move(on_clipboard));
    return true;
}

void NativeClient::stop() {
    if (connected_.load()) {
        nashdesk::protocol::DisconnectPayload dp{
            static_cast<uint8_t>(nashdesk::protocol::DisconnectReason::UserRequested), {}};
        send_encrypted(
            nashdesk::protocol::ControlMsgType::Disconnect,
            nashdesk::protocol::serialize_pod(dp));
    }
    running_.store(false);
    connected_.store(false);
    close_sockets();
    decode_cv_.notify_all();

    if (udp_thr_.joinable()) udp_thr_.join();
    if (decode_thr_.joinable()) decode_thr_.join();
    if (session_thr_.joinable()) session_thr_.join();

    {
        std::lock_guard<std::mutex> lock(decode_mu_);
        decode_queue_.clear();
    }
    {
        std::lock_guard<std::mutex> lock(surface_mu_);
        if (window_) {
            ANativeWindow_release(window_);
            window_ = nullptr;
        }
    }
}

void NativeClient::close_sockets() {
    const int tf = tcp_sock_.exchange(-1);
    if (tf >= 0) {
        shutdown(tf, SHUT_RDWR);
        close(tf);
    }
    const int uf = udp_sock_.exchange(-1);
    if (uf >= 0) {
        shutdown(uf, SHUT_RDWR);
        close(uf);
    }
}

bool NativeClient::send_encrypted(nashdesk::protocol::ControlMsgType type, std::span<const uint8_t> payload) {
    const int fd = tcp_sock_.load();
    if (fd < 0 || !connected_.load()) {
        return false;
    }
    const auto msg = nashdesk::protocol::encode_control_message(type, payload);
    std::lock_guard<std::mutex> lock(aead_tx_mu_);
    if (!aead_) {
        return false;
    }
    const auto wired = aead_->seal_frame(msg);
    if (!wired.has_value()) {
        return false;
    }
    return send_all(fd, *wired);
}

void NativeClient::send_touch_batch(std::span<const nashdesk::protocol::TouchContact> contacts) {
    if (contacts.empty() || !connected_.load()) {
        return;
    }
    const auto msg = nashdesk::protocol::encode_touch_batch(contacts);
    std::lock_guard<std::mutex> lock(aead_tx_mu_);
    if (!aead_) return;
    const int fd = tcp_sock_.load();
    if (fd < 0) return;
    if (const auto wired = aead_->seal_frame(msg)) {
        send_all(fd, *wired);
    }
}

void NativeClient::send_key_event(const nashdesk::protocol::KeyEventHeader& hdr, std::string_view utf8_text) {
    if (!connected_.load()) {
        return;
    }
    const auto msg = nashdesk::protocol::encode_key_event(hdr, utf8_text);
    std::lock_guard<std::mutex> lock(aead_tx_mu_);
    if (!aead_) return;
    const int fd = tcp_sock_.load();
    if (fd < 0) return;
    if (const auto wired = aead_->seal_frame(msg)) {
        send_all(fd, *wired);
    }
}

void NativeClient::send_mouse_input(const nashdesk::protocol::MouseInputPayload& mi) {
    send_encrypted(
        nashdesk::protocol::ControlMsgType::MouseInput,
        nashdesk::protocol::serialize_pod(mi));
}

void NativeClient::send_clipboard(
    nashdesk::protocol::ClipboardFormat format,
    std::span<const uint8_t> data) {
    if (!connected_.load() || data.empty() || data.size() > nashdesk::protocol::kMaxClipboardBytes) {
        return;
    }
    const auto msg = nashdesk::protocol::encode_clipboard_sync(format, data);
    std::lock_guard<std::mutex> lock(aead_tx_mu_);
    if (!aead_) return;
    const int fd = tcp_sock_.load();
    if (fd < 0) return;
    if (const auto wired = aead_->seal_frame(msg)) {
        send_all(fd, *wired);
    }
}

void NativeClient::set_orientation(uint16_t width, uint16_t height, uint16_t refresh_hz) {
    nashdesk::protocol::SetOrientationPayload so{width, height, refresh_hz, 0};
    send_encrypted(
        nashdesk::protocol::ControlMsgType::SetOrientation,
        nashdesk::protocol::serialize_pod(so));
}

void NativeClient::send_bitrate_update(uint32_t target_bps) {
    const uint32_t clamped = std::clamp(
        target_bps, nashdesk::protocol::kMinBitrateBps, nashdesk::protocol::kMaxBitrateBps);
    active_target_bitrate_bps_.store(clamped);
    nashdesk::protocol::SetBitratePayload br{clamped};
    if (send_encrypted(
            nashdesk::protocol::ControlMsgType::SetBitrate,
            nashdesk::protocol::serialize_pod(br))) {
        std::lock_guard<std::mutex> lock(stats_mu_);
        stats_.bitrate_bps = clamped;
    }
}

void NativeClient::set_bitrate(uint32_t bitrate_bps) {
    const uint32_t clamped = std::clamp(
        bitrate_bps, nashdesk::protocol::kMinBitrateBps, nashdesk::protocol::kMaxBitrateBps);
    user_max_bitrate_bps_.store(clamped);
    send_bitrate_update(clamped);
}

void NativeClient::request_idr() {
    nashdesk::protocol::PliRequestPayload pli{};
    pli.reason = static_cast<uint16_t>(nashdesk::protocol::PliReason::DecoderRecovery);
    send_encrypted(
        nashdesk::protocol::ControlMsgType::PliRequest,
        nashdesk::protocol::serialize_pod(pli));
}

ClientStatsSnapshot NativeClient::get_stats() const {
    std::lock_guard<std::mutex> lock(stats_mu_);
    return stats_;
}

void NativeClient::push_decode_frame(nashdesk::protocol::ReassembledFrame&& frame) {
    const bool is_idr = (frame.flags & nashdesk::protocol::kUdpFlagKeyFrame) != 0;
    {
        std::lock_guard<std::mutex> lock(decode_mu_);
        if (is_idr) {
            decode_queue_.clear();
        } else if (decode_queue_.size() >= 2) {
            decode_queue_.pop_front(); // Keep latency razor-low
        }
        decode_queue_.push_back(std::move(frame));
    }
    decode_cv_.notify_one();
}

void NativeClient::session_thread_fn(
    ConnectConfig cfg,
    TokenIssuedCallback on_token,
    DisconnectedCallback on_disconnect,
    ClipboardReceivedCallback on_clipboard) {
    using namespace nashdesk::protocol;

    std::string exit_reason = "Disconnected";

    auto fail = [&](std::string msg) {
        exit_reason = std::move(msg);
        {
            std::lock_guard<std::mutex> lock(stats_mu_);
            stats_.connected = false;
            stats_.status_text = exit_reason;
        }
        running_.store(false);
        connected_.store(false);
        close_sockets();
        if (on_disconnect) {
            on_disconnect(exit_reason);
        }
    };

    // 1. Bind UDP RX socket first so we know local_udp_port
    int ufd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (ufd < 0) {
        fail("Failed to create UDP socket");
        return;
    }
    const int rcvbuf = 4 * 1024 * 1024;
    setsockopt(ufd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
    const int dscp_vi = 0x88; // DSCP AF41 -> Wi-Fi WMM AC_VI (Video)
    setsockopt(ufd, IPPROTO_IP, IP_TOS, &dscp_vi, sizeof(dscp_vi));

    sockaddr_in uaddr{};
    uaddr.sin_family = AF_INET;
    uaddr.sin_addr.s_addr = htonl(INADDR_ANY);
    uaddr.sin_port = htons(0);
    if (bind(ufd, reinterpret_cast<const sockaddr*>(&uaddr), sizeof(uaddr)) < 0) {
        close(ufd);
        fail("Failed to bind UDP RX socket");
        return;
    }
    socklen_t ulen = sizeof(uaddr);
    getsockname(ufd, reinterpret_cast<sockaddr*>(&uaddr), &ulen);
    local_udp_port_ = ntohs(uaddr.sin_port);
    udp_sock_.store(ufd);

    // 2. Connect TCP control socket
    int tfd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (tfd < 0) {
        fail("Failed to create TCP socket");
        return;
    }
    const int nodelay = 1;
    setsockopt(tfd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
    setsockopt(tfd, IPPROTO_IP, IP_TOS, &dscp_vi, sizeof(dscp_vi));

    sockaddr_in host_addr{};
    host_addr.sin_family = AF_INET;
    host_addr.sin_port = htons(cfg.control_port);
    if (inet_pton(AF_INET, cfg.host_ip.c_str(), &host_addr.sin_addr) != 1) {
        close(tfd);
        fail("Invalid host IPv4 address");
        return;
    }

    if (connect(tfd, reinterpret_cast<const sockaddr*>(&host_addr), sizeof(host_addr)) < 0) {
        close(tfd);
        fail("TCP connect failed (" + cfg.host_ip + ")");
        return;
    }
    tcp_sock_.store(tfd);

    // 3. Handshake: PairOrAuthHello
    auto client_kp = crypto::X25519KeyPair::generate();
    if (!client_kp.has_value()) {
        fail("X25519 keygen failed");
        return;
    }
    std::array<uint8_t, kNonceBytes> c_nonce{};
    crypto::fill_random(c_nonce);

    PairOrAuthHello hello{};
    hello.magic = kProtocolMagic;
    hello.version = kProtocolVersion;
    hello.mode = static_cast<uint8_t>(cfg.use_token ? AuthMode::TokenAuth : AuthMode::AutoTrust);
    hello.codec_id = static_cast<uint8_t>(CodecId::HEVC_8BIT);
    hello.client_udp_port = local_udp_port_;
    std::memcpy(hello.client_ephemeral_pub, client_kp->public_key.data(), kKeyBytes);
    std::memcpy(hello.client_nonce, c_nonce.data(), kNonceBytes);
    const size_t name_copy = std::min(cfg.device_name.size(), kMaxDeviceNameBytes - 1);
    std::memcpy(hello.device_name, cfg.device_name.data(), name_copy);
    if (cfg.use_token) {
        std::memcpy(hello.token_id, cfg.token_id.data(), kTokenIdBytes);
    }

    if (!send_all(tfd, encode_handshake_frame(HandshakeMsgType::PairOrAuthHello, serialize_pod(hello)))) {
        fail("Failed sending PairOrAuthHello");
        return;
    }

    // 4. Receive HostChallenge
    auto ch_frame = recv_framed(tfd, running_, 5000);
    if (!ch_frame.has_value() || ch_frame->size() != 1 + sizeof(HostChallenge) ||
        (*ch_frame)[0] != static_cast<uint8_t>(HandshakeMsgType::HostChallenge)) {
        fail("Invalid HostChallenge");
        return;
    }
    const auto ch_opt = deserialize_pod<HostChallenge>(std::span<const uint8_t>(*ch_frame).subspan(1));
    if (!ch_opt.has_value() || ch_opt->magic != kProtocolMagic) {
        fail("Malformed HostChallenge");
        return;
    }
    const HostChallenge& ch = *ch_opt;
    if (ch.status != static_cast<uint8_t>(ChallengeStatus::Ok)) {
        if (ch.status == static_cast<uint8_t>(ChallengeStatus::InvalidToken)) {
            fail("INVALID_TOKEN");
        } else if (ch.status == static_cast<uint8_t>(ChallengeStatus::Busy)) {
            fail("Host busy with another session");
        } else {
            fail("Host rejected handshake");
        }
        return;
    }

    const auto shared = client_kp->compute_shared_secret(ch.host_ephemeral_pub);
    if (!shared.has_value()) {
        fail("X25519 shared secret failed");
        return;
    }

    std::array<uint8_t, kKeyBytes> auth_psk{};
    if (cfg.use_token) {
        auth_psk = cfg.token_secret;
    } else if (!cfg.pin_digits.empty()) {
        auth_psk = crypto::derive_pin_psk(cfg.pin_digits, c_nonce, ch.host_nonce);
    } else {
        auth_psk = crypto::derive_auto_psk(c_nonce, ch.host_nonce);
    }

    const auto keys = crypto::derive_session_keys(*shared, auth_psk, c_nonce, ch.host_nonce);
    if (!keys.has_value()) {
        fail("HKDF key derivation failed");
        return;
    }

    {
        std::lock_guard<std::mutex> lock(aead_tx_mu_);
        aead_ = std::make_unique<crypto::AeadChannel>(keys->client_to_host, keys->host_to_client);
    }

    const auto c_proof = crypto::compute_auth_proof(
        auth_psk, "C2H", client_kp->public_key, ch.host_ephemeral_pub, c_nonce, ch.host_nonce);
    if (!c_proof.has_value()) {
        fail("Auth proof failed");
        return;
    }

    ClientAuthVerify cav{};
    std::memcpy(cav.client_proof, c_proof->data(), kKeyBytes);
    cav.requested_bitrate_bps = kDefaultBitrateBps;
    cav.codec_id = static_cast<uint8_t>(CodecId::HEVC_8BIT);

    std::vector<uint8_t> cav_msg(1 + sizeof(ClientAuthVerify));
    cav_msg[0] = static_cast<uint8_t>(HandshakeMsgType::ClientAuthVerify);
    std::memcpy(cav_msg.data() + 1, &cav, sizeof(ClientAuthVerify));

    {
        std::lock_guard<std::mutex> lock(aead_tx_mu_);
        const auto wired = aead_->seal_frame(cav_msg);
        if (!wired.has_value() || !send_all(tfd, *wired)) {
            fail("Failed sending ClientAuthVerify");
            return;
        }
    }

    // 5. Receive ServerAuthResult
    auto sar_body = recv_framed(tfd, running_, 8000);
    if (!sar_body.has_value()) {
        fail("PIN verification failed or timed out");
        return;
    }
    std::optional<std::vector<uint8_t>> sar_plain;
    {
        std::lock_guard<std::mutex> lock(aead_tx_mu_);
        sar_plain = aead_->open_frame_body(*sar_body);
    }
    if (!sar_plain.has_value() || sar_plain->size() != 1 + sizeof(ServerAuthResult) ||
        (*sar_plain)[0] != static_cast<uint8_t>(HandshakeMsgType::ServerAuthResult)) {
        fail("Invalid ServerAuthResult");
        return;
    }

    const auto sar_opt = deserialize_pod<ServerAuthResult>(std::span<const uint8_t>(*sar_plain).subspan(1));
    if (!sar_opt.has_value() || sar_opt->status != 0) {
        fail("Server rejected auth");
        return;
    }

    const auto expected_h_proof = crypto::compute_auth_proof(
        auth_psk, "H2C", client_kp->public_key, ch.host_ephemeral_pub, c_nonce, ch.host_nonce);
    if (!expected_h_proof.has_value() ||
        !crypto::constant_time_equal(sar_opt->host_proof, *expected_h_proof)) {
        fail("Host proof mismatch");
        return;
    }

    if (sar_opt->issued_new_token && on_token) {
        on_token(sar_opt->token_id, sar_opt->token_secret);
    }

    connected_.store(true);
    {
        std::lock_guard<std::mutex> lock(stats_mu_);
        stats_.connected = true;
        stats_.bitrate_bps = ch.default_bitrate_bps;
        stats_.last_frame_rx_ms = now_ms();
        stats_.status_text = "Streaming 2712x1220 @ 120Hz";
    }

    // Launch UDP RX and AMediaCodec Decoder threads
    decode_thr_ = std::thread(&NativeClient::decode_thread_fn, this);
    udp_thr_ = std::thread(&NativeClient::udp_rx_thread_fn, this, ch.session_id);

    // Send initial Ping & PLI
    uint64_t last_ping_ms = 0;

    while (running_.load()) {
        const uint64_t tnow = now_ms();
        if (tnow - last_ping_ms >= 1000) {
            PingPongPayload pp{now_us(), 0};
            send_encrypted(ControlMsgType::Ping, serialize_pod(pp));
            last_ping_ms = tnow;
        }

        pollfd pfd{};
        pfd.fd = tfd;
        pfd.events = POLLIN;
        const int prc = poll(&pfd, 1, 200);
        if (prc < 0) {
            if (errno == EINTR) continue;
            exit_reason = "TCP poll error";
            break;
        }
        if (prc == 0) {
            continue;
        }
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            exit_reason = "TCP socket closed";
            break;
        }

        auto body = recv_framed(tfd, running_, 2000);
        if (!body.has_value()) {
            exit_reason = "TCP recv_framed failed";
            break;
        }

        std::optional<std::vector<uint8_t>> plain;
        {
            std::lock_guard<std::mutex> lock(aead_tx_mu_);
            plain = aead_->open_frame_body(*body);
        }
        if (!plain.has_value() || plain->empty()) {
            exit_reason = "TCP AEAD decrypt failed";
            break;
        }

        const auto msg_type = static_cast<ControlMsgType>((*plain)[0]);
        const std::span<const uint8_t> payload(plain->data() + 1, plain->size() - 1);

        if (msg_type == ControlMsgType::Pong) {
            if (auto pong = deserialize_pod<PingPongPayload>(payload)) {
                const uint64_t rtt = now_us() - pong->client_time_us;
                std::lock_guard<std::mutex> lock(stats_mu_);
                stats_.rtt_us = static_cast<uint32_t>(rtt);
            }
        } else if (msg_type == ControlMsgType::StreamStats) {
            if (auto ss = deserialize_pod<StreamStatsPayload>(payload)) {
                std::lock_guard<std::mutex> lock(stats_mu_);
                stats_.host_encode_us = ss->encode_us;
                stats_.bitrate_bps = ss->bitrate_bps;
            }
        } else if (msg_type == ControlMsgType::ClipboardSync) {
            if (auto clip = decode_clipboard_sync(payload)) {
                LOGI("Clipboard received fmt=%u len=%zu", static_cast<unsigned>(clip->format), clip->data.size());
                if (on_clipboard) {
                    on_clipboard(static_cast<uint8_t>(clip->format), clip->data);
                }
            }
        } else if (msg_type == ControlMsgType::VideoConfigChanged) {
            if (auto vc = deserialize_pod<VideoConfigPayload>(payload)) {
                codec_width_.store(vc->width);
                codec_height_.store(vc->height);
                {
                    std::lock_guard<std::mutex> lock(decode_mu_);
                    decode_queue_.clear();
                }
                {
                    std::lock_guard<std::mutex> lock(surface_mu_);
                    codec_reconfig_dirty_ = true;
                }
                decode_cv_.notify_all();
                LOGI("VideoConfigChanged -> %ux%u@%uHz", vc->width, vc->height, vc->refresh_hz);
            }
        } else if (msg_type == ControlMsgType::Disconnect) {
            exit_reason = "Host disconnected";
            break;
        }
    }

    running_.store(false);
    connected_.store(false);
    close_sockets();
    decode_cv_.notify_all();
    if (udp_thr_.joinable()) udp_thr_.join();
    if (decode_thr_.joinable()) decode_thr_.join();

    {
        std::lock_guard<std::mutex> lock(stats_mu_);
        stats_.connected = false;
        stats_.status_text = exit_reason;
    }
    LOGI("Session exited: %s", exit_reason.c_str());
    if (on_disconnect) {
        on_disconnect(exit_reason);
    }
}

void NativeClient::udp_rx_thread_fn(uint32_t session_id) {
    using namespace nashdesk::protocol;

    setpriority(PRIO_PROCESS, 0, -6);

    UdpReassembler reasm(session_id, 22'000); // 22ms incomplete-frame timeout covers Wi-Fi RTT jitter
    std::array<uint8_t, 2048> buf{};
    uint32_t rx_frames = 0;
    uint64_t fps_window_ms = now_ms();
    uint64_t last_pli_ms = 0;
    uint32_t last_pli_total = 0;
    uint32_t clean_seconds = 0;
    uint32_t high_rtt_streak = 0;
    uint64_t last_aimd_change_ms = 0;

    auto emit_pli = [&](const PliTrigger& trig) {
        const uint64_t t = now_ms();
        if (t - last_pli_ms < 25) {
            return; // Avoid spamming PLI on burst loss
        }
        last_pli_ms = t;
        PliRequestPayload req{};
        req.last_complete_frame_id = trig.last_complete_frame_id;
        req.missing_frame_id = trig.missing_frame_id;
        req.reason = static_cast<uint16_t>(trig.reason);
        send_encrypted(ControlMsgType::PliRequest, serialize_pod(req));
        std::lock_guard<std::mutex> lock(stats_mu_);
        ++stats_.pli_count;
    };

    while (running_.load()) {
        const int fd = udp_sock_.load();
        if (fd < 0) break;

        pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLIN;
        const int rc = poll(&pfd, 1, 5);
        const uint64_t tus = now_us();

        if (rc > 0 && (pfd.revents & POLLIN)) {
            for (;;) {
                const ssize_t n = recv(fd, buf.data(), buf.size(), MSG_DONTWAIT);
                if (n <= 0) {
                    break;
                }
                auto res = reasm.push_packet(std::span<const uint8_t>(buf.data(), static_cast<size_t>(n)), tus);
                if (res.pli.has_value()) {
                    emit_pli(*res.pli);
                }
                if (res.frame.has_value()) {
                    ++rx_frames;
                    {
                        std::lock_guard<std::mutex> lock(stats_mu_);
                        stats_.last_frame_rx_ms = now_ms();
                    }
                    push_decode_frame(std::move(*res.frame));
                }
            }
        }

        if (auto tpli = reasm.poll_timeout(now_us())) {
            emit_pli(*tpli);
        }

        const uint64_t tms = now_ms();
        if (tms - fps_window_ms >= 1000) {
            uint32_t pli_total_now = 0;
            uint32_t rtt_now_us = 0;
            {
                std::lock_guard<std::mutex> lock(stats_mu_);
                stats_.rx_fps = static_cast<uint16_t>(rx_frames);
                pli_total_now = stats_.pli_count;
                rtt_now_us = stats_.rtt_us;
            }
            rx_frames = 0;
            fps_window_ms = tms;

            // AIMD auto-bitrate adaptation using user-selected ceiling
            const uint32_t pli_delta = pli_total_now - last_pli_total;
            last_pli_total = pli_total_now;
            if (rtt_now_us > 45'000) {
                ++high_rtt_streak;
            } else {
                high_rtt_streak = 0;
            }

            static constexpr std::array<uint32_t, 5> kTiers = {
                15'000'000u, 25'000'000u, 40'000'000u, 60'000'000u, 80'000'000u};
            const uint32_t cur_bps = active_target_bitrate_bps_.load();
            const uint32_t ceiling_bps = user_max_bitrate_bps_.load();
            size_t cur_idx = 0;
            for (size_t i = 0; i < kTiers.size(); ++i) {
                if (kTiers[i] <= cur_bps) cur_idx = i;
            }

            if ((pli_delta >= 2 || high_rtt_streak >= 2) && (tms - last_aimd_change_ms >= 3000)) {
                clean_seconds = 0;
                if (cur_idx > 0) {
                    const uint32_t next_bps = kTiers[cur_idx - 1];
                    last_aimd_change_ms = tms;
                    LOGI("AIMD step-down -> %u Mbps (pli_delta=%u rtt_us=%u)",
                         next_bps / 1'000'000u, pli_delta, rtt_now_us);
                    send_bitrate_update(next_bps);
                }
            } else if (pli_delta == 0 && rtt_now_us < 25'000) {
                ++clean_seconds;
                if (clean_seconds >= 10 && cur_bps < ceiling_bps && (tms - last_aimd_change_ms >= 3000)) {
                    clean_seconds = 0;
                    if (cur_idx + 1 < kTiers.size()) {
                        const uint32_t next_bps = std::min(ceiling_bps, kTiers[cur_idx + 1]);
                        if (next_bps > cur_bps) {
                            last_aimd_change_ms = tms;
                            LOGI("AIMD step-up -> %u Mbps", next_bps / 1'000'000u);
                            send_bitrate_update(next_bps);
                        }
                    }
                }
            } else {
                clean_seconds = 0;
            }
        }
    }
}

void NativeClient::decode_thread_fn() {
    setpriority(PRIO_PROCESS, 0, -6);

    AMediaCodec* codec = nullptr;
    ANativeWindow* active_window = nullptr;
    std::atomic<bool> drain_running{false};
    std::thread drain_thr;
    std::atomic<uint32_t> decoded_frames{0};
    uint64_t fps_window_ms = now_ms();

    auto destroy_codec = [&]() {
        drain_running.store(false);
        if (codec) {
            AMediaCodec_stop(codec);
        }
        if (drain_thr.joinable()) {
            drain_thr.join();
        }
        if (codec) {
            AMediaCodec_delete(codec);
            codec = nullptr;
        }
        if (active_window) {
            ANativeWindow_release(active_window);
            active_window = nullptr;
        }
    };

    auto start_drain_thread = [&]() {
        drain_running.store(true);
        drain_thr = std::thread([&]() {
            AMediaCodecBufferInfo out_info{};
            while (drain_running.load() && running_.load()) {
                const ssize_t out_idx = AMediaCodec_dequeueOutputBuffer(codec, &out_info, 10'000);
                if (out_idx >= 0) {
                    AMediaCodec_releaseOutputBuffer(codec, static_cast<size_t>(out_idx), true);
                    decoded_frames.fetch_add(1, std::memory_order_relaxed);
                    const uint64_t now_t = now_us();
                    if (out_info.presentationTimeUs > 0 &&
                        now_t >= static_cast<uint64_t>(out_info.presentationTimeUs)) {
                        const uint32_t dec_us =
                            static_cast<uint32_t>(now_t - static_cast<uint64_t>(out_info.presentationTimeUs));
                        std::lock_guard<std::mutex> lock(stats_mu_);
                        stats_.decode_us = dec_us;
                    }
                } else if (out_idx == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED ||
                           out_idx == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED ||
                           out_idx == AMEDIACODEC_INFO_TRY_AGAIN_LATER) {
                    continue;
                } else {
                    if (!drain_running.load() || !running_.load()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            }
        });
    };

    uint32_t configure_failures = 0;

    while (running_.load()) {
        // Check if SurfaceView ANativeWindow or video resolution was updated
        {
            std::lock_guard<std::mutex> lock(surface_mu_);
            if (surface_dirty_ || codec_reconfig_dirty_) {
                surface_dirty_ = false;
                codec_reconfig_dirty_ = false;
                configure_failures = 0;
                destroy_codec();
                if (window_) {
                    ANativeWindow_acquire(window_);
                    active_window = window_;
                }
            }
        }

        if (active_window && !codec) {
            codec = create_hw_hevc_decoder();
            if (codec) {
                const uint16_t cw = codec_width_.load();
                const uint16_t ch = codec_height_.load();
                AMediaFormat* fmt = AMediaFormat_new();
                AMediaFormat_setString(fmt, AMEDIAFORMAT_KEY_MIME, "video/hevc");
                AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_WIDTH, cw);
                AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_HEIGHT, ch);
                AMediaFormat_setInt32(fmt, "low-latency", 1);
                AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_COLOR_RANGE, 1);    // COLOR_RANGE_FULL
                AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_COLOR_STANDARD, 1); // COLOR_STANDARD_BT709
                AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_COLOR_TRANSFER, 3); // COLOR_TRANSFER_SDR_VIDEO
                // Intentionally omit AMEDIAFORMAT_KEY_BIT_RATE so c2.qti.hevc.decoder.low_latency accepts 40-80 Mbps

                const media_status_t cfg_rc = AMediaCodec_configure(codec, fmt, active_window, nullptr, 0);
                const media_status_t start_rc = (cfg_rc == AMEDIA_OK) ? AMediaCodec_start(codec) : cfg_rc;
                AMediaFormat_delete(fmt);
                if (cfg_rc != AMEDIA_OK || start_rc != AMEDIA_OK) {
                    if (configure_failures == 0 || (configure_failures % 10) == 0) {
                        LOGE("AMediaCodec configure/start failed (attempt=%u): cfg=%d start=%d",
                             configure_failures + 1, cfg_rc, start_rc);
                    }
                    ++configure_failures;
                    destroy_codec();
                    // Re-schedule setup if a surface is still attached (recovers cleanly from -19 surface races)
                    {
                        std::lock_guard<std::mutex> lock(surface_mu_);
                        if (window_) {
                            surface_dirty_ = true;
                        }
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                    continue;
                } else {
                    configure_failures = 0;
                    start_drain_thread();
                    request_idr(); // Ask host for immediate IDR now that decoder surface is live
                }
            }
        }

        nashdesk::protocol::ReassembledFrame frame;
        bool have_frame = false;
        {
            std::unique_lock<std::mutex> lock(decode_mu_);
            decode_cv_.wait_for(lock, std::chrono::milliseconds(16), [&] {
                std::lock_guard<std::mutex> sl(surface_mu_);
                return !running_.load() || surface_dirty_ || codec_reconfig_dirty_ || !decode_queue_.empty();
            });
            if (!running_.load()) break;
            if (!decode_queue_.empty()) {
                frame = std::move(decode_queue_.front());
                decode_queue_.pop_front();
                have_frame = true;
            }
        }

        if (have_frame && codec) {
            const ssize_t in_idx = AMediaCodec_dequeueInputBuffer(codec, 4000);
            if (in_idx >= 0) {
                size_t cap = 0;
                uint8_t* dst = AMediaCodec_getInputBuffer(codec, static_cast<size_t>(in_idx), &cap);
                if (dst && cap >= frame.payload.size()) {
                    std::memcpy(dst, frame.payload.data(), frame.payload.size());
                    const uint32_t flags = (frame.flags & nashdesk::protocol::kUdpFlagKeyFrame)
                                               ? AMEDIACODEC_BUFFER_FLAG_KEY_FRAME
                                               : 0;
                    const int64_t submit_us = static_cast<int64_t>(now_us());
                    AMediaCodec_queueInputBuffer(
                        codec,
                        static_cast<size_t>(in_idx),
                        0,
                        frame.payload.size(),
                        submit_us,
                        flags);
                } else {
                    AMediaCodec_queueInputBuffer(codec, static_cast<size_t>(in_idx), 0, 0, 0, 0);
                }
            }
        }

        const uint64_t tms = now_ms();
        if (tms - fps_window_ms >= 1000) {
            const uint32_t dec_cnt = decoded_frames.exchange(0, std::memory_order_relaxed);
            uint16_t rx_snap = 0;
            uint32_t dec_us_snap = 0;
            {
                std::lock_guard<std::mutex> lock(stats_mu_);
                stats_.decode_fps = static_cast<uint16_t>(dec_cnt);
                rx_snap = stats_.rx_fps;
                dec_us_snap = stats_.decode_us;
            }
            if (dec_cnt > 0) {
                LOGI("Perf: rx_fps=%u dec_fps=%u dec_us=%u", rx_snap, dec_cnt, dec_us_snap);
            }
            fps_window_ms = tms;
        }
    }

    destroy_codec();
}

} // namespace nashdesk::client
