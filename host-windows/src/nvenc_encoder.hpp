#pragma once

#include "win_raii.hpp"

#include <d3d11.h>
#include <ffnvcodec/nvEncodeAPI.h>

#include <cstdint>
#include <string>
#include <vector>

namespace nashdesk::host {

struct EncodedFrame {
    std::vector<uint8_t> annexb_bytes;
    bool is_keyframe = false;
    uint32_t encode_us = 0;
};

class NvencEncoder {
public:
    NvencEncoder() = default;
    ~NvencEncoder() { shutdown(); }

    NvencEncoder(const NvencEncoder&) = delete;
    NvencEncoder& operator=(const NvencEncoder&) = delete;

    bool initialize(
        ID3D11Device* d3d11_device,
        ID3D11Texture2D* input_texture,
        uint32_t width,
        uint32_t height,
        uint32_t refresh_hz,
        uint32_t bitrate_bps,
        std::string& error_out);

    void shutdown();

    bool set_bitrate(uint32_t bitrate_bps, std::string& error_out);
    void request_idr() noexcept { force_next_idr_ = true; }

    bool encode_frame(EncodedFrame& out_frame, std::string& error_out);

    uint32_t bitrate_bps() const noexcept { return bitrate_bps_; }

private:
    UniqueLibrary nvenc_dll_;
    NV_ENCODE_API_FUNCTION_LIST api_{};
    void* encoder_ = nullptr;
    NV_ENC_REGISTERED_PTR registered_resource_ = nullptr;
    NV_ENC_OUTPUT_PTR bitstream_buf_ = nullptr;
    NV_ENC_INITIALIZE_PARAMS init_params_{};
    NV_ENC_CONFIG encode_config_{};

    uint32_t width_ = 0;
    uint32_t height_ = 0;
    uint32_t refresh_hz_ = 120;
    uint32_t bitrate_bps_ = 40'000'000;
    uint32_t frame_idx_ = 0;
    bool force_next_idr_ = true;
};

} // namespace nashdesk::host
