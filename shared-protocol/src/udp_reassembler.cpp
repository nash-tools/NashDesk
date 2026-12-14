#include "nashdesk/protocol/udp_transport.hpp"

#include <cstring>

namespace nashdesk::protocol {

namespace {

inline bool frame_gt(uint32_t a, uint32_t b) noexcept {
    return static_cast<int32_t>(a - b) > 0;
}

inline bool frame_lt(uint32_t a, uint32_t b) noexcept {
    return static_cast<int32_t>(a - b) < 0;
}

} // namespace

UdpReassembler::UdpReassembler(uint32_t session_id, uint64_t frame_timeout_us)
    : session_id_(session_id), frame_timeout_us_(frame_timeout_us) {}

void UdpReassembler::reset(uint32_t new_session_id) {
    session_id_ = new_session_id;
    has_completed_any_ = false;
    awaiting_idr_ = true;
    last_complete_frame_id_ = 0;
    highest_seen_frame_id_ = 0;
    has_seen_any_ = false;
    for (auto& slot : slots_) {
        slot = FrameSlot{};
    }
}

UdpReassembler::FrameSlot* UdpReassembler::find_slot(uint32_t frame_id) noexcept {
    for (auto& slot : slots_) {
        if (slot.active && slot.frame_id == frame_id) {
            return &slot;
        }
    }
    return nullptr;
}

void UdpReassembler::clear_older_than(uint32_t frame_id, PliTrigger& out_pli, bool& has_pli) noexcept {
    for (auto& slot : slots_) {
        if (slot.active && frame_lt(slot.frame_id, frame_id)) {
            if (!has_pli) {
                has_pli = true;
                out_pli = PliTrigger{last_complete_frame_id_, slot.frame_id, PliReason::MissingFragment};
            }
            awaiting_idr_ = true;
            slot.active = false;
        }
    }
}

UdpReassembler::FrameSlot* UdpReassembler::alloc_slot(
    uint32_t frame_id,
    PliTrigger& out_pli,
    bool& has_pli) noexcept {
    for (auto& slot : slots_) {
        if (!slot.active) {
            return &slot;
        }
    }

    // Evict the oldest active frame slot
    FrameSlot* oldest = &slots_[0];
    for (auto& slot : slots_) {
        if (frame_lt(slot.frame_id, oldest->frame_id)) {
            oldest = &slot;
        }
    }
    if (frame_gt(frame_id, oldest->frame_id)) {
        if (!has_pli) {
            has_pli = true;
            out_pli = PliTrigger{last_complete_frame_id_, oldest->frame_id, PliReason::MissingFragment};
        }
        awaiting_idr_ = true;
        oldest->active = false;
        return oldest;
    }
    return nullptr;
}

void UdpReassembler::try_recover_group(FrameSlot& slot, size_t group_idx) noexcept {
    if (group_idx >= slot.fec_received_bitmap.size() || slot.fec_received_bitmap[group_idx] == 0) {
        return;
    }
    const size_t g_start = group_idx * kFecGroupSize;
    const size_t g_end = std::min(g_start + kFecGroupSize, static_cast<size_t>(slot.fragment_count));

    size_t missing_count = 0;
    size_t missing_idx = 0;
    for (size_t i = g_start; i < g_end; ++i) {
        if (slot.received_bitmap[i] == 0) {
            ++missing_count;
            missing_idx = i;
        }
    }
    if (missing_count != 1) {
        return;
    }

    const auto& fec = slot.fec_payloads[group_idx];
    if (fec.size() <= kFecLengthPrefixBytes) {
        return;
    }

    uint16_t rec_len = read_u16_le(fec.data());
    for (size_t i = g_start; i < g_end; ++i) {
        if (i != missing_idx) {
            rec_len ^= static_cast<uint16_t>(slot.fragments[i].size());
        }
    }
    const size_t fec_max_data = fec.size() - kFecLengthPrefixBytes;
    if (rec_len == 0 || rec_len > fec_max_data) {
        return;
    }

    std::vector<uint8_t> recovered(
        fec.begin() + static_cast<std::ptrdiff_t>(kFecLengthPrefixBytes),
        fec.begin() + static_cast<std::ptrdiff_t>(kFecLengthPrefixBytes + rec_len));
    for (size_t i = g_start; i < g_end; ++i) {
        if (i == missing_idx) {
            continue;
        }
        const auto& other = slot.fragments[i];
        const size_t n = std::min(other.size(), static_cast<size_t>(rec_len));
        for (size_t b = 0; b < n; ++b) {
            recovered[b] ^= other[b];
        }
    }

    slot.fragments[missing_idx] = std::move(recovered);
    slot.received_bitmap[missing_idx] = 1;
    ++slot.received_count;
    if (missing_idx + 1 == slot.fragment_count) {
        slot.flags |= kUdpFlagEndOfFrame;
    }
}

ReassemblyResult UdpReassembler::push_packet(std::span<const uint8_t> datagram, uint64_t now_us) {
    ReassemblyResult res{};
    if (datagram.size() < sizeof(UdpVideoHeader)) {
        return res;
    }

    UdpVideoHeader hdr{};
    std::memcpy(&hdr, datagram.data(), sizeof(UdpVideoHeader));
    if (hdr.magic != kProtocolMagic || hdr.session_id != session_id_) {
        return res;
    }
    if (hdr.fragment_count == 0) {
        return res;
    }
    if (hdr.payload_size == 0 || datagram.size() != sizeof(UdpVideoHeader) + hdr.payload_size) {
        return res;
    }

    const bool is_fec = (hdr.flags & kUdpFlagFecParity) != 0;
    const size_t fec_groups = (hdr.fragment_count + kFecGroupSize - 1) / kFecGroupSize;
    if (is_fec) {
        if (hdr.fragment_index >= fec_groups || hdr.payload_size <= kFecLengthPrefixBytes) {
            return res;
        }
    } else {
        if (hdr.fragment_index >= hdr.fragment_count) {
            return res;
        }
    }

    const bool is_idr = (hdr.flags & kUdpFlagKeyFrame) != 0;

    // Discard frames older than the last completed frame
    if (has_completed_any_ && !frame_gt(hdr.frame_id, last_complete_frame_id_)) {
        return res;
    }

    // While recovering from packet loss, ignore non-IDR delta frames
    if (awaiting_idr_ && !is_idr) {
        return res;
    }

    PliTrigger pli{};
    bool has_pli = false;

    if (!has_seen_any_) {
        has_seen_any_ = true;
        highest_seen_frame_id_ = hdr.frame_id;
    } else if (frame_gt(hdr.frame_id, highest_seen_frame_id_)) {
        const uint32_t expected_next = highest_seen_frame_id_ + 1;
        if (hdr.frame_id != expected_next) {
            // Frame(s) skipped entirely in flight
            has_pli = true;
            pli = PliTrigger{last_complete_frame_id_, expected_next, PliReason::FrameGap};
            if (!is_idr) {
                awaiting_idr_ = true;
                highest_seen_frame_id_ = hdr.frame_id;
                res.pli = pli;
                return res;
            }
        }
        // Any older incomplete frame slots before an IDR or far-ahead frame are stale
        if (is_idr) {
            clear_older_than(hdr.frame_id, pli, has_pli);
        }
        highest_seen_frame_id_ = hdr.frame_id;
    }

    FrameSlot* slot = find_slot(hdr.frame_id);
    if (!slot) {
        slot = alloc_slot(hdr.frame_id, pli, has_pli);
        if (!slot) {
            if (has_pli) {
                res.pli = pli;
            }
            return res;
        }
        slot->active = true;
        slot->frame_id = hdr.frame_id;
        slot->first_rx_us = now_us;
        slot->timestamp_us = hdr.timestamp_us;
        slot->codec_id = static_cast<CodecId>(hdr.codec_id);
        slot->flags = static_cast<uint8_t>(hdr.flags & ~kUdpFlagEndOfFrame);
        slot->fragment_count = hdr.fragment_count;
        slot->received_count = 0;
        slot->received_bitmap.assign(hdr.fragment_count, 0);
        slot->fragments.assign(hdr.fragment_count, {});
        slot->fec_received_bitmap.assign(fec_groups, 0);
        slot->fec_payloads.assign(fec_groups, {});
    } else if (slot->fragment_count != hdr.fragment_count) {
        // Malformed fragment_count mismatch for same frame_id
        slot->active = false;
        awaiting_idr_ = true;
        res.pli = PliTrigger{last_complete_frame_id_, hdr.frame_id, PliReason::MissingFragment};
        return res;
    }

    if (is_fec) {
        const size_t g = hdr.fragment_index;
        if (slot->fec_received_bitmap[g] == 0) {
            slot->fec_received_bitmap[g] = 1;
            slot->fec_payloads[g].assign(
                datagram.begin() + static_cast<std::ptrdiff_t>(sizeof(UdpVideoHeader)),
                datagram.end()
            );
            try_recover_group(*slot, g);
        }
    } else {
        const size_t idx = hdr.fragment_index;
        if (slot->received_bitmap[idx] == 0) {
            slot->received_bitmap[idx] = 1;
            slot->fragments[idx].assign(
                datagram.begin() + static_cast<std::ptrdiff_t>(sizeof(UdpVideoHeader)),
                datagram.end()
            );
            ++slot->received_count;
            if ((hdr.flags & kUdpFlagEndOfFrame) != 0) {
                slot->flags |= kUdpFlagEndOfFrame;
            }
            try_recover_group(*slot, idx / kFecGroupSize);
        }
    }

    if (slot->received_count == slot->fragment_count) {
        size_t total_bytes = 0;
        for (const auto& f : slot->fragments) {
            total_bytes += f.size();
        }
        ReassembledFrame out{};
        out.frame_id = slot->frame_id;
        out.timestamp_us = slot->timestamp_us;
        out.codec_id = slot->codec_id;
        out.flags = slot->flags;
        out.payload.reserve(total_bytes);
        for (const auto& f : slot->fragments) {
            out.payload.insert(out.payload.end(), f.begin(), f.end());
        }

        // Clear this slot and any incomplete older frames (which have missing fragments!)
        const uint32_t completed_id = slot->frame_id;
        slot->active = false;
        clear_older_than(completed_id, pli, has_pli);

        has_completed_any_ = true;
        last_complete_frame_id_ = completed_id;
        if (is_idr) {
            awaiting_idr_ = false;
        }
        res.frame = std::move(out);
    }

    if (has_pli && !is_idr) {
        res.pli = pli;
    } else if (has_pli && !res.frame.has_value()) {
        res.pli = pli;
    }
    return res;
}

std::optional<PliTrigger> UdpReassembler::poll_timeout(uint64_t now_us) {
    std::optional<PliTrigger> triggered;
    for (auto& slot : slots_) {
        if (!slot.active) {
            continue;
        }
        if (now_us >= slot.first_rx_us && (now_us - slot.first_rx_us) >= frame_timeout_us_) {
            if (!triggered.has_value()) {
                triggered = PliTrigger{last_complete_frame_id_, slot.frame_id, PliReason::FrameTimeout};
            }
            slot.active = false;
            awaiting_idr_ = true;
        }
    }
    return triggered;
}

} // namespace nashdesk::protocol
