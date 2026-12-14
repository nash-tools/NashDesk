#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace nashdesk::host {

class MdnsAdvertiser {
public:
    MdnsAdvertiser() = default;
    ~MdnsAdvertiser() { stop(); }

    MdnsAdvertiser(const MdnsAdvertiser&) = delete;
    MdnsAdvertiser& operator=(const MdnsAdvertiser&) = delete;

    bool start(uint16_t control_port, std::string& log_out);
    void stop();

    static std::vector<std::string> get_local_ipv4_addresses();

private:
    struct Impl;
    Impl* impl_ = nullptr; // Owned via unique_ptr internally or simple pimpl
    bool active_ = false;
    std::wstring instance_name_;
    std::wstring host_name_;
    uint16_t port_ = 0;
};

} // namespace nashdesk::host
