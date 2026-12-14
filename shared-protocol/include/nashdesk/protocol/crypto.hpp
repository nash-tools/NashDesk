#pragma once

#include "nashdesk/protocol/wire_types.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace nashdesk::protocol::crypto {

struct X25519KeyPair {
    std::array<uint8_t, kKeyBytes> public_key{};
    std::array<uint8_t, kKeyBytes> private_key{};

    static std::optional<X25519KeyPair> generate();
    std::optional<std::array<uint8_t, kKeyBytes>> compute_shared_secret(
        std::span<const uint8_t, kKeyBytes> peer_public_key) const;
};

struct SessionKeys {
    std::array<uint8_t, kKeyBytes> client_to_host{};
    std::array<uint8_t, kKeyBytes> host_to_client{};
};

bool fill_random(std::span<uint8_t> out);

std::array<uint8_t, kKeyBytes> derive_pin_psk(
    std::string_view pin_digits,
    std::span<const uint8_t, kNonceBytes> client_nonce,
    std::span<const uint8_t, kNonceBytes> host_nonce);

std::array<uint8_t, kKeyBytes> derive_auto_psk(
    std::span<const uint8_t, kNonceBytes> client_nonce,
    std::span<const uint8_t, kNonceBytes> host_nonce);

std::optional<SessionKeys> derive_session_keys(
    std::span<const uint8_t, kKeyBytes> shared_secret,
    std::span<const uint8_t, kKeyBytes> auth_psk,
    std::span<const uint8_t, kNonceBytes> client_nonce,
    std::span<const uint8_t, kNonceBytes> host_nonce);

std::optional<std::array<uint8_t, kKeyBytes>> compute_auth_proof(
    std::span<const uint8_t, kKeyBytes> auth_psk,
    std::string_view role_label,
    std::span<const uint8_t, kKeyBytes> client_pub,
    std::span<const uint8_t, kKeyBytes> host_pub,
    std::span<const uint8_t, kNonceBytes> client_nonce,
    std::span<const uint8_t, kNonceBytes> host_nonce);

bool constant_time_equal(std::span<const uint8_t> a, std::span<const uint8_t> b);

// ChaCha20-Poly1305 encrypted TCP frame envelope:
// [4B little-endian frame_len][8B seq_nonce][ciphertext...][16B Poly1305 tag]
class AeadChannel {
public:
    AeadChannel(
        std::span<const uint8_t, kKeyBytes> tx_key,
        std::span<const uint8_t, kKeyBytes> rx_key);

    // Returns complete TCP wire frame including 4-byte length prefix
    std::optional<std::vector<uint8_t>> seal_frame(std::span<const uint8_t> plaintext);

    // Accepts body AFTER 4-byte length prefix ([8B seq_nonce][ciphertext][16B tag])
    std::optional<std::vector<uint8_t>> open_frame_body(std::span<const uint8_t> frame_body);

    uint64_t next_tx_seq() const noexcept { return tx_seq_; }
    uint64_t expected_rx_seq() const noexcept { return rx_min_seq_; }

private:
    std::array<uint8_t, kKeyBytes> tx_key_{};
    std::array<uint8_t, kKeyBytes> rx_key_{};
    uint64_t tx_seq_ = 1;
    uint64_t rx_min_seq_ = 1;
};

} // namespace nashdesk::protocol::crypto
