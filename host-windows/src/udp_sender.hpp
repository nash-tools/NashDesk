#pragma once

#include "win_raii.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace nashdesk::host {

class UdpSender {
public:
    UdpSender() = default;
    ~UdpSender() { shutdown(); }

    UdpSender(const UdpSender&) = delete;
    UdpSender& operator=(const UdpSender&) = delete;

    bool initialize(uint16_t local_port, std::string& error_out);
    void shutdown();

    void set_destination(const sockaddr_in& peer_addr) noexcept;
    void clear_destination() noexcept { has_dest_ = false; }

    // Sends MTU-safe packets; micro-paces bursts (>16 packets) across ~1.5ms to prevent RX buffer overflow.
    bool send_packets(const std::vector<std::vector<uint8_t>>& packets);

    uint16_t local_port() const noexcept { return local_port_; }

private:
    UniqueSocket sock_;
    sockaddr_in dest_{};
    bool has_dest_ = false;
    uint16_t local_port_ = 0;
};

} // namespace nashdesk::host
