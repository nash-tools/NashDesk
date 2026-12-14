#include "nashdesk/protocol/udp_transport.hpp"

#include <algorithm>
#include <cstring>

namespace nashdesk::protocol {

UdpFragmenter::UdpFragmenter(uint32_t session_id, size_t max_packet_bytes)
    : session_id_(session_id) {
    const size_t clamped = std::clamp(
        max_packet_bytes,
        sizeof(UdpVideoHeader) + 256,
        kMaxUdpPacketBytes
    );
    max_payload_bytes_ = clamped - sizeof(UdpVideoHeader);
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

    std::vector<std::vector<uint8_t>> packets;
    packets.reserve(total_frags);

    size_t offset = 0;
    for (size_t i = 0; i < total_frags; ++i) {
        const size_t chunk = std::min(max_payload_bytes_, encoded_frame.size() - offset);
        uint8_t frag_flags = flags;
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

    return packets;
}

} // namespace nashdesk::protocol
