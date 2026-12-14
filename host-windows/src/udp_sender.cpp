#include "udp_sender.hpp"

#include <mmsystem.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <thread>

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

void pace_until_us(uint64_t target_us) noexcept {
    for (;;) {
        const uint64_t now = qpc_now_us();
        if (now >= target_us) {
            break;
        }
        if (target_us - now > 1200) {
            std::this_thread::sleep_for(std::chrono::microseconds(250));
        } else {
            YieldProcessor();
        }
    }
}

} // namespace

bool UdpSender::initialize(uint16_t local_port, std::string& error_out) {
    shutdown();

    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) {
        error_out = "Failed to create UDP socket (" + std::to_string(WSAGetLastError()) + ").";
        return false;
    }
    sock_.reset(s);

    const int snd_buf = 4 * 1024 * 1024;
    setsockopt(sock_.get(), SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&snd_buf), sizeof(snd_buf));
    const int dscp_vi = 0x88; // DSCP AF41 -> Wi-Fi WMM AC_VI (Video) priority
    setsockopt(sock_.get(), IPPROTO_IP, IP_TOS, reinterpret_cast<const char*>(&dscp_vi), sizeof(dscp_vi));

    sockaddr_in bind_addr{};
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    bind_addr.sin_port = htons(local_port);
    if (bind(sock_.get(), reinterpret_cast<const sockaddr*>(&bind_addr), sizeof(bind_addr)) == SOCKET_ERROR) {
        error_out = "Failed to bind UDP socket (" + std::to_string(WSAGetLastError()) + ").";
        sock_.reset();
        return false;
    }

    int addr_len = sizeof(bind_addr);
    if (getsockname(sock_.get(), reinterpret_cast<sockaddr*>(&bind_addr), &addr_len) == 0) {
        local_port_ = ntohs(bind_addr.sin_port);
    } else {
        local_port_ = local_port;
    }

    timeBeginPeriod(1);
    return true;
}

void UdpSender::shutdown() {
    if (sock_) {
        timeEndPeriod(1);
        sock_.reset();
    }
    has_dest_ = false;
}

void UdpSender::set_destination(const sockaddr_in& peer_addr) noexcept {
    dest_ = peer_addr;
    has_dest_ = true;
}

bool UdpSender::send_packets(const std::vector<std::vector<uint8_t>>& packets) {
    if (!sock_ || !has_dest_ || packets.empty()) {
        return false;
    }

    const size_t total = packets.size();
    // Micro-pace large frames (>12 fragments) across ~2.5ms total to avoid Wi-Fi RX burst drops
    const bool micro_pace = (total > 12);
    constexpr uint64_t kTotalBurstBudgetUs = 2500;
    const uint64_t t_start = micro_pace ? qpc_now_us() : 0;

    for (size_t i = 0; i < total; ++i) {
        const auto& pkt = packets[i];
        const int sent = sendto(
            sock_.get(),
            reinterpret_cast<const char*>(pkt.data()),
            static_cast<int>(pkt.size()),
            0,
            reinterpret_cast<const sockaddr*>(&dest_),
            sizeof(dest_));
        if (sent == SOCKET_ERROR) {
            return false;
        }

        if (micro_pace && ((i + 1) % 6 == 0) && (i + 1 < total)) {
            const uint64_t target = t_start + (kTotalBurstBudgetUs * (i + 1)) / total;
            pace_until_us(target);
        }
    }
    return true;
}

} // namespace nashdesk::host
