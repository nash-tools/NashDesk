#include "pairing_store.hpp"

#include "nashdesk/protocol/crypto.hpp"

#include <shlobj.h>
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <fstream>

namespace nashdesk::host {

namespace {

constexpr uint32_t kStoreMagic = 0x4450444Eu; // "NDPD"
constexpr uint32_t kStoreVersion = 1;

std::filesystem::path get_store_path() {
    PWSTR local_app_data = nullptr;
    std::filesystem::path base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local_app_data)) && local_app_data) {
        base = local_app_data;
        CoTaskMemFree(local_app_data);
    } else {
        base = std::filesystem::temp_directory_path();
    }
    return base / L"NashDesk" / L"paired_devices.bin";
}

} // namespace

PairingStore::PairingStore() : store_path_(get_store_path()) {
    std::lock_guard<std::mutex> lock(mu_);
    active_pin_ = generate_pin_digits();
    load_locked();
}

std::string PairingStore::generate_pin_digits() {
    std::array<uint8_t, 4> rnd{};
    nashdesk::protocol::crypto::fill_random(rnd);
    const uint32_t v = nashdesk::protocol::read_u32_le(rnd.data()) % 1'000'000u;
    char buf[8]{};
    std::snprintf(buf, sizeof(buf), "%06u", v);
    return std::string(buf);
}

std::string PairingStore::current_pin() const {
    std::lock_guard<std::mutex> lock(mu_);
    return active_pin_;
}

std::string PairingStore::rotate_pin() {
    std::lock_guard<std::mutex> lock(mu_);
    active_pin_ = generate_pin_digits();
    return active_pin_;
}

std::optional<PairedDeviceRecord> PairingStore::find_by_token(
    std::span<const uint8_t, nashdesk::protocol::kTokenIdBytes> token_id) const {
    std::lock_guard<std::mutex> lock(mu_);
    for (const auto& r : records_) {
        if (nashdesk::protocol::crypto::constant_time_equal(r.token_id, token_id)) {
            return r;
        }
    }
    return std::nullopt;
}

PairedDeviceRecord PairingStore::issue_and_save(std::string_view device_name) {
    std::lock_guard<std::mutex> lock(mu_);
    PairedDeviceRecord rec{};
    nashdesk::protocol::crypto::fill_random(rec.token_id);
    nashdesk::protocol::crypto::fill_random(rec.token_secret);
    rec.device_name = std::string(device_name.substr(0, nashdesk::protocol::kMaxDeviceNameBytes - 1));

    records_.push_back(rec);
    save_locked();
    active_pin_ = generate_pin_digits();
    return rec;
}

void PairingStore::clear_all() {
    std::lock_guard<std::mutex> lock(mu_);
    records_.clear();
    std::error_code ec;
    std::filesystem::remove(store_path_, ec);
    active_pin_ = generate_pin_digits();
}

size_t PairingStore::count() const {
    std::lock_guard<std::mutex> lock(mu_);
    return records_.size();
}

void PairingStore::load_locked() {
    records_.clear();
    std::ifstream ifs(store_path_, std::ios::binary);
    if (!ifs.is_open()) {
        return;
    }

    uint32_t magic = 0;
    uint32_t ver = 0;
    uint32_t cnt = 0;
    ifs.read(reinterpret_cast<char*>(&magic), sizeof(magic));
    ifs.read(reinterpret_cast<char*>(&ver), sizeof(ver));
    ifs.read(reinterpret_cast<char*>(&cnt), sizeof(cnt));
    if (!ifs || magic != kStoreMagic || ver != kStoreVersion || cnt > 128) {
        return;
    }

    for (uint32_t i = 0; i < cnt; ++i) {
        PairedDeviceRecord rec{};
        char name_buf[nashdesk::protocol::kMaxDeviceNameBytes]{};
        ifs.read(reinterpret_cast<char*>(rec.token_id.data()), rec.token_id.size());
        ifs.read(reinterpret_cast<char*>(rec.token_secret.data()), rec.token_secret.size());
        ifs.read(name_buf, sizeof(name_buf));
        if (!ifs) {
            break;
        }
        name_buf[sizeof(name_buf) - 1] = '\0';
        rec.device_name = name_buf;
        records_.push_back(std::move(rec));
    }
}

void PairingStore::save_locked() const {
    std::error_code ec;
    std::filesystem::create_directories(store_path_.parent_path(), ec);
    std::ofstream ofs(store_path_, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        return;
    }
    const uint32_t cnt = static_cast<uint32_t>(records_.size());
    ofs.write(reinterpret_cast<const char*>(&kStoreMagic), sizeof(kStoreMagic));
    ofs.write(reinterpret_cast<const char*>(&kStoreVersion), sizeof(kStoreVersion));
    ofs.write(reinterpret_cast<const char*>(&cnt), sizeof(cnt));
    for (const auto& rec : records_) {
        char name_buf[nashdesk::protocol::kMaxDeviceNameBytes]{};
        const size_t copy_len = (std::min)(rec.device_name.size(), sizeof(name_buf) - 1);
        std::memcpy(name_buf, rec.device_name.data(), copy_len);
        ofs.write(reinterpret_cast<const char*>(rec.token_id.data()), rec.token_id.size());
        ofs.write(reinterpret_cast<const char*>(rec.token_secret.data()), rec.token_secret.size());
        ofs.write(name_buf, sizeof(name_buf));
    }
}

} // namespace nashdesk::host
