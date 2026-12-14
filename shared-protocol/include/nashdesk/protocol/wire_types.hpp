#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nashdesk::protocol {

inline constexpr uint32_t kProtocolMagic = 0x4B44534Eu; // "NSDK" little-endian
inline constexpr uint16_t kProtocolVersion = 1;

inline constexpr uint16_t kDefaultControlPort = 48200;
inline constexpr uint16_t kDefaultVideoPort = 48201;
inline constexpr std::string_view kMdnsServiceType = "_nashdesk._tcp";

inline constexpr uint16_t kTargetWidth = 2712;
inline constexpr uint16_t kTargetHeight = 1220;
inline constexpr uint16_t kTargetRefreshHz = 120;

inline constexpr uint32_t kMinBitrateBps = 15'000'000;
inline constexpr uint32_t kDefaultBitrateBps = 40'000'000;
inline constexpr uint32_t kMaxBitrateBps = 80'000'000;

inline constexpr size_t kMaxUdpPacketBytes = 1360; // Strictly within 1200-1380 B LAN Wi-Fi MTU budget
inline constexpr size_t kFecGroupSize = 8;
inline constexpr size_t kFecLengthPrefixBytes = 2;
inline constexpr size_t kMaxTouchContacts = 10;
inline constexpr size_t kMaxClipboardBytes = 8u * 1024u * 1024u; // 8 MiB cap for text/PNG snapshots
inline constexpr size_t kMaxControlFrameBytes = 10u * 1024u * 1024u;
inline constexpr size_t kMaxDeviceNameBytes = 32;
inline constexpr size_t kKeyBytes = 32;
inline constexpr size_t kNonceBytes = 16;
inline constexpr size_t kTokenIdBytes = 16;
inline constexpr size_t kAeadTagBytes = 16;

enum class CodecId : uint8_t {
    HEVC_8BIT = 0x01,  // v1 active
    H264_8BIT = 0x02,  // reserved
    HEVC_10BIT = 0x03, // reserved
    AV1_8BIT = 0x04,   // reserved
};

enum class AuthMode : uint8_t {
    PinPair = 0,
    TokenAuth = 1,
    AutoTrust = 2, // Zero-PIN LAN auto-connect
};

enum class ChallengeStatus : uint8_t {
    Ok = 0,
    PinRequired = 1,
    InvalidToken = 2,
    Busy = 3,
    UnsupportedCodec = 4,
};

enum class HandshakeMsgType : uint8_t {
    PairOrAuthHello = 0x01,
    HostChallenge = 0x02,
    ClientAuthVerify = 0x03,
    ServerAuthResult = 0x04,
};

enum class ControlMsgType : uint8_t {
    Ping = 0x10,
    Pong = 0x11,
    PliRequest = 0x12,
    SetBitrate = 0x13,
    StreamStats = 0x14,
    Disconnect = 0x15,
    SetOrientation = 0x16,
    VideoConfigChanged = 0x17,
    TouchBatch = 0x20,
    KeyEvent = 0x21,
    ClipboardSync = 0x22,
    MouseInput = 0x23,
};

enum class ClipboardFormat : uint8_t {
    Utf8Text = 0,
    PngImage = 1,
};

enum MouseButtonMask : uint8_t {
    kMouseBtnNone = 0x00,
    kMouseLeftDown = 0x01,
    kMouseLeftUp = 0x02,
    kMouseRightDown = 0x04,
    kMouseRightUp = 0x08,
    kMouseMiddleDown = 0x10,
    kMouseMiddleUp = 0x20,
};

enum UdpVideoFlags : uint8_t {
    kUdpFlagNone = 0x00,
    kUdpFlagKeyFrame = 0x01,
    kUdpFlagEndOfFrame = 0x02,
    kUdpFlagCodecConfig = 0x04,
    kUdpFlagFullRangeBt709 = 0x08,
    kUdpFlagFecParity = 0x10,
};

enum class TouchAction : uint8_t {
    Down = 0,
    Move = 1,
    Up = 2,
    Cancel = 3,
};

enum class KeyEventType : uint8_t {
    UnicodeText = 0,
    VkDown = 1,
    VkUp = 2,
    VkTap = 3,
};

enum KeyModifierMask : uint8_t {
    kModNone = 0x00,
    kModCtrl = 0x01,
    kModAlt = 0x02,
    kModShift = 0x04,
    kModWin = 0x08,
};

enum class DisconnectReason : uint8_t {
    UserRequested = 0,
    HostSleep = 1,
    ProtocolError = 2,
    AuthFailed = 3,
};

enum class PliReason : uint16_t {
    MissingFragment = 1,
    FrameGap = 2,
    FrameTimeout = 3,
    DecoderRecovery = 4,
    InitialKeyframe = 5,
};

#pragma pack(push, 1)

struct UdpVideoHeader {
    uint32_t magic;
    uint32_t session_id;
    uint32_t frame_id;
    uint16_t fragment_index;
    uint16_t fragment_count;
    uint64_t timestamp_us;
    uint8_t codec_id;
    uint8_t flags;
    uint16_t payload_size;
};

struct PairOrAuthHello {
    uint32_t magic;
    uint16_t version;
    uint8_t mode;
    uint8_t codec_id;
    uint16_t client_udp_port;
    uint8_t client_ephemeral_pub[kKeyBytes];
    uint8_t client_nonce[kNonceBytes];
    char device_name[kMaxDeviceNameBytes];
    uint8_t token_id[kTokenIdBytes];
};

struct HostChallenge {
    uint32_t magic;
    uint16_t version;
    uint8_t status;
    uint8_t codec_id;
    uint8_t host_ephemeral_pub[kKeyBytes];
    uint8_t host_nonce[kNonceBytes];
    uint32_t session_id;
    uint16_t host_udp_port;
    uint16_t width;
    uint16_t height;
    uint16_t refresh_hz;
    uint32_t default_bitrate_bps;
};

struct ClientAuthVerify {
    uint8_t client_proof[kKeyBytes];
    uint32_t requested_bitrate_bps;
    uint8_t codec_id;
    uint8_t reserved[3];
};

struct ServerAuthResult {
    uint8_t status; // 0 = OK, nonzero = rejected
    uint8_t issued_new_token;
    uint8_t reserved[2];
    uint8_t host_proof[kKeyBytes];
    uint8_t token_id[kTokenIdBytes];
    uint8_t token_secret[kKeyBytes];
};

struct PingPongPayload {
    uint64_t client_time_us;
    uint64_t host_time_us;
};

struct PliRequestPayload {
    uint32_t last_complete_frame_id;
    uint32_t missing_frame_id;
    uint16_t reason;
    uint16_t reserved;
};

struct SetBitratePayload {
    uint32_t bitrate_bps;
};

struct StreamStatsPayload {
    uint32_t capture_us;
    uint32_t encode_us;
    uint32_t bitrate_bps;
    uint16_t fps;
    uint16_t reserved;
};

struct DisconnectPayload {
    uint8_t reason;
    uint8_t reserved[3];
};

struct TouchContact {
    uint32_t pointer_id;
    uint8_t action;
    uint8_t reserved[3];
    float norm_x;
    float norm_y;
    uint16_t pressure; // 0..1024
    uint16_t reserved2;
};

struct KeyEventHeader {
    uint8_t event_type;
    uint8_t modifiers;
    uint16_t vk_code;
    uint16_t utf8_len;
    uint16_t reserved;
};

struct SetOrientationPayload {
    uint16_t width;
    uint16_t height;
    uint16_t refresh_hz;
    uint16_t reserved;
};

struct VideoConfigPayload {
    uint16_t width;
    uint16_t height;
    uint16_t refresh_hz;
    uint16_t reserved;
};

struct ClipboardHeader {
    uint8_t format;
    uint8_t reserved[3];
    uint32_t data_len;
};

struct MouseInputPayload {
    int16_t dx;
    int16_t dy;
    int16_t wheel_delta;
    int16_t hwheel_delta;
    uint8_t button_flags;
    uint8_t flags;
    uint16_t reserved;
};

#pragma pack(pop)

static_assert(sizeof(UdpVideoHeader) == 28, "UdpVideoHeader size mismatch");
static_assert(sizeof(PairOrAuthHello) == 106, "PairOrAuthHello size mismatch");
static_assert(sizeof(HostChallenge) == 72, "HostChallenge size mismatch");
static_assert(sizeof(ClientAuthVerify) == 40, "ClientAuthVerify size mismatch");
static_assert(sizeof(ServerAuthResult) == 84, "ServerAuthResult size mismatch");
static_assert(sizeof(PingPongPayload) == 16, "PingPongPayload size mismatch");
static_assert(sizeof(PliRequestPayload) == 12, "PliRequestPayload size mismatch");
static_assert(sizeof(SetBitratePayload) == 4, "SetBitratePayload size mismatch");
static_assert(sizeof(StreamStatsPayload) == 16, "StreamStatsPayload size mismatch");
static_assert(sizeof(DisconnectPayload) == 4, "DisconnectPayload size mismatch");
static_assert(sizeof(TouchContact) == 20, "TouchContact size mismatch");
static_assert(sizeof(KeyEventHeader) == 8, "KeyEventHeader size mismatch");
static_assert(sizeof(SetOrientationPayload) == 8, "SetOrientationPayload size mismatch");
static_assert(sizeof(VideoConfigPayload) == 8, "VideoConfigPayload size mismatch");
static_assert(sizeof(ClipboardHeader) == 8, "ClipboardHeader size mismatch");
static_assert(sizeof(MouseInputPayload) == 12, "MouseInputPayload size mismatch");

inline constexpr size_t kMaxUdpPayloadBytes =
    kMaxUdpPacketBytes - sizeof(UdpVideoHeader) - kFecLengthPrefixBytes;
static_assert(kMaxUdpPayloadBytes == 1330, "Expected 1330 B max UDP media payload with 2B FEC len");

// Little-endian helpers (both Windows x64 and Android arm64-v8a are little-endian)
inline void write_u16_le(uint8_t* dst, uint16_t v) noexcept {
    dst[0] = static_cast<uint8_t>(v & 0xFFu);
    dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

inline void write_u32_le(uint8_t* dst, uint32_t v) noexcept {
    dst[0] = static_cast<uint8_t>(v & 0xFFu);
    dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    dst[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    dst[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

inline void write_u64_le(uint8_t* dst, uint64_t v) noexcept {
    for (int i = 0; i < 8; ++i) {
        dst[i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFFu);
    }
}

inline uint16_t read_u16_le(const uint8_t* src) noexcept {
    return static_cast<uint16_t>(src[0]) | (static_cast<uint16_t>(src[1]) << 8);
}

inline uint32_t read_u32_le(const uint8_t* src) noexcept {
    return static_cast<uint32_t>(src[0]) |
           (static_cast<uint32_t>(src[1]) << 8) |
           (static_cast<uint32_t>(src[2]) << 16) |
           (static_cast<uint32_t>(src[3]) << 24);
}

inline uint64_t read_u64_le(const uint8_t* src) noexcept {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= (static_cast<uint64_t>(src[i]) << (8 * i));
    }
    return v;
}

template <typename T>
inline std::vector<uint8_t> serialize_pod(const T& obj) {
    static_assert(std::is_trivially_copyable_v<T>);
    std::vector<uint8_t> out(sizeof(T));
    std::memcpy(out.data(), &obj, sizeof(T));
    return out;
}

template <typename T>
inline std::optional<T> deserialize_pod(std::span<const uint8_t> data) noexcept {
    static_assert(std::is_trivially_copyable_v<T>);
    if (data.size() != sizeof(T)) {
        return std::nullopt;
    }
    T obj{};
    std::memcpy(&obj, data.data(), sizeof(T));
    return obj;
}

// Control message serialization helpers: [1B ControlMsgType][payload...]
inline std::vector<uint8_t> encode_control_message(ControlMsgType type, std::span<const uint8_t> payload) {
    std::vector<uint8_t> msg(1 + payload.size());
    msg[0] = static_cast<uint8_t>(type);
    if (!payload.empty()) {
        std::memcpy(msg.data() + 1, payload.data(), payload.size());
    }
    return msg;
}

inline std::vector<uint8_t> encode_touch_batch(std::span<const TouchContact> contacts) {
    const size_t count = contacts.size() > kMaxTouchContacts ? kMaxTouchContacts : contacts.size();
    std::vector<uint8_t> msg(2 + count * sizeof(TouchContact));
    msg[0] = static_cast<uint8_t>(ControlMsgType::TouchBatch);
    msg[1] = static_cast<uint8_t>(count);
    if (count > 0) {
        std::memcpy(msg.data() + 2, contacts.data(), count * sizeof(TouchContact));
    }
    return msg;
}

inline std::vector<TouchContact> decode_touch_batch(std::span<const uint8_t> payload) {
    if (payload.empty()) {
        return {};
    }
    const size_t count = payload[0];
    if (count > kMaxTouchContacts || payload.size() != 1 + count * sizeof(TouchContact)) {
        return {};
    }
    std::vector<TouchContact> out(count);
    if (count > 0) {
        std::memcpy(out.data(), payload.data() + 1, count * sizeof(TouchContact));
    }
    return out;
}

inline std::vector<uint8_t> encode_key_event(const KeyEventHeader& hdr, std::string_view utf8_text) {
    KeyEventHeader h = hdr;
    h.utf8_len = static_cast<uint16_t>(utf8_text.size());
    std::vector<uint8_t> msg(1 + sizeof(KeyEventHeader) + utf8_text.size());
    msg[0] = static_cast<uint8_t>(ControlMsgType::KeyEvent);
    std::memcpy(msg.data() + 1, &h, sizeof(KeyEventHeader));
    if (!utf8_text.empty()) {
        std::memcpy(msg.data() + 1 + sizeof(KeyEventHeader), utf8_text.data(), utf8_text.size());
    }
    return msg;
}

struct DecodedKeyEvent {
    KeyEventHeader header{};
    std::string utf8_text;
};

inline std::optional<DecodedKeyEvent> decode_key_event(std::span<const uint8_t> payload) {
    if (payload.size() < sizeof(KeyEventHeader)) {
        return std::nullopt;
    }
    DecodedKeyEvent ev{};
    std::memcpy(&ev.header, payload.data(), sizeof(KeyEventHeader));
    if (payload.size() != sizeof(KeyEventHeader) + ev.header.utf8_len) {
        return std::nullopt;
    }
    if (ev.header.utf8_len > 0) {
        ev.utf8_text.assign(
            reinterpret_cast<const char*>(payload.data() + sizeof(KeyEventHeader)),
            ev.header.utf8_len
        );
    }
    return ev;
}

inline std::vector<uint8_t> encode_clipboard_sync(ClipboardFormat fmt, std::span<const uint8_t> data) {
    const size_t clamped_len = data.size() > kMaxClipboardBytes ? kMaxClipboardBytes : data.size();
    ClipboardHeader hdr{};
    hdr.format = static_cast<uint8_t>(fmt);
    hdr.data_len = static_cast<uint32_t>(clamped_len);
    std::vector<uint8_t> msg(1 + sizeof(ClipboardHeader) + clamped_len);
    msg[0] = static_cast<uint8_t>(ControlMsgType::ClipboardSync);
    std::memcpy(msg.data() + 1, &hdr, sizeof(ClipboardHeader));
    if (clamped_len > 0) {
        std::memcpy(msg.data() + 1 + sizeof(ClipboardHeader), data.data(), clamped_len);
    }
    return msg;
}

struct DecodedClipboardSync {
    ClipboardFormat format = ClipboardFormat::Utf8Text;
    std::vector<uint8_t> data;
};

inline std::optional<DecodedClipboardSync> decode_clipboard_sync(std::span<const uint8_t> payload) {
    if (payload.size() < sizeof(ClipboardHeader)) {
        return std::nullopt;
    }
    ClipboardHeader hdr{};
    std::memcpy(&hdr, payload.data(), sizeof(ClipboardHeader));
    if (hdr.data_len > kMaxClipboardBytes || payload.size() != sizeof(ClipboardHeader) + hdr.data_len) {
        return std::nullopt;
    }
    DecodedClipboardSync out{};
    out.format = static_cast<ClipboardFormat>(hdr.format);
    out.data.assign(
        payload.begin() + static_cast<std::ptrdiff_t>(sizeof(ClipboardHeader)),
        payload.end()
    );
    return out;
}

// Pre-auth frame helper: [4B len][1B HandshakeMsgType][payload...]
inline std::vector<uint8_t> encode_handshake_frame(HandshakeMsgType type, std::span<const uint8_t> payload) {
    const uint32_t body_len = static_cast<uint32_t>(1 + payload.size());
    std::vector<uint8_t> frame(4 + body_len);
    write_u32_le(frame.data(), body_len);
    frame[4] = static_cast<uint8_t>(type);
    if (!payload.empty()) {
        std::memcpy(frame.data() + 5, payload.data(), payload.size());
    }
    return frame;
}

} // namespace nashdesk::protocol
