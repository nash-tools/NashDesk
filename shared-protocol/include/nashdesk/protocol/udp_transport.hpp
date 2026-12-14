#pragma once

#include "nashdesk/protocol/wire_types.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace nashdesk::protocol {

class UdpFragmenter {
public:
    explicit UdpFragmenter(uint32_t session_id, size_t max_packet_bytes = kMaxUdpPacketBytes);

    // Splits an encoded frame into MTU-safe UDP datagrams (header + payload).
    std::vector<std::vector<uint8_t>> fragment_frame(
        uint32_t frame_id,
        uint64_t timestamp_us,
        CodecId codec_id,
        uint8_t flags,
        std::span<const uint8_t> encoded_frame) const;

    void set_session_id(uint32_t session_id) noexcept { session_id_ = session_id; }
    size_t max_payload_bytes() const noexcept { return max_payload_bytes_; }

private:
    uint32_t session_id_ = 0;
    size_t max_payload_bytes_ = kMaxUdpPayloadBytes;
};

struct ReassembledFrame {
    uint32_t frame_id = 0;
    uint64_t timestamp_us = 0;
    CodecId codec_id = CodecId::HEVC_8BIT;
    uint8_t flags = 0;
    std::vector<uint8_t> payload;
};

struct PliTrigger {
    uint32_t last_complete_frame_id = 0;
    uint32_t missing_frame_id = 0;
    PliReason reason = PliReason::MissingFragment;
};

struct ReassemblyResult {
    std::optional<ReassembledFrame> frame;
    std::optional<PliTrigger> pli;
};

class UdpReassembler {
public:
    explicit UdpReassembler(uint32_t session_id, uint64_t frame_timeout_us = 10'000);

    void reset(uint32_t new_session_id);

    // Processes a single incoming UDP datagram.
    // now_us is a monotonic local clock in microseconds.
    ReassemblyResult push_packet(std::span<const uint8_t> datagram, uint64_t now_us);

    // Checks whether any in-flight incomplete frame has timed out.
    std::optional<PliTrigger> poll_timeout(uint64_t now_us);

    bool is_awaiting_idr() const noexcept { return awaiting_idr_; }
    uint32_t last_complete_frame_id() const noexcept { return last_complete_frame_id_; }

private:
    static constexpr size_t kSlotCount = 8;

    struct FrameSlot {
        bool active = false;
        uint32_t frame_id = 0;
        uint64_t first_rx_us = 0;
        uint64_t timestamp_us = 0;
        CodecId codec_id = CodecId::HEVC_8BIT;
        uint8_t flags = 0;
        uint16_t fragment_count = 0;
        uint16_t received_count = 0;
        std::vector<uint8_t> received_bitmap;
        std::vector<std::vector<uint8_t>> fragments;
        std::vector<uint8_t> fec_received_bitmap;
        std::vector<std::vector<uint8_t>> fec_payloads;
    };

    FrameSlot* find_slot(uint32_t frame_id) noexcept;
    FrameSlot* alloc_slot(uint32_t frame_id, PliTrigger& out_pli, bool& has_pli) noexcept;
    void clear_older_than(uint32_t frame_id, PliTrigger& out_pli, bool& has_pli) noexcept;
    void try_recover_group(FrameSlot& slot, size_t group_idx) noexcept;

    uint32_t session_id_ = 0;
    uint64_t frame_timeout_us_ = 10'000;
    bool has_completed_any_ = false;
    bool awaiting_idr_ = true;
    uint32_t last_complete_frame_id_ = 0;
    uint32_t highest_seen_frame_id_ = 0;
    bool has_seen_any_ = false;
    std::array<FrameSlot, kSlotCount> slots_{};
};

} // namespace nashdesk::protocol
