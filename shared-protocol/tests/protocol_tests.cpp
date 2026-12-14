#include "nashdesk/protocol/crypto.hpp"
#include "nashdesk/protocol/udp_transport.hpp"
#include "nashdesk/protocol/wire_types.hpp"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <numeric>
#include <vector>

#define TEST_CHECK(cond)                                                              \
    do {                                                                              \
        if (!(cond)) {                                                                \
            std::cerr << "TEST_CHECK failed at line " << __LINE__ << ": " #cond "\n"; \
            std::abort();                                                             \
        }                                                                             \
    } while (false)

using namespace nashdesk::protocol;
using namespace nashdesk::protocol::crypto;

namespace {

void test_wire_serialization() {
    TouchContact c[2]{};
    c[0] = TouchContact{1, static_cast<uint8_t>(TouchAction::Down), {}, 0.25f, 0.75f, 512, 0};
    c[1] = TouchContact{2, static_cast<uint8_t>(TouchAction::Move), {}, 0.90f, 0.10f, 1024, 0};
    const auto touch_msg = encode_touch_batch(c);
    TEST_CHECK(touch_msg[0] == static_cast<uint8_t>(ControlMsgType::TouchBatch));
    const auto decoded_touch = decode_touch_batch(std::span<const uint8_t>(touch_msg).subspan(1));
    TEST_CHECK(decoded_touch.size() == 2);
    TEST_CHECK(decoded_touch[0].pointer_id == 1);
    TEST_CHECK(decoded_touch[1].pressure == 1024);

    KeyEventHeader kh{};
    kh.event_type = static_cast<uint8_t>(KeyEventType::UnicodeText);
    kh.modifiers = kModCtrl | kModShift;
    kh.vk_code = 0x43; // 'C'
    const std::string text = "NashDesk 2712x1220";
    const auto key_msg = encode_key_event(kh, text);
    TEST_CHECK(key_msg[0] == static_cast<uint8_t>(ControlMsgType::KeyEvent));
    const auto decoded_key = decode_key_event(std::span<const uint8_t>(key_msg).subspan(1));
    TEST_CHECK(decoded_key.has_value());
    TEST_CHECK(decoded_key->header.modifiers == (kModCtrl | kModShift));
    TEST_CHECK(decoded_key->utf8_text == text);

    const std::vector<uint8_t> png_stub = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    const auto clip_msg = encode_clipboard_sync(ClipboardFormat::PngImage, png_stub);
    TEST_CHECK(clip_msg[0] == static_cast<uint8_t>(ControlMsgType::ClipboardSync));
    const auto decoded_clip = decode_clipboard_sync(std::span<const uint8_t>(clip_msg).subspan(1));
    TEST_CHECK(decoded_clip.has_value());
    TEST_CHECK(decoded_clip->format == ClipboardFormat::PngImage);
    TEST_CHECK(decoded_clip->data == png_stub);

    MouseInputPayload mi{-12, 34, 120, 0, kMouseLeftDown, 0, 0};
    const auto mi_bytes = serialize_pod(mi);
    const auto mi_dec = deserialize_pod<MouseInputPayload>(mi_bytes);
    TEST_CHECK(mi_dec.has_value());
    TEST_CHECK(mi_dec->dx == -12 && mi_dec->dy == 34 && mi_dec->wheel_delta == 120);
    TEST_CHECK(mi_dec->button_flags == kMouseLeftDown);

    SetOrientationPayload so{1220, 2712, 120, 0};
    const auto so_dec = deserialize_pod<SetOrientationPayload>(serialize_pod(so));
    TEST_CHECK(so_dec.has_value() && so_dec->width == 1220 && so_dec->height == 2712);

    std::cout << "[PASS] test_wire_serialization\n";
}

void test_pin_pairing_and_aead_roundtrip() {
    auto client_kp = X25519KeyPair::generate();
    auto host_kp = X25519KeyPair::generate();
    TEST_CHECK(client_kp.has_value() && host_kp.has_value());

    std::array<uint8_t, kNonceBytes> c_nonce{};
    std::array<uint8_t, kNonceBytes> h_nonce{};
    TEST_CHECK(fill_random(c_nonce));
    TEST_CHECK(fill_random(h_nonce));

    const auto c_shared = client_kp->compute_shared_secret(host_kp->public_key);
    const auto h_shared = host_kp->compute_shared_secret(client_kp->public_key);
    TEST_CHECK(c_shared.has_value() && h_shared.has_value());
    TEST_CHECK(*c_shared == *h_shared);

    const auto c_psk = derive_pin_psk("482913", c_nonce, h_nonce);
    const auto h_psk = derive_pin_psk("482913", c_nonce, h_nonce);
    const auto wrong_psk = derive_pin_psk("000000", c_nonce, h_nonce);
    TEST_CHECK(c_psk == h_psk);
    TEST_CHECK(c_psk != wrong_psk);

    const auto c_keys = derive_session_keys(*c_shared, c_psk, c_nonce, h_nonce);
    const auto h_keys = derive_session_keys(*h_shared, h_psk, c_nonce, h_nonce);
    TEST_CHECK(c_keys.has_value() && h_keys.has_value());
    TEST_CHECK(c_keys->client_to_host == h_keys->client_to_host);
    TEST_CHECK(c_keys->host_to_client == h_keys->host_to_client);

    const auto c_proof = compute_auth_proof(
        c_psk, "C2H", client_kp->public_key, host_kp->public_key, c_nonce, h_nonce);
    const auto h_verify = compute_auth_proof(
        h_psk, "C2H", client_kp->public_key, host_kp->public_key, c_nonce, h_nonce);
    const auto wrong_verify = compute_auth_proof(
        wrong_psk, "C2H", client_kp->public_key, host_kp->public_key, c_nonce, h_nonce);
    TEST_CHECK(c_proof.has_value() && h_verify.has_value() && wrong_verify.has_value());
    TEST_CHECK(constant_time_equal(*c_proof, *h_verify));
    TEST_CHECK(!constant_time_equal(*c_proof, *wrong_verify));

    // AEAD bidirectional encrypted TCP framing + tamper/replay rejection
    AeadChannel client_ch(c_keys->client_to_host, c_keys->host_to_client);
    AeadChannel host_ch(h_keys->host_to_client, h_keys->client_to_host);

    SetBitratePayload br{60'000'000};
    const auto msg = encode_control_message(ControlMsgType::SetBitrate, serialize_pod(br));
    const auto wired = client_ch.seal_frame(msg);
    TEST_CHECK(wired.has_value());
    const uint32_t frame_len = read_u32_le(wired->data());
    TEST_CHECK(frame_len + 4 == wired->size());

    const auto opened = host_ch.open_frame_body(std::span<const uint8_t>(*wired).subspan(4));
    TEST_CHECK(opened.has_value());
    TEST_CHECK(*opened == msg);

    // Replay must fail
    const auto replay = host_ch.open_frame_body(std::span<const uint8_t>(*wired).subspan(4));
    TEST_CHECK(!replay.has_value());

    // Tamper must fail
    auto tampered = *wired;
    tampered[tampered.size() - 1] ^= 0x55u;
    const auto opened2 = host_ch.open_frame_body(std::span<const uint8_t>(tampered).subspan(4));
    TEST_CHECK(!opened2.has_value());

    const auto auto_psk_c = derive_auto_psk(c_nonce, h_nonce);
    const auto auto_psk_h = derive_auto_psk(c_nonce, h_nonce);
    TEST_CHECK(auto_psk_c == auto_psk_h);
    TEST_CHECK(auto_psk_c != c_psk);

    std::cout << "[PASS] test_pin_pairing_and_aead_roundtrip\n";
}

void test_udp_fragment_reassembly_and_pli() {
    constexpr uint32_t kSessionId = 0x12345678u;
    UdpFragmenter frag(kSessionId);
    UdpReassembler reasm(kSessionId, 10'000);

    // Large IDR keyframe (~160 KB -> >120 fragments, verifying MTU cap <= 1360 B)
    std::vector<uint8_t> idr_payload(160 * 1024);
    for (size_t i = 0; i < idr_payload.size(); ++i) {
        idr_payload[i] = static_cast<uint8_t>((i * 31u + 7u) & 0xFFu);
    }

    auto packets = frag.fragment_frame(
        1,
        1000,
        CodecId::HEVC_8BIT,
        kUdpFlagKeyFrame | kUdpFlagFullRangeBt709,
        idr_payload
    );
    TEST_CHECK(packets.size() > 100);
    for (const auto& p : packets) {
        TEST_CHECK(p.size() <= kMaxUdpPacketBytes);
    }

    // Deliver out of order (swap 0 and 1)
    std::swap(packets[0], packets[1]);
    std::optional<ReassembledFrame> completed;
    for (const auto& p : packets) {
        auto r = reasm.push_packet(p, 100);
        TEST_CHECK(!r.pli.has_value());
        if (r.frame.has_value()) {
            completed = std::move(r.frame);
        }
    }
    TEST_CHECK(completed.has_value());
    TEST_CHECK(completed->frame_id == 1);
    TEST_CHECK(completed->codec_id == CodecId::HEVC_8BIT);
    TEST_CHECK(completed->payload == idr_payload);
    TEST_CHECK(!reasm.is_awaiting_idr());

    // Frame 2: drop 1 fragment WITH FEC delivered -> recovers seamlessly without PLI!
    std::vector<uint8_t> fec_test_payload(15000);
    for (size_t i = 0; i < fec_test_payload.size(); ++i) {
        fec_test_payload[i] = static_cast<uint8_t>((i * 17u + 3u) & 0xFFu);
    }
    auto f2_fec_pkts = frag.fragment_frame(2, 9333, CodecId::HEVC_8BIT, kUdpFlagNone, fec_test_payload);
    TEST_CHECK(f2_fec_pkts.size() >= 10);
    std::optional<ReassembledFrame> f2_fec_out;
    for (size_t i = 0; i < f2_fec_pkts.size(); ++i) {
        // Drop fragment index 1 (group 0) and fragment index 9 (group 1)
        if (i == 1 || i == 9) {
            continue;
        }
        auto r = reasm.push_packet(f2_fec_pkts[i], 200);
        TEST_CHECK(!r.pli.has_value());
        if (r.frame.has_value()) {
            f2_fec_out = std::move(r.frame);
        }
    }
    TEST_CHECK(f2_fec_out.has_value());
    TEST_CHECK(f2_fec_out->frame_id == 2);
    TEST_CHECK(f2_fec_out->payload == fec_test_payload);
    TEST_CHECK(!reasm.is_awaiting_idr());

    // Frame 3: drop TWO fragments in group 0 -> exceeds single-loss FEC -> timeout -> triggers PLI & awaits IDR
    std::vector<uint8_t> pframe(5000, 0xAB);
    auto f3_pkts = frag.fragment_frame(3, 12000, CodecId::HEVC_8BIT, kUdpFlagNone, pframe);
    TEST_CHECK(f3_pkts.size() >= 4);
    for (size_t i = 0; i < f3_pkts.size(); ++i) {
        if (i == 1 || i == 2) {
            continue; // simulated burst packet loss in same FEC group!
        }
        auto r = reasm.push_packet(f3_pkts[i], 300);
        TEST_CHECK(!r.frame.has_value());
    }

    // Timeout check on incomplete frame 3
    auto timeout_pli = reasm.poll_timeout(10'500);
    TEST_CHECK(timeout_pli.has_value());
    TEST_CHECK(timeout_pli->missing_frame_id == 3);
    TEST_CHECK(timeout_pli->reason == PliReason::FrameTimeout);
    TEST_CHECK(reasm.is_awaiting_idr());

    // Frame 4 (non-IDR) arrives while awaiting IDR -> dropped
    auto f4_pkts = frag.fragment_frame(4, 17666, CodecId::HEVC_8BIT, kUdpFlagNone, pframe);
    for (const auto& p : f4_pkts) {
        auto r = reasm.push_packet(p, 11'000);
        TEST_CHECK(!r.frame.has_value());
    }

    // Frame 5 (recovery IDR) arrives -> completes and clears awaiting_idr
    auto f5_pkts = frag.fragment_frame(5, 26000, CodecId::HEVC_8BIT, kUdpFlagKeyFrame, pframe);
    std::optional<ReassembledFrame> f5_out;
    for (const auto& p : f5_pkts) {
        auto r = reasm.push_packet(p, 12'000);
        if (r.frame.has_value()) {
            f5_out = std::move(r.frame);
        }
    }
    TEST_CHECK(f5_out.has_value());
    TEST_CHECK(f5_out->frame_id == 5);
    TEST_CHECK(f5_out->payload == pframe);
    TEST_CHECK(!reasm.is_awaiting_idr());

    // Frame gap detection test (jump from 5 to 7)
    auto f7_pkts = frag.fragment_frame(7, 42000, CodecId::HEVC_8BIT, kUdpFlagNone, pframe);
    auto gap_res = reasm.push_packet(f7_pkts[0], 13'000);
    TEST_CHECK(gap_res.pli.has_value());
    TEST_CHECK(gap_res.pli->missing_frame_id == 6);
    TEST_CHECK(gap_res.pli->reason == PliReason::FrameGap);
    TEST_CHECK(reasm.is_awaiting_idr());

    std::cout << "[PASS] test_udp_fragment_reassembly_and_pli\n";
}

} // namespace

int main() {
    test_wire_serialization();
    test_pin_pairing_and_aead_roundtrip();
    test_udp_fragment_reassembly_and_pli();
    std::cout << "All shared-protocol tests PASSED.\n";
    return 0;
}
