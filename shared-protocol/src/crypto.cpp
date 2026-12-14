#include "nashdesk/protocol/crypto.hpp"

#include <mbedtls/chachapoly.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/ecdh.h>
#include <mbedtls/ecp.h>
#include <mbedtls/entropy.h>
#include <mbedtls/hkdf.h>
#include <mbedtls/md.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/sha256.h>

#include <cstring>
#include <mutex>

namespace nashdesk::protocol::crypto {

namespace {

class DrbgEngine {
public:
    static DrbgEngine& instance() {
        static DrbgEngine eng;
        return eng;
    }

    bool random(std::span<uint8_t> out) {
        std::lock_guard<std::mutex> lock(mu_);
        if (!ok_) {
            return false;
        }
        return mbedtls_ctr_drbg_random(&ctr_drbg_, out.data(), out.size()) == 0;
    }

    static int callback(void* ctx, unsigned char* output, size_t len) {
        auto* self = static_cast<DrbgEngine*>(ctx);
        std::lock_guard<std::mutex> lock(self->mu_);
        if (!self->ok_) {
            return MBEDTLS_ERR_CTR_DRBG_ENTROPY_SOURCE_FAILED;
        }
        return mbedtls_ctr_drbg_random(&self->ctr_drbg_, output, len);
    }

    DrbgEngine(const DrbgEngine&) = delete;
    DrbgEngine& operator=(const DrbgEngine&) = delete;

private:
    DrbgEngine() {
        mbedtls_entropy_init(&entropy_);
        mbedtls_ctr_drbg_init(&ctr_drbg_);
        const char pers[] = "NashDesk-v1-DRBG";
        ok_ = (mbedtls_ctr_drbg_seed(
                   &ctr_drbg_,
                   mbedtls_entropy_func,
                   &entropy_,
                   reinterpret_cast<const unsigned char*>(pers),
                   sizeof(pers) - 1) == 0);
    }

    ~DrbgEngine() {
        mbedtls_ctr_drbg_free(&ctr_drbg_);
        mbedtls_entropy_free(&entropy_);
    }

    std::mutex mu_;
    mbedtls_entropy_context entropy_{};
    mbedtls_ctr_drbg_context ctr_drbg_{};
    bool ok_ = false;
};

struct EcpGroupGuard {
    mbedtls_ecp_group grp{};
    EcpGroupGuard() { mbedtls_ecp_group_init(&grp); }
    ~EcpGroupGuard() { mbedtls_ecp_group_free(&grp); }
};

struct EcpPointGuard {
    mbedtls_ecp_point pt{};
    EcpPointGuard() { mbedtls_ecp_point_init(&pt); }
    ~EcpPointGuard() { mbedtls_ecp_point_free(&pt); }
};

struct MpiGuard {
    mbedtls_mpi mpi{};
    MpiGuard() { mbedtls_mpi_init(&mpi); }
    ~MpiGuard() { mbedtls_mpi_free(&mpi); }
};

} // namespace

bool fill_random(std::span<uint8_t> out) {
    if (out.empty()) {
        return true;
    }
    return DrbgEngine::instance().random(out);
}

std::optional<X25519KeyPair> X25519KeyPair::generate() {
    EcpGroupGuard g;
    MpiGuard d;
    EcpPointGuard Q;

    if (mbedtls_ecp_group_load(&g.grp, MBEDTLS_ECP_DP_CURVE25519) != 0) {
        return std::nullopt;
    }
    if (mbedtls_ecdh_gen_public(&g.grp, &d.mpi, &Q.pt, &DrbgEngine::callback, &DrbgEngine::instance()) != 0) {
        return std::nullopt;
    }

    X25519KeyPair kp{};
    if (mbedtls_mpi_write_binary_le(&d.mpi, kp.private_key.data(), kp.private_key.size()) != 0) {
        return std::nullopt;
    }
    size_t olen = 0;
    if (mbedtls_ecp_point_write_binary(
            &g.grp, &Q.pt, MBEDTLS_ECP_PF_UNCOMPRESSED, &olen, kp.public_key.data(), kp.public_key.size()) != 0 ||
        olen != kp.public_key.size()) {
        return std::nullopt;
    }
    return kp;
}

std::optional<std::array<uint8_t, kKeyBytes>> X25519KeyPair::compute_shared_secret(
    std::span<const uint8_t, kKeyBytes> peer_public_key) const {
    EcpGroupGuard g;
    MpiGuard d;
    EcpPointGuard Q_peer;
    MpiGuard z;

    if (mbedtls_ecp_group_load(&g.grp, MBEDTLS_ECP_DP_CURVE25519) != 0) {
        return std::nullopt;
    }
    if (mbedtls_mpi_read_binary_le(&d.mpi, private_key.data(), private_key.size()) != 0) {
        return std::nullopt;
    }
    if (mbedtls_ecp_point_read_binary(&g.grp, &Q_peer.pt, peer_public_key.data(), peer_public_key.size()) != 0) {
        return std::nullopt;
    }

    if (mbedtls_ecdh_compute_shared(
            &g.grp,
            &z.mpi,
            &Q_peer.pt,
            &d.mpi,
            &DrbgEngine::callback,
            &DrbgEngine::instance()) != 0) {
        return std::nullopt;
    }

    std::array<uint8_t, kKeyBytes> secret{};
    if (mbedtls_mpi_write_binary_le(&z.mpi, secret.data(), secret.size()) != 0) {
        return std::nullopt;
    }

    // Reject all-zero low-order shared secret
    uint8_t acc = 0;
    for (uint8_t b : secret) {
        acc |= b;
    }
    if (acc == 0) {
        return std::nullopt;
    }
    return secret;
}

std::array<uint8_t, kKeyBytes> derive_pin_psk(
    std::string_view pin_digits,
    std::span<const uint8_t, kNonceBytes> client_nonce,
    std::span<const uint8_t, kNonceBytes> host_nonce) {
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, 0);
    const char domain[] = "NashDesk-v1-PIN";
    mbedtls_sha256_update(&ctx, reinterpret_cast<const unsigned char*>(domain), sizeof(domain) - 1);
    mbedtls_sha256_update(&ctx, reinterpret_cast<const unsigned char*>(pin_digits.data()), pin_digits.size());
    mbedtls_sha256_update(&ctx, client_nonce.data(), client_nonce.size());
    mbedtls_sha256_update(&ctx, host_nonce.data(), host_nonce.size());

    std::array<uint8_t, kKeyBytes> out{};
    mbedtls_sha256_finish(&ctx, out.data());
    mbedtls_sha256_free(&ctx);
    return out;
}

std::array<uint8_t, kKeyBytes> derive_auto_psk(
    std::span<const uint8_t, kNonceBytes> client_nonce,
    std::span<const uint8_t, kNonceBytes> host_nonce) {
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, 0);
    const char domain[] = "NashDesk-v1-LAN-Auto";
    mbedtls_sha256_update(&ctx, reinterpret_cast<const unsigned char*>(domain), sizeof(domain) - 1);
    mbedtls_sha256_update(&ctx, client_nonce.data(), client_nonce.size());
    mbedtls_sha256_update(&ctx, host_nonce.data(), host_nonce.size());

    std::array<uint8_t, kKeyBytes> out{};
    mbedtls_sha256_finish(&ctx, out.data());
    mbedtls_sha256_free(&ctx);
    return out;
}

std::optional<SessionKeys> derive_session_keys(
    std::span<const uint8_t, kKeyBytes> shared_secret,
    std::span<const uint8_t, kKeyBytes> auth_psk,
    std::span<const uint8_t, kNonceBytes> client_nonce,
    std::span<const uint8_t, kNonceBytes> host_nonce) {
    const mbedtls_md_info_t* md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (!md) {
        return std::nullopt;
    }

    std::array<uint8_t, kNonceBytes * 2> salt{};
    std::memcpy(salt.data(), client_nonce.data(), kNonceBytes);
    std::memcpy(salt.data() + kNonceBytes, host_nonce.data(), kNonceBytes);

    std::array<uint8_t, kKeyBytes * 2> ikm{};
    std::memcpy(ikm.data(), shared_secret.data(), kKeyBytes);
    std::memcpy(ikm.data() + kKeyBytes, auth_psk.data(), kKeyBytes);

    const char info[] = "NashDesk-v1-SessionKeys";
    std::array<uint8_t, kKeyBytes * 2> okm{};

    const int rc = mbedtls_hkdf(
        md,
        salt.data(),
        salt.size(),
        ikm.data(),
        ikm.size(),
        reinterpret_cast<const unsigned char*>(info),
        sizeof(info) - 1,
        okm.data(),
        okm.size());

    mbedtls_platform_zeroize(ikm.data(), ikm.size());
    if (rc != 0) {
        mbedtls_platform_zeroize(okm.data(), okm.size());
        return std::nullopt;
    }

    SessionKeys keys{};
    std::memcpy(keys.client_to_host.data(), okm.data(), kKeyBytes);
    std::memcpy(keys.host_to_client.data(), okm.data() + kKeyBytes, kKeyBytes);
    mbedtls_platform_zeroize(okm.data(), okm.size());
    return keys;
}

std::optional<std::array<uint8_t, kKeyBytes>> compute_auth_proof(
    std::span<const uint8_t, kKeyBytes> auth_psk,
    std::string_view role_label,
    std::span<const uint8_t, kKeyBytes> client_pub,
    std::span<const uint8_t, kKeyBytes> host_pub,
    std::span<const uint8_t, kNonceBytes> client_nonce,
    std::span<const uint8_t, kNonceBytes> host_nonce) {
    const mbedtls_md_info_t* md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (!md) {
        return std::nullopt;
    }

    mbedtls_md_context_t ctx;
    mbedtls_md_init(&ctx);
    if (mbedtls_md_setup(&ctx, md, 1) != 0) {
        mbedtls_md_free(&ctx);
        return std::nullopt;
    }

    std::array<uint8_t, kKeyBytes> proof{};
    bool ok = (mbedtls_md_hmac_starts(&ctx, auth_psk.data(), auth_psk.size()) == 0) &&
              (mbedtls_md_hmac_update(&ctx, reinterpret_cast<const unsigned char*>(role_label.data()), role_label.size()) == 0) &&
              (mbedtls_md_hmac_update(&ctx, client_pub.data(), client_pub.size()) == 0) &&
              (mbedtls_md_hmac_update(&ctx, host_pub.data(), host_pub.size()) == 0) &&
              (mbedtls_md_hmac_update(&ctx, client_nonce.data(), client_nonce.size()) == 0) &&
              (mbedtls_md_hmac_update(&ctx, host_nonce.data(), host_nonce.size()) == 0) &&
              (mbedtls_md_hmac_finish(&ctx, proof.data()) == 0);

    mbedtls_md_free(&ctx);
    if (!ok) {
        return std::nullopt;
    }
    return proof;
}

bool constant_time_equal(std::span<const uint8_t> a, std::span<const uint8_t> b) {
    if (a.size() != b.size()) {
        return false;
    }
    uint8_t diff = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        diff |= static_cast<uint8_t>(a[i] ^ b[i]);
    }
    return diff == 0;
}

AeadChannel::AeadChannel(
    std::span<const uint8_t, kKeyBytes> tx_key,
    std::span<const uint8_t, kKeyBytes> rx_key) {
    std::memcpy(tx_key_.data(), tx_key.data(), kKeyBytes);
    std::memcpy(rx_key_.data(), rx_key.data(), kKeyBytes);
}

std::optional<std::vector<uint8_t>> AeadChannel::seal_frame(std::span<const uint8_t> plaintext) {
    const uint64_t seq = tx_seq_++;
    std::array<uint8_t, 12> nonce{};
    write_u64_le(nonce.data(), seq);

    std::array<uint8_t, 8> aad{};
    write_u64_le(aad.data(), seq);

    const uint32_t body_len = static_cast<uint32_t>(8 + plaintext.size() + kAeadTagBytes);
    std::vector<uint8_t> frame(4 + body_len);
    write_u32_le(frame.data(), body_len);
    write_u64_le(frame.data() + 4, seq);

    mbedtls_chachapoly_context ctx;
    mbedtls_chachapoly_init(&ctx);
    bool ok = (mbedtls_chachapoly_setkey(&ctx, tx_key_.data()) == 0) &&
              (mbedtls_chachapoly_encrypt_and_tag(
                   &ctx,
                   plaintext.size(),
                   nonce.data(),
                   aad.data(),
                   aad.size(),
                   plaintext.data(),
                   frame.data() + 12,
                   frame.data() + 12 + plaintext.size()) == 0);
    mbedtls_chachapoly_free(&ctx);

    if (!ok) {
        return std::nullopt;
    }
    return frame;
}

std::optional<std::vector<uint8_t>> AeadChannel::open_frame_body(std::span<const uint8_t> frame_body) {
    if (frame_body.size() < 8 + kAeadTagBytes) {
        return std::nullopt;
    }

    const uint64_t seq = read_u64_le(frame_body.data());
    if (seq < rx_min_seq_) {
        return std::nullopt; // Replay or out-of-order rejection on ordered TCP stream
    }

    const size_t cipher_len = frame_body.size() - 8 - kAeadTagBytes;
    const uint8_t* cipher = frame_body.data() + 8;
    const uint8_t* tag = frame_body.data() + 8 + cipher_len;

    std::array<uint8_t, 12> nonce{};
    write_u64_le(nonce.data(), seq);

    std::array<uint8_t, 8> aad{};
    write_u64_le(aad.data(), seq);

    std::vector<uint8_t> plain(cipher_len);
    mbedtls_chachapoly_context ctx;
    mbedtls_chachapoly_init(&ctx);
    bool ok = (mbedtls_chachapoly_setkey(&ctx, rx_key_.data()) == 0) &&
              (mbedtls_chachapoly_auth_decrypt(
                   &ctx,
                   cipher_len,
                   nonce.data(),
                   aad.data(),
                   aad.size(),
                   tag,
                   cipher,
                   plain.data()) == 0);
    mbedtls_chachapoly_free(&ctx);

    if (!ok) {
        return std::nullopt;
    }

    rx_min_seq_ = seq + 1;
    return plain;
}

} // namespace nashdesk::protocol::crypto
