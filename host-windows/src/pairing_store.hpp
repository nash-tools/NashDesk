#pragma once

#include "nashdesk/protocol/wire_types.hpp"

#include <array>
#include <filesystem>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace nashdesk::host {

struct PairedDeviceRecord {
    std::array<uint8_t, nashdesk::protocol::kTokenIdBytes> token_id{};
    std::array<uint8_t, nashdesk::protocol::kKeyBytes> token_secret{};
    std::string device_name;
};

class PairingStore {
public:
    PairingStore();

    std::string current_pin() const;
    std::string rotate_pin();

    std::optional<PairedDeviceRecord> find_by_token(
        std::span<const uint8_t, nashdesk::protocol::kTokenIdBytes> token_id) const;

    PairedDeviceRecord issue_and_save(std::string_view device_name);
    void clear_all();
    size_t count() const;

private:
    void load_locked();
    void save_locked() const;
    static std::string generate_pin_digits();

    mutable std::mutex mu_;
    std::filesystem::path store_path_;
    std::string active_pin_;
    std::vector<PairedDeviceRecord> records_;
};

} // namespace nashdesk::host
