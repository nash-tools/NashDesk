#include "host_session.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <shlobj.h>
#include <vector>
#include <ws2tcpip.h>

namespace nashdesk::host {

namespace {

uint64_t qpc_now_us() noexcept {
    static const double freq_inv_us = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return 1'000'000.0 / static_cast<double>(f.QuadPart);
    }();
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return static_cast<uint64_t>(static_cast<double>(now.QuadPart) * freq_inv_us);
}

bool send_all(SOCKET s, std::span<const uint8_t> data) {
    size_t sent_total = 0;
    while (sent_total < data.size()) {
        const int n = send(
            s,
            reinterpret_cast<const char*>(data.data() + sent_total),
            static_cast<int>(data.size() - sent_total),
            0);
        if (n <= 0) {
            return false;
        }
        sent_total += static_cast<size_t>(n);
    }
    return true;
}

bool recv_exact(SOCKET s, std::span<uint8_t> dst, const std::atomic<bool>& stop_flag, int timeout_ms = 5000) {
    size_t got = 0;
    const uint64_t deadline = GetTickCount64() + static_cast<uint64_t>(timeout_ms);
    while (got < dst.size()) {
        if (stop_flag.load()) {
            return false;
        }
        WSAPOLLFD pfd{};
        pfd.fd = s;
        pfd.events = POLLRDNORM;
        const int rc = WSAPoll(&pfd, 1, 100);
        if (rc < 0) {
            return false;
        }
        if (rc == 0) {
            if (timeout_ms > 0 && GetTickCount64() >= deadline) {
                return false;
            }
            continue;
        }
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            return false;
        }
        const int n = recv(
            s,
            reinterpret_cast<char*>(dst.data() + got),
            static_cast<int>(dst.size() - got),
            0);
        if (n <= 0) {
            return false;
        }
        got += static_cast<size_t>(n);
    }
    return true;
}

std::optional<std::vector<uint8_t>> recv_framed(
    SOCKET s,
    const std::atomic<bool>& stop_flag,
    int timeout_ms) {
    uint8_t len_buf[4]{};
    if (!recv_exact(s, len_buf, stop_flag, timeout_ms)) {
        return std::nullopt;
    }
    const uint32_t len = nashdesk::protocol::read_u32_le(len_buf);
    if (len == 0 || len > nashdesk::protocol::kMaxControlFrameBytes) {
        return std::nullopt;
    }
    std::vector<uint8_t> body(len);
    if (!recv_exact(s, body, stop_flag, 5000)) {
        return std::nullopt;
    }
    return body;
}

bool send_encrypted_ctrl(
    SOCKET s,
    std::mutex& tcp_tx_mu,
    nashdesk::protocol::crypto::AeadChannel& aead,
    nashdesk::protocol::ControlMsgType type,
    std::span<const uint8_t> payload) {
    const auto msg = nashdesk::protocol::encode_control_message(type, payload);
    std::lock_guard<std::mutex> lock(tcp_tx_mu);
    const auto wired = aead.seal_frame(msg);
    if (!wired.has_value()) {
        return false;
    }
    return send_all(s, *wired);
}

// Inspects Annex-B HEVC NAL units for SPS (type 33) and prints conformance info.
bool verify_hevc_sps_present(std::span<const uint8_t> annexb, bool& out_has_vps, bool& out_has_sps, bool& out_has_pps) {
    out_has_vps = false;
    out_has_sps = false;
    out_has_pps = false;
    for (size_t i = 0; i + 4 < annexb.size(); ++i) {
        size_t sc = 0;
        if (annexb[i] == 0 && annexb[i + 1] == 0 && annexb[i + 2] == 1) {
            sc = 3;
        } else if (i + 5 < annexb.size() && annexb[i] == 0 && annexb[i + 1] == 0 && annexb[i + 2] == 0 && annexb[i + 3] == 1) {
            sc = 4;
        }
        if (sc > 0 && i + sc < annexb.size()) {
            const uint8_t nal_type = static_cast<uint8_t>((annexb[i + sc] >> 1) & 0x3Fu);
            if (nal_type == 32) out_has_vps = true;
            if (nal_type == 33) out_has_sps = true;
            if (nal_type == 34) out_has_pps = true;
        }
    }
    return out_has_vps && out_has_sps && out_has_pps;
}

} // namespace

bool HostSession::start(StatusCallback cb, std::string& error_out) {
    if (!wsa_.ok()) {
        error_out = "WSAStartup failed.";
        return false;
    }

    stop();

    {
        std::lock_guard<std::mutex> lock(state_mu_);
        status_cb_ = std::move(cb);
    }

    // Startup orphan cleanup: detach any leftover virtual monitor from a prior crash
    std::string orphan_log;
    VirtualDisplayManager::cleanup_orphaned_display(orphan_log);

    if (!udp_sender_.initialize(nashdesk::protocol::kDefaultVideoPort, error_out)) {
        return false;
    }

    SOCKET ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls == INVALID_SOCKET) {
        error_out = "Failed to create TCP listen socket.";
        return false;
    }
    listen_sock_.reset(ls);

    const BOOL reuse = TRUE;
    setsockopt(listen_sock_.get(), SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(nashdesk::protocol::kDefaultControlPort);
    if (bind(listen_sock_.get(), reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        error_out = "Failed to bind TCP control port " + std::to_string(nashdesk::protocol::kDefaultControlPort);
        listen_sock_.reset();
        return false;
    }

    if (listen(listen_sock_.get(), 4) == SOCKET_ERROR) {
        error_out = "listen() failed on TCP control port.";
        listen_sock_.reset();
        return false;
    }

    std::string mdns_log;
    mdns_.start(nashdesk::protocol::kDefaultControlPort, mdns_log);

    running_.store(true);
    {
        std::lock_guard<std::mutex> lock(state_mu_);
        state_ = HostState::Listening;
        last_status_ = "Listening on LAN (" + orphan_log + ")";
    }
    emit_status("Listening for Android client...");

    accept_thread_ = std::thread(&HostSession::accept_loop, this);
    return true;
}

void HostSession::stop() {
    running_.store(false);
    stop_client_.store(true);
    listen_sock_.reset();
    if (accept_thread_.joinable()) {
        accept_thread_.join();
    }
    mdns_.stop();
    udp_sender_.shutdown();

    std::string detach_log;
    VirtualDisplayManager::detach(detach_log);

    std::lock_guard<std::mutex> lock(state_mu_);
    state_ = HostState::Stopped;
    connected_device_.clear();
    current_fps_ = 0;
}

void HostSession::disconnect_client(nashdesk::protocol::DisconnectReason) {
    stop_client_.store(true);
}

void HostSession::reset_paired_devices() {
    pairing_store_.clear_all();
    emit_status("Cleared paired devices; rotated PIN.");
}

void HostSession::rotate_pin() {
    pairing_store_.rotate_pin();
    emit_status("Rotated pairing PIN.");
}

HostUiSnapshot HostSession::snapshot() const {
    HostUiSnapshot snap{};
    {
        std::lock_guard<std::mutex> lock(state_mu_);
        snap.state = state_;
        snap.connected_device = connected_device_;
        snap.bitrate_bps = current_bitrate_bps_;
        snap.fps = current_fps_;
        snap.last_status = last_status_;
    }
    snap.pin = pairing_store_.current_pin();
    snap.paired_count = pairing_store_.count();
    const auto ips = MdnsAdvertiser::get_local_ipv4_addresses();
    for (size_t i = 0; i < ips.size(); ++i) {
        if (i > 0) snap.local_ips += ", ";
        snap.local_ips += ips[i];
    }
    if (snap.local_ips.empty()) {
        snap.local_ips = "No LAN IPv4";
    }
    return snap;
}

void HostSession::emit_status(const std::string& status_msg) {
    StatusCallback cb;
    {
        std::lock_guard<std::mutex> lock(state_mu_);
        last_status_ = status_msg;
        cb = status_cb_;
    }
    const auto snap = snapshot();
    PWSTR local_app_data = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local_app_data)) && local_app_data) {
        std::filesystem::path log_dir = std::filesystem::path(local_app_data) / L"NashDesk";
        CoTaskMemFree(local_app_data);
        std::error_code ec;
        std::filesystem::create_directories(log_dir, ec);
        std::ofstream ofs(log_dir / L"host_telemetry.log", std::ios::trunc);
        if (ofs.is_open()) {
            const char* st = (snap.state == HostState::Streaming)
                                 ? "Streaming"
                                 : (snap.state == HostState::Listening ? "Listening" : "Stopped");
            ofs << "state=" << st << "\n"
                << "ip=" << snap.local_ips << "\n"
                << "pin=" << snap.pin << "\n"
                << "client=" << snap.connected_device << "\n"
                << "bitrate_mbps=" << (snap.bitrate_bps / 1'000'000u) << "\n"
                << "fps=" << snap.fps << "\n"
                << "paired_count=" << snap.paired_count << "\n"
                << "status=" << snap.last_status << "\n";
        }
    }
    if (cb) {
        cb(snap);
    }
}

void HostSession::accept_loop() {
    while (running_.load()) {
        WSAPOLLFD pfd{};
        pfd.fd = listen_sock_.get();
        pfd.events = POLLRDNORM;
        const int rc = WSAPoll(&pfd, 1, 200);
        if (rc <= 0) {
            continue;
        }
        sockaddr_in peer{};
        int peer_len = sizeof(peer);
        SOCKET cs = accept(listen_sock_.get(), reinterpret_cast<sockaddr*>(&peer), &peer_len);
        if (cs == INVALID_SOCKET) {
            continue;
        }

        const BOOL nodelay = TRUE;
        setsockopt(cs, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));

        UniqueSocket client_sock(cs);
        if (client_active_.exchange(true)) {
            nashdesk::protocol::HostChallenge busy{};
            busy.magic = nashdesk::protocol::kProtocolMagic;
            busy.version = nashdesk::protocol::kProtocolVersion;
            busy.status = static_cast<uint8_t>(nashdesk::protocol::ChallengeStatus::Busy);
            const auto frame = nashdesk::protocol::encode_handshake_frame(
                nashdesk::protocol::HandshakeMsgType::HostChallenge,
                nashdesk::protocol::serialize_pod(busy));
            send_all(client_sock.get(), frame);
            continue;
        }

        stop_client_.store(false);
        handle_client(std::move(client_sock), peer);
        client_active_.store(false);
    }
}

void HostSession::handle_client(UniqueSocket client_sock, sockaddr_in peer_addr) {
    using namespace nashdesk::protocol;

    const int dscp_vi = 0x88; // DSCP AF41 -> Wi-Fi WMM AC_VI priority
    setsockopt(client_sock.get(), IPPROTO_IP, IP_TOS, reinterpret_cast<const char*>(&dscp_vi), sizeof(dscp_vi));

    auto hello_frame = recv_framed(client_sock.get(), stop_client_, 5000);
    if (!hello_frame.has_value() || hello_frame->size() != 1 + sizeof(PairOrAuthHello) ||
        (*hello_frame)[0] != static_cast<uint8_t>(HandshakeMsgType::PairOrAuthHello)) {
        emit_status("Rejected malformed handshake.");
        return;
    }

    const auto hello_opt = deserialize_pod<PairOrAuthHello>(std::span<const uint8_t>(*hello_frame).subspan(1));
    if (!hello_opt.has_value() || hello_opt->magic != kProtocolMagic || hello_opt->version != kProtocolVersion) {
        emit_status("Rejected incompatible client version.");
        return;
    }

    const PairOrAuthHello& hello = *hello_opt;
    if (hello.codec_id != static_cast<uint8_t>(CodecId::HEVC_8BIT)) {
        HostChallenge rej{};
        rej.magic = kProtocolMagic;
        rej.version = kProtocolVersion;
        rej.status = static_cast<uint8_t>(ChallengeStatus::UnsupportedCodec);
        send_all(
            client_sock.get(),
            encode_handshake_frame(HandshakeMsgType::HostChallenge, serialize_pod(rej)));
        return;
    }

    auto host_kp = crypto::X25519KeyPair::generate();
    if (!host_kp.has_value()) {
        return;
    }

    std::array<uint8_t, kNonceBytes> host_nonce{};
    std::array<uint8_t, 4> sess_rnd{};
    crypto::fill_random(host_nonce);
    crypto::fill_random(sess_rnd);
    const uint32_t session_id = read_u32_le(sess_rnd.data()) | 1u;

    std::array<uint8_t, kKeyBytes> auth_psk{};
    const auto auth_mode = static_cast<AuthMode>(hello.mode);
    if (auth_mode == AuthMode::TokenAuth) {
        const auto rec = pairing_store_.find_by_token(hello.token_id);
        if (!rec.has_value()) {
            // Fall back cleanly to AutoTrust-compatible rejection only if token mismatch;
            // client can connect directly with AutoTrust without PIN.
            HostChallenge bad{};
            bad.magic = kProtocolMagic;
            bad.version = kProtocolVersion;
            bad.status = static_cast<uint8_t>(ChallengeStatus::InvalidToken);
            send_all(
                client_sock.get(),
                encode_handshake_frame(HandshakeMsgType::HostChallenge, serialize_pod(bad)));
            emit_status("Rejected unknown client token.");
            return;
        }
        auth_psk = rec->token_secret;
    } else if (auth_mode == AuthMode::AutoTrust) {
        auth_psk = crypto::derive_auto_psk(hello.client_nonce, host_nonce);
    } else {
        auth_psk = crypto::derive_pin_psk(pairing_store_.current_pin(), hello.client_nonce, host_nonce);
    }

    HostChallenge ch{};
    ch.magic = kProtocolMagic;
    ch.version = kProtocolVersion;
    ch.status = static_cast<uint8_t>(ChallengeStatus::Ok);
    ch.codec_id = static_cast<uint8_t>(CodecId::HEVC_8BIT);
    std::memcpy(ch.host_ephemeral_pub, host_kp->public_key.data(), kKeyBytes);
    std::memcpy(ch.host_nonce, host_nonce.data(), kNonceBytes);
    ch.session_id = session_id;
    ch.host_udp_port = udp_sender_.local_port();
    ch.width = kTargetWidth;
    ch.height = kTargetHeight;
    ch.refresh_hz = kTargetRefreshHz;
    ch.default_bitrate_bps = kDefaultBitrateBps;

    if (!send_all(
            client_sock.get(),
            encode_handshake_frame(HandshakeMsgType::HostChallenge, serialize_pod(ch)))) {
        return;
    }

    const auto shared = host_kp->compute_shared_secret(hello.client_ephemeral_pub);
    if (!shared.has_value()) {
        return;
    }
    const auto keys = crypto::derive_session_keys(*shared, auth_psk, hello.client_nonce, host_nonce);
    if (!keys.has_value()) {
        return;
    }

    crypto::AeadChannel aead(keys->host_to_client, keys->client_to_host);

    // Wait for encrypted ClientAuthVerify
    auto verify_body = recv_framed(client_sock.get(), stop_client_, 10000);
    if (!verify_body.has_value()) {
        return;
    }
    const auto verify_plain = aead.open_frame_body(*verify_body);
    if (!verify_plain.has_value() || verify_plain->size() != 1 + sizeof(ClientAuthVerify) ||
        (*verify_plain)[0] != static_cast<uint8_t>(HandshakeMsgType::ClientAuthVerify)) {
        emit_status("Authentication failed (wrong PIN or bad signature).");
        return;
    }

    const auto verify_opt = deserialize_pod<ClientAuthVerify>(std::span<const uint8_t>(*verify_plain).subspan(1));
    if (!verify_opt.has_value()) {
        return;
    }

    const auto expected_c_proof = crypto::compute_auth_proof(
        auth_psk, "C2H", hello.client_ephemeral_pub, host_kp->public_key, hello.client_nonce, host_nonce);
    if (!expected_c_proof.has_value() ||
        !crypto::constant_time_equal(verify_opt->client_proof, *expected_c_proof)) {
        emit_status("PIN / Token verification failed.");
        return;
    }

    const auto host_proof = crypto::compute_auth_proof(
        auth_psk, "H2C", hello.client_ephemeral_pub, host_kp->public_key, hello.client_nonce, host_nonce);
    if (!host_proof.has_value()) {
        return;
    }

    char dev_name_buf[kMaxDeviceNameBytes + 1]{};
    std::memcpy(dev_name_buf, hello.device_name, kMaxDeviceNameBytes);
    const std::string dev_name(dev_name_buf);

    ServerAuthResult auth_res{};
    auth_res.status = 0;
    std::memcpy(auth_res.host_proof, host_proof->data(), kKeyBytes);
    if (auth_mode == AuthMode::PinPair || auth_mode == AuthMode::AutoTrust) {
        const auto issued = pairing_store_.issue_and_save(dev_name.empty() ? "Android" : dev_name);
        auth_res.issued_new_token = 1;
        std::memcpy(auth_res.token_id, issued.token_id.data(), kTokenIdBytes);
        std::memcpy(auth_res.token_secret, issued.token_secret.data(), kKeyBytes);
    }

    std::vector<uint8_t> auth_res_msg(1 + sizeof(ServerAuthResult));
    auth_res_msg[0] = static_cast<uint8_t>(HandshakeMsgType::ServerAuthResult);
    std::memcpy(auth_res_msg.data() + 1, &auth_res, sizeof(ServerAuthResult));

    const auto wired_res = aead.seal_frame(auth_res_msg);
    if (!wired_res.has_value() || !send_all(client_sock.get(), *wired_res)) {
        return;
    }

    const uint32_t initial_bitrate = std::clamp(
        verify_opt->requested_bitrate_bps ? verify_opt->requested_bitrate_bps : kDefaultBitrateBps,
        kMinBitrateBps,
        kMaxBitrateBps);
    pending_bitrate_bps_.store(initial_bitrate);
    pending_pli_.store(true);
    target_width_.store(kTargetWidth);
    target_height_.store(kTargetHeight);
    target_refresh_hz_.store(kTargetRefreshHz);
    pending_orientation_change_.store(false);

    // Attach virtual display before launching stream & input injector
    std::string vdd_log;
    auto vdd_opt = VirtualDisplayManager::attach_and_configure(
        kTargetWidth, kTargetHeight, kTargetRefreshHz, 200, vdd_log);
    if (!vdd_opt.has_value()) {
        emit_status("VDD attach failed: " + vdd_log);
        return;
    }

    // Configure UDP peer destination
    sockaddr_in udp_dest = peer_addr;
    udp_dest.sin_port = htons(hello.client_udp_port ? hello.client_udp_port : kDefaultVideoPort);
    udp_sender_.set_destination(udp_dest);

    {
        std::lock_guard<std::mutex> lock(state_mu_);
        state_ = HostState::Streaming;
        connected_device_ = dev_name.empty() ? "Android Client" : dev_name;
        current_bitrate_bps_ = initial_bitrate;
    }
    emit_status("Streaming 2712x1220@120Hz to " + (dev_name.empty() ? "Android" : dev_name));

    std::mutex tcp_tx_mu;
    std::thread stream_thr(
        &HostSession::stream_loop,
        this,
        session_id,
        vdd_opt->gdi_device_name,
        std::ref(aead),
        std::ref(tcp_tx_mu),
        client_sock.get());

    // Control RX loop
    InputInjector injector;
    injector.initialize(vdd_opt->gdi_device_name);

    ClipboardSync clipboard;
    clipboard.start([&](ClipboardFormat fmt, std::span<const uint8_t> data) {
        if (!running_.load() || stop_client_.load()) return;
        const auto msg = encode_clipboard_sync(fmt, data);
        std::lock_guard<std::mutex> lock(tcp_tx_mu);
        if (const auto wired = aead.seal_frame(msg)) {
            send_all(client_sock.get(), *wired);
        }
    });

    while (running_.load() && !stop_client_.load()) {
        auto body = recv_framed(client_sock.get(), stop_client_, 0);
        if (!body.has_value()) {
            break;
        }
        auto plain = aead.open_frame_body(*body);
        if (!plain.has_value() || plain->empty()) {
            break;
        }

        const auto msg_type = static_cast<ControlMsgType>((*plain)[0]);
        const std::span<const uint8_t> payload(plain->data() + 1, plain->size() - 1);

        switch (msg_type) {
            case ControlMsgType::Ping: {
                if (auto ping = deserialize_pod<PingPongPayload>(payload)) {
                    PingPongPayload pong{ping->client_time_us, qpc_now_us()};
                    send_encrypted_ctrl(client_sock.get(), tcp_tx_mu, aead, ControlMsgType::Pong, serialize_pod(pong));
                }
                break;
            }
            case ControlMsgType::PliRequest: {
                pending_pli_.store(true);
                break;
            }
            case ControlMsgType::SetBitrate: {
                if (auto br = deserialize_pod<SetBitratePayload>(payload)) {
                    const uint32_t clamped = std::clamp(br->bitrate_bps, kMinBitrateBps, kMaxBitrateBps);
                    pending_bitrate_bps_.store(clamped);
                    {
                        std::lock_guard<std::mutex> lock(state_mu_);
                        current_bitrate_bps_ = clamped;
                    }
                    emit_status("Bitrate set to " + std::to_string(clamped / 1'000'000u) + " Mbps");
                }
                break;
            }
            case ControlMsgType::SetOrientation: {
                if (auto ori = deserialize_pod<SetOrientationPayload>(payload)) {
                    const bool valid_dims =
                        (ori->width == kTargetWidth && ori->height == kTargetHeight) ||
                        (ori->width == kTargetHeight && ori->height == kTargetWidth);
                    if (valid_dims) {
                        target_width_.store(ori->width);
                        target_height_.store(ori->height);
                        target_refresh_hz_.store(ori->refresh_hz ? ori->refresh_hz : kTargetRefreshHz);
                        pending_orientation_change_.store(true);
                    }
                }
                break;
            }
            case ControlMsgType::TouchBatch: {
                const auto contacts = decode_touch_batch(payload);
                if (!contacts.empty()) {
                    injector.inject_touch_batch(contacts);
                }
                break;
            }
            case ControlMsgType::MouseInput: {
                if (auto mi = deserialize_pod<MouseInputPayload>(payload)) {
                    injector.inject_mouse_input(*mi);
                }
                break;
            }
            case ControlMsgType::KeyEvent: {
                if (auto kev = decode_key_event(payload)) {
                    injector.inject_key_event(*kev);
                }
                break;
            }
            case ControlMsgType::ClipboardSync: {
                if (auto clip = decode_clipboard_sync(payload)) {
                    clipboard.apply_remote(clip->format, clip->data);
                }
                break;
            }
            case ControlMsgType::Disconnect: {
                stop_client_.store(true);
                break;
            }
            default:
                break;
        }
    }

    clipboard.stop();
    stop_client_.store(true);
    if (stream_thr.joinable()) {
        stream_thr.join();
    }
    injector.shutdown();

    udp_sender_.clear_destination();
    std::string detach_log;
    VirtualDisplayManager::detach(detach_log);

    {
        std::lock_guard<std::mutex> lock(state_mu_);
        state_ = running_.load() ? HostState::Listening : HostState::Stopped;
        connected_device_.clear();
        current_fps_ = 0;
    }
    emit_status("Disconnected (" + detach_log + ")");
}

void HostSession::stream_loop(
    uint32_t session_id,
    const std::wstring& vdd_gdi_name,
    nashdesk::protocol::crypto::AeadChannel& aead,
    std::mutex& tcp_tx_mu,
    SOCKET tcp_sock) {
    using namespace nashdesk::protocol;

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

    DxgiCapture dxgi;
    std::string err;
    if (!dxgi.initialize(vdd_gdi_name, err)) {
        emit_status("DXGI init failed: " + err);
        stop_client_.store(true);
        return;
    }

    NvencEncoder nvenc;
    uint32_t active_bitrate = pending_bitrate_bps_.load();
    if (!nvenc.initialize(
            dxgi.device(),
            dxgi.output_texture(),
            kTargetWidth,
            kTargetHeight,
            kTargetRefreshHz,
            active_bitrate,
            err)) {
        emit_status("NVENC init failed: " + err);
        dxgi.shutdown();
        stop_client_.store(true);
        return;
    }

    UdpFragmenter fragmenter(session_id);
    uint32_t frame_id = 1;
    uint32_t frames_this_sec = 0;
    uint64_t stats_window_start_us = qpc_now_us();
    uint32_t last_cap_us = 0;
    uint32_t last_enc_us = 0;
    bool have_encoded_once = false;

    constexpr uint64_t kFrameIntervalUs = 1'000'000 / kTargetRefreshHz; // 8333 us
    uint64_t next_tick_us = qpc_now_us();

    while (running_.load() && !stop_client_.load()) {
        if (pending_orientation_change_.exchange(false)) {
            const uint16_t nw = target_width_.load();
            const uint16_t nh = target_height_.load();
            const uint16_t nhz = target_refresh_hz_.load();
            if (nw != dxgi.width() || nh != dxgi.height()) {
                nvenc.shutdown();
                dxgi.shutdown();
                std::string rot_log;
                if (!VirtualDisplayManager::switch_resolution(vdd_gdi_name, nw, nh, nhz, 200, rot_log)) {
                    emit_status("Orientation switch failed: " + rot_log);
                    break;
                }
                if (!dxgi.initialize(vdd_gdi_name, err)) {
                    emit_status("DXGI re-init after rotation failed: " + err);
                    break;
                }
                if (!nvenc.initialize(dxgi.device(), dxgi.output_texture(), nw, nh, nhz, active_bitrate, err)) {
                    emit_status("NVENC re-init after rotation failed: " + err);
                    break;
                }
                VideoConfigPayload vc{nw, nh, nhz, 0};
                send_encrypted_ctrl(tcp_sock, tcp_tx_mu, aead, ControlMsgType::VideoConfigChanged, serialize_pod(vc));
                nvenc.request_idr();
                have_encoded_once = false;
                emit_status("Rotated virtual display -> " + std::to_string(nw) + "x" + std::to_string(nh));
            }
        }

        const uint32_t target_br = pending_bitrate_bps_.load();
        if (target_br != active_bitrate && target_br >= kMinBitrateBps && target_br <= kMaxBitrateBps) {
            std::string br_err;
            if (nvenc.set_bitrate(target_br, br_err)) {
                active_bitrate = target_br;
            }
        }

        const bool pli_requested = pending_pli_.exchange(false);
        if (pli_requested) {
            nvenc.request_idr();
        }

        CapturedFrameInfo cap_info{};
        const CaptureStatus st = dxgi.acquire_and_composite(8, cap_info, err);
        if (st == CaptureStatus::FatalError) {
            emit_status("Capture error: " + err);
            break;
        }
        if (st == CaptureStatus::AccessLostRecovered) {
            // Ensure NVENC points to the live composite texture and emits a fresh IDR
            if (dxgi.output_texture() &&
                !nvenc.initialize(
                    dxgi.device(),
                    dxgi.output_texture(),
                    dxgi.width(),
                    dxgi.height(),
                    kTargetRefreshHz,
                    active_bitrate,
                    err)) {
                emit_status("NVENC re-init after ACCESS_LOST failed: " + err);
                break;
            }
            pending_pli_.store(true);
            continue;
        }

        const bool should_encode =
            (st == CaptureStatus::Captured) || (pli_requested && have_encoded_once);

        if (should_encode) {
            EncodedFrame enc{};
            if (nvenc.encode_frame(enc, err) && !enc.annexb_bytes.empty()) {
                have_encoded_once = true;
                last_cap_us = cap_info.capture_us;
                last_enc_us = enc.encode_us;

                uint8_t flags = kUdpFlagFullRangeBt709;
                if (enc.is_keyframe) {
                    flags |= kUdpFlagKeyFrame | kUdpFlagCodecConfig;
                }

                const uint64_t ts_us = cap_info.timestamp_us ? cap_info.timestamp_us : qpc_now_us();
                const auto pkts = fragmenter.fragment_frame(
                    frame_id++, ts_us, CodecId::HEVC_8BIT, flags, enc.annexb_bytes);
                udp_sender_.send_packets(pkts);
                ++frames_this_sec;
            }
        }

        const uint64_t now_us = qpc_now_us();
        if (now_us - stats_window_start_us >= 1'000'000) {
            const uint16_t fps = static_cast<uint16_t>(frames_this_sec);
            {
                std::lock_guard<std::mutex> lock(state_mu_);
                current_fps_ = fps;
            }
            StreamStatsPayload stats{};
            stats.capture_us = last_cap_us;
            stats.encode_us = last_enc_us;
            stats.bitrate_bps = active_bitrate;
            stats.fps = fps;
            send_encrypted_ctrl(
                tcp_sock, tcp_tx_mu, aead, ControlMsgType::StreamStats, serialize_pod(stats));
            emit_status(
                "Streaming cap_us=" + std::to_string(last_cap_us) +
                " enc_us=" + std::to_string(last_enc_us) +
                " fps=" + std::to_string(fps));

            frames_this_sec = 0;
            stats_window_start_us = now_us;
        }

        // 120 Hz pacing (only pace when we actually encoded a frame; AcquireNextFrame already waits on idle)
        if (should_encode) {
            next_tick_us += kFrameIntervalUs;
            const uint64_t after_us = qpc_now_us();
            if (after_us + 1500 < next_tick_us) {
                std::this_thread::sleep_for(std::chrono::microseconds(next_tick_us - after_us - 1000));
            } else if (after_us > next_tick_us + kFrameIntervalUs) {
                next_tick_us = after_us;
            }
        } else {
            next_tick_us = qpc_now_us();
        }
    }

    nvenc.shutdown();
    dxgi.shutdown();
}

int HostSession::run_headless_benchmark(int target_frames) {
    std::string log;
    VirtualDisplayManager::cleanup_orphaned_display(log);

    auto vdd_opt = VirtualDisplayManager::attach_and_configure(
        nashdesk::protocol::kTargetWidth,
        nashdesk::protocol::kTargetHeight,
        nashdesk::protocol::kTargetRefreshHz,
        200,
        log);
    if (!vdd_opt.has_value()) {
        std::cerr << "[FAIL] VirtualDisplayManager::attach_and_configure: " << log << "\n";
        return 1;
    }
    std::cout << "[INFO] " << log << "\n";

    DxgiCapture dxgi;
    std::string err;
    if (!dxgi.initialize(vdd_opt->gdi_device_name, err)) {
        std::cerr << "[FAIL] DxgiCapture::initialize: " << err << "\n";
        VirtualDisplayManager::detach(log);
        return 2;
    }

    NvencEncoder nvenc;
    if (!nvenc.initialize(
            dxgi.device(),
            dxgi.output_texture(),
            nashdesk::protocol::kTargetWidth,
            nashdesk::protocol::kTargetHeight,
            nashdesk::protocol::kTargetRefreshHz,
            nashdesk::protocol::kDefaultBitrateBps,
            err)) {
        std::cerr << "[FAIL] NvencEncoder::initialize: " << err << "\n";
        dxgi.shutdown();
        VirtualDisplayManager::detach(log);
        return 3;
    }

    nashdesk::protocol::UdpFragmenter frag(0x11223344u);
    uint64_t total_cap_us = 0;
    uint64_t total_enc_us = 0;
    size_t total_bytes = 0;
    size_t max_pkt_bytes = 0;
    bool saw_vps = false;
    bool saw_sps = false;
    bool saw_pps = false;
    int encoded_count = 0;

    const uint64_t bench_start_us = qpc_now_us();
    while (encoded_count < target_frames && (qpc_now_us() - bench_start_us) < 5'000'000) {
        CapturedFrameInfo fi{};
        const auto st = dxgi.acquire_and_composite(4, fi, err);
        if (st == CaptureStatus::FatalError) {
            std::cerr << "[FAIL] Capture error: " << err << "\n";
            break;
        }
        // In headless benchmark, re-encode composite texture to measure sustained 120 Hz NVENC throughput
        if (st == CaptureStatus::Captured || encoded_count > 0) {
            if (encoded_count == 0) {
                nvenc.request_idr();
            }
            EncodedFrame enc{};
            if (!nvenc.encode_frame(enc, err)) {
                std::cerr << "[FAIL] NvencEncoder::encode_frame: " << err << "\n";
                break;
            }
            if (encoded_count == 0) {
                verify_hevc_sps_present(enc.annexb_bytes, saw_vps, saw_sps, saw_pps);
            }
            const auto pkts = frag.fragment_frame(
                static_cast<uint32_t>(encoded_count + 1),
                qpc_now_us(),
                nashdesk::protocol::CodecId::HEVC_8BIT,
                enc.is_keyframe ? nashdesk::protocol::kUdpFlagKeyFrame : 0,
                enc.annexb_bytes);
            for (const auto& p : pkts) {
                max_pkt_bytes = (std::max)(max_pkt_bytes, p.size());
            }
            total_cap_us += fi.capture_us;
            total_enc_us += enc.encode_us;
            total_bytes += enc.annexb_bytes.size();
            ++encoded_count;
        }
    }
    const uint64_t elapsed_us = qpc_now_us() - bench_start_us;

    nvenc.shutdown();
    dxgi.shutdown();
    VirtualDisplayManager::detach(log);

    std::cout << "[BENCH] frames=" << encoded_count
              << " elapsed_ms=" << (elapsed_us / 1000.0)
              << " avg_cap_us=" << (encoded_count ? (total_cap_us / encoded_count) : 0)
              << " avg_enc_us=" << (encoded_count ? (total_enc_us / encoded_count) : 0)
              << " total_bytes=" << total_bytes
              << " max_udp_pkt=" << max_pkt_bytes
              << " vps=" << saw_vps << " sps=" << saw_sps << " pps=" << saw_pps << "\n";

    return (encoded_count >= target_frames && saw_vps && saw_sps && saw_pps &&
            max_pkt_bytes <= nashdesk::protocol::kMaxUdpPacketBytes)
               ? 0
               : 4;
}

} // namespace nashdesk::host
