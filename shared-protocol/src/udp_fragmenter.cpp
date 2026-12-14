#include "nashdesk/protocol/udp_transport.hpp"

#include <algorithm>
#include <cstring>

namespace nashdesk::protocol {

UdpFragmenter::UdpFragmenter(uint32_t session_id, size_t max_packet_bytes)
    : session_id_(session_id) {
    const size_t clamped = std::clamp(
        max_packet_bytes,
        sizeof(UdpVideoHeader) + kFecLengthPrefixBytes + 256,
        kMaxUdpPacketBytes
    );
    max_payload_bytes_ = clamped - sizeof(UdpVideoHeader) - kFecLengthPrefixBytes;
}

std::vector<std::vector<uint8_t>> UdpFragmenter::fragment_frame(
    uint32_t frame_id,
    uint64_t timestamp_us,
    CodecId codec_id,
    uint8_t flags,
    std::span<const uint8_t> encoded_frame) const {
    if (encoded_frame.empty()) {
        return {};
    }

    const size_t total_frags = (encoded_frame.size() + max_payload_bytes_ - 1) / max_payload_bytes_;
    if (total_frags == 0 || total_frags > 65535u) {
        return {};
    }

    const bool emit_fec = (total_frags >= 2) || ((flags & kUdpFlagKeyFrame) != 0);
    const size_t fec_groups = emit_fec ? ((total_frags + kFecGroupSize - 1) / kFecGroupSize) : 0;

    std::vector<std::vector<uint8_t>> packets;
    packets.reserve(total_frags + fec_groups);

    size_t offset = 0;
    for (size_t i = 0; i < total_frags; ++i) {
        const size_t chunk = std::min(max_payload_bytes_, encoded_frame.size() - offset);
        uint8_t frag_flags = static_cast<uint8_t>(flags & ~kUdpFlagFecParity);
        if (i + 1 == total_frags) {
            frag_flags |= kUdpFlagEndOfFrame;
        } else {
            frag_flags &= static_cast<uint8_t>(~kUdpFlagEndOfFrame);
        }

        UdpVideoHeader hdr{};
        hdr.magic = kProtocolMagic;
        hdr.session_id = session_id_;
        hdr.frame_id = frame_id;
        hdr.fragment_index = static_cast<uint16_t>(i);
        hdr.fragment_count = static_cast<uint16_t>(total_frags);
        hdr.timestamp_us = timestamp_us;
        hdr.codec_id = static_cast<uint8_t>(codec_id);
        hdr.flags = frag_flags;
        hdr.payload_size = static_cast<uint16_t>(chunk);

        std::vector<uint8_t> pkt(sizeof(UdpVideoHeader) + chunk);
        std::memcpy(pkt.data(), &hdr, sizeof(UdpVideoHeader));
        std::memcpy(pkt.data() + sizeof(UdpVideoHeader), encoded_frame.data() + offset, chunk);
        packets.push_back(std::move(pkt));

        offset += chunk;
    }

    // Emit 1 XOR FEC parity packet per kFecGroupSize media fragments
    for (size_t g = 0; g < fec_groups; ++g) {
        const size_t g_start = g * kFecGroupSize;
        const size_t g_end = std::min(g_start + kFecGroupSize, total_frags);

        size_t max_chunk = 0;
        uint16_t xor_len = 0;
        for (size_t i = g_start; i < g_end; ++i) {
            const size_t psize = packets[i].size() - sizeof(UdpVideoHeader);
            max_chunk = std::max(max_chunk, psize);
            xor_len ^= static_cast<uint16_t>(psize);
        }

        const size_t fec_payload_size = kFecLengthPrefixBytes + max_chunk;
        UdpVideoHeader fhdr{};
        fhdr.magic = kProtocolMagic;
        fhdr.session_id = session_id_;
        fhdr.frame_id = frame_id;
        fhdr.fragment_index = static_cast<uint16_t>(g);
        fhdr.fragment_count = static_cast<uint16_t>(total_frags);
        fhdr.timestamp_us = timestamp_us;
        fhdr.codec_id = static_cast<uint8_t>(codec_id);
        fhdr.flags = static_cast<uint8_t>((flags & ~kUdpFlagEndOfFrame) | kUdpFlagFecParity);
        fhdr.payload_size = static_cast<uint16_t>(fec_payload_size);

        std::vector<uint8_t> fpkt(sizeof(UdpVideoHeader) + fec_payload_size, 0);
        std::memcpy(fpkt.data(), &fhdr, sizeof(UdpVideoHeader));
        write_u16_le(fpkt.data() + sizeof(UdpVideoHeader), xor_len);

        uint8_t* dst = fpkt.data() + sizeof(UdpVideoHeader) + kFecLengthPrefixBytes;
        for (size_t i = g_start; i < g_end; ++i) {
            const size_t psize = packets[i].size() - sizeof(UdpVideoHeader);
            const uint8_t* src = packets[i].data() + sizeof(UdpVideoHeader);
            for (size_t b = 0; b < psize; ++b) {
                dst[b] ^= src[b];
            }
        }
        packets.push_back(std::move(fpkt));
    }

    return packets;
}

} // namespace nashdesk::protocol
