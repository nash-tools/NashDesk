#include "mdns_advertiser.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windns.h>
#include <windows.h>

#include <array>
#include <cstring>
#include <memory>

namespace nashdesk::host {

namespace {

void WINAPI on_dns_register_complete(DWORD status, PVOID, PDNS_SERVICE_INSTANCE instance) {
    (void)status;
    if (instance) {
        DnsServiceFreeInstance(instance);
    }
}

void WINAPI on_dns_deregister_complete(DWORD status, PVOID, PDNS_SERVICE_INSTANCE instance) {
    (void)status;
    if (instance) {
        DnsServiceFreeInstance(instance);
    }
}

} // namespace

struct MdnsAdvertiser::Impl {
    DNS_SERVICE_CANCEL cancel_handle{};
    std::wstring inst_name;
    std::wstring host_local;
    uint16_t port = 0;
};

bool MdnsAdvertiser::start(uint16_t control_port, std::string& log_out) {
    stop();

    wchar_t comp_name[MAX_COMPUTERNAME_LENGTH + 1]{};
    DWORD comp_len = static_cast<DWORD>(std::size(comp_name));
    if (!GetComputerNameW(comp_name, &comp_len)) {
        wcscpy_s(comp_name, L"NashDeskHost");
    }

    auto impl = std::make_unique<Impl>();
    impl->inst_name = std::wstring(comp_name) + L"._nashdesk._tcp.local";
    impl->host_local = std::wstring(comp_name) + L".local";
    impl->port = control_port;

    PCWSTR key_arr[1] = {L"proto"};
    PCWSTR val_arr[1] = {L"nashdesk-v1"};

    PDNS_SERVICE_INSTANCE inst = DnsServiceConstructInstance(
        impl->inst_name.c_str(),
        impl->host_local.c_str(),
        nullptr,
        nullptr,
        control_port,
        0,
        0,
        1,
        key_arr,
        val_arr);

    if (!inst) {
        log_out = "DnsServiceConstructInstance failed.";
        return false;
    }

    DNS_SERVICE_REGISTER_REQUEST req{};
    req.Version = DNS_QUERY_REQUEST_VERSION1;
    req.InterfaceIndex = 0;
    req.pServiceInstance = inst;
    req.pRegisterCompletionCallback = on_dns_register_complete;
    req.pQueryContext = nullptr;
    req.unicastEnabled = FALSE;

    const DWORD rc = DnsServiceRegister(&req, &impl->cancel_handle);
    if (rc != DNS_REQUEST_PENDING && rc != ERROR_SUCCESS) {
        DnsServiceFreeInstance(inst);
        log_out = "DnsServiceRegister failed (" + std::to_string(rc) + ").";
        return false;
    }

    impl_ = impl.release();
    active_ = true;
    port_ = control_port;
    log_out = "Registered mDNS _nashdesk._tcp.local on port " + std::to_string(control_port);
    return true;
}

void MdnsAdvertiser::stop() {
    if (!active_ || !impl_) {
        delete impl_;
        impl_ = nullptr;
        active_ = false;
        return;
    }

    PDNS_SERVICE_INSTANCE inst = DnsServiceConstructInstance(
        impl_->inst_name.c_str(),
        impl_->host_local.c_str(),
        nullptr,
        nullptr,
        impl_->port,
        0,
        0,
        0,
        nullptr,
        nullptr);

    if (inst) {
        DNS_SERVICE_REGISTER_REQUEST req{};
        req.Version = DNS_QUERY_REQUEST_VERSION1;
        req.InterfaceIndex = 0;
        req.pServiceInstance = inst;
        req.pRegisterCompletionCallback = on_dns_deregister_complete;
        const DWORD rc = DnsServiceDeRegister(&req, nullptr);
        if (rc != DNS_REQUEST_PENDING && rc != ERROR_SUCCESS) {
            DnsServiceFreeInstance(inst);
        }
    }

    delete impl_;
    impl_ = nullptr;
    active_ = false;
}

std::vector<std::string> MdnsAdvertiser::get_local_ipv4_addresses() {
    std::vector<std::string> addrs;
    ULONG buf_len = 16 * 1024;
    std::vector<uint8_t> buf(buf_len);
    auto* aa = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data());

    const ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    ULONG rc = GetAdaptersAddresses(AF_INET, flags, nullptr, aa, &buf_len);
    if (rc == ERROR_BUFFER_OVERFLOW) {
        buf.resize(buf_len);
        aa = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data());
        rc = GetAdaptersAddresses(AF_INET, flags, nullptr, aa, &buf_len);
    }
    if (rc != NO_ERROR) {
        return addrs;
    }

    for (auto* cur = aa; cur != nullptr; cur = cur->Next) {
        if (cur->OperStatus != IfOperStatusUp || cur->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
            continue;
        }
        for (auto* ua = cur->FirstUnicastAddress; ua != nullptr; ua = ua->Next) {
            if (!ua->Address.lpSockaddr || ua->Address.lpSockaddr->sa_family != AF_INET) {
                continue;
            }
            auto* sin = reinterpret_cast<const sockaddr_in*>(ua->Address.lpSockaddr);
            char ip[INET_ADDRSTRLEN]{};
            if (inet_ntop(AF_INET, &sin->sin_addr, ip, sizeof(ip))) {
                std::string s(ip);
                if (s.rfind("169.254.", 0) == 0) {
                    continue; // Skip link-local APIPA
                }
                // Put Wi-Fi addresses at front
                if (cur->IfType == IF_TYPE_IEEE80211) {
                    addrs.insert(addrs.begin(), std::move(s));
                } else {
                    addrs.push_back(std::move(s));
                }
            }
        }
    }
    return addrs;
}

} // namespace nashdesk::host
