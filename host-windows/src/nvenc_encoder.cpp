#include "nvenc_encoder.hpp"

#include <algorithm>
#include <cstring>

namespace nashdesk::host {

namespace {

using PFN_NvEncodeAPICreateInstance = NVENCSTATUS(NVENCAPI*)(NV_ENCODE_API_FUNCTION_LIST*);

uint64_t qpc_now_us() noexcept {
    static const double freq_inv_us = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return 1'000'000.0 / static_cast<double>(f.QuadPart);
    }();
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return static_cast<uint64_t>(static_cast<double>(now.QuadPart) * freq_inv_us);
}

std::string nvenc_err_str(const char* step, NVENCSTATUS st) {
    return std::string(step) + " failed (NVENCSTATUS=" + std::to_string(static_cast<int>(st)) + ").";
}

} // namespace

bool NvencEncoder::initialize(
    ID3D11Device* d3d11_device,
    ID3D11Texture2D* input_texture,
    uint32_t width,
    uint32_t height,
    uint32_t refresh_hz,
    uint32_t bitrate_bps,
    std::string& error_out) {
    shutdown();

    if (!d3d11_device || !input_texture) {
        error_out = "Null D3D11 device or input texture.";
        return false;
    }

    width_ = width;
    height_ = height;
    refresh_hz_ = refresh_hz;
    bitrate_bps_ = std::clamp(bitrate_bps, 15'000'000u, 80'000'000u);
    frame_idx_ = 0;
    force_next_idr_ = true;

    nvenc_dll_.reset(LoadLibraryW(L"nvEncodeAPI64.dll"));
    if (!nvenc_dll_) {
        error_out = "Failed to load nvEncodeAPI64.dll.";
        return false;
    }

    auto create_fn = reinterpret_cast<PFN_NvEncodeAPICreateInstance>(
        GetProcAddress(nvenc_dll_.get(), "NvEncodeAPICreateInstance"));
    if (!create_fn) {
        error_out = "NvEncodeAPICreateInstance not found in nvEncodeAPI64.dll.";
        return false;
    }

    std::memset(&api_, 0, sizeof(api_));
    api_.version = NV_ENCODE_API_FUNCTION_LIST_VER;
    NVENCSTATUS st = create_fn(&api_);
    if (st != NV_ENC_SUCCESS) {
        error_out = nvenc_err_str("NvEncodeAPICreateInstance", st);
        return false;
    }

    NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS session_params{};
    session_params.version = NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS_VER;
    session_params.deviceType = NV_ENC_DEVICE_TYPE_DIRECTX;
    session_params.device = d3d11_device;
    session_params.apiVersion = NVENCAPI_VERSION;

    st = api_.nvEncOpenEncodeSessionEx(&session_params, &encoder_);
    if (st != NV_ENC_SUCCESS || !encoder_) {
        error_out = nvenc_err_str("nvEncOpenEncodeSessionEx", st);
        return false;
    }

    NV_ENC_PRESET_CONFIG preset_cfg{};
    preset_cfg.version = NV_ENC_PRESET_CONFIG_VER;
    preset_cfg.presetCfg.version = NV_ENC_CONFIG_VER;
    st = api_.nvEncGetEncodePresetConfigEx(
        encoder_,
        NV_ENC_CODEC_HEVC_GUID,
        NV_ENC_PRESET_P1_GUID,
        NV_ENC_TUNING_INFO_ULTRA_LOW_LATENCY,
        &preset_cfg);
    if (st != NV_ENC_SUCCESS) {
        error_out = nvenc_err_str("nvEncGetEncodePresetConfigEx", st);
        shutdown();
        return false;
    }

    encode_config_ = preset_cfg.presetCfg;
    encode_config_.version = NV_ENC_CONFIG_VER;
    encode_config_.profileGUID = NV_ENC_HEVC_PROFILE_MAIN_GUID;
    encode_config_.gopLength = NVENC_INFINITE_GOPLENGTH;
    encode_config_.frameIntervalP = 1; // No B-frames

    encode_config_.rcParams.version = NV_ENC_RC_PARAMS_VER;
    encode_config_.rcParams.rateControlMode = NV_ENC_PARAMS_RC_VBR;
    encode_config_.rcParams.averageBitRate = bitrate_bps_;
    encode_config_.rcParams.maxBitRate = std::min(80'000'000u, bitrate_bps_ + (bitrate_bps_ / 4u));
    encode_config_.rcParams.vbvBufferSize = bitrate_bps_ / 40u;
    encode_config_.rcParams.vbvInitialDelay = bitrate_bps_ / 80u;
    encode_config_.rcParams.lowDelayKeyFrameScale = 1;

    auto& hevc = encode_config_.encodeCodecConfig.hevcConfig;
    hevc.idrPeriod = NVENC_INFINITE_GOPLENGTH;
    hevc.repeatSPSPPS = 1;
    hevc.chromaFormatIDC = 1; // 4:2:0
    hevc.inputBitDepth = NV_ENC_BIT_DEPTH_8;
    hevc.outputBitDepth = NV_ENC_BIT_DEPTH_8;
    hevc.hevcVUIParameters.videoSignalTypePresentFlag = 1;
    hevc.hevcVUIParameters.videoFormat = NV_ENC_VUI_VIDEO_FORMAT_UNSPECIFIED;
    hevc.hevcVUIParameters.videoFullRangeFlag = 1; // Full-range 0..255
    hevc.hevcVUIParameters.colourDescriptionPresentFlag = 1;
    hevc.hevcVUIParameters.colourPrimaries = NV_ENC_VUI_COLOR_PRIMARIES_BT709;
    hevc.hevcVUIParameters.transferCharacteristics = NV_ENC_VUI_TRANSFER_CHARACTERISTIC_BT709;
    hevc.hevcVUIParameters.colourMatrix = NV_ENC_VUI_MATRIX_COEFFS_BT709;

    std::memset(&init_params_, 0, sizeof(init_params_));
    init_params_.version = NV_ENC_INITIALIZE_PARAMS_VER;
    init_params_.encodeGUID = NV_ENC_CODEC_HEVC_GUID;
    init_params_.presetGUID = NV_ENC_PRESET_P3_GUID;
    init_params_.tuningInfo = NV_ENC_TUNING_INFO_ULTRA_LOW_LATENCY;
    init_params_.encodeWidth = width_;
    init_params_.encodeHeight = height_;
    init_params_.darWidth = width_;
    init_params_.darHeight = height_;
    init_params_.frameRateNum = refresh_hz_;
    init_params_.frameRateDen = 1;
    init_params_.enablePTD = 1;
    init_params_.maxEncodeWidth = width_;
    init_params_.maxEncodeHeight = height_;
    init_params_.encodeConfig = &encode_config_;

    st = api_.nvEncInitializeEncoder(encoder_, &init_params_);
    if (st != NV_ENC_SUCCESS) {
        error_out = nvenc_err_str("nvEncInitializeEncoder", st);
        shutdown();
        return false;
    }

    NV_ENC_REGISTER_RESOURCE reg{};
    reg.version = NV_ENC_REGISTER_RESOURCE_VER;
    reg.resourceType = NV_ENC_INPUT_RESOURCE_TYPE_DIRECTX;
    reg.width = width_;
    reg.height = height_;
    reg.pitch = 0;
    reg.resourceToRegister = input_texture;
    reg.bufferFormat = NV_ENC_BUFFER_FORMAT_ARGB;
    reg.bufferUsage = NV_ENC_INPUT_IMAGE;

    st = api_.nvEncRegisterResource(encoder_, &reg);
    if (st != NV_ENC_SUCCESS) {
        error_out = nvenc_err_str("nvEncRegisterResource", st);
        shutdown();
        return false;
    }
    registered_resource_ = reg.registeredResource;

    NV_ENC_CREATE_BITSTREAM_BUFFER bs{};
    bs.version = NV_ENC_CREATE_BITSTREAM_BUFFER_VER;
    st = api_.nvEncCreateBitstreamBuffer(encoder_, &bs);
    if (st != NV_ENC_SUCCESS) {
        error_out = nvenc_err_str("nvEncCreateBitstreamBuffer", st);
        shutdown();
        return false;
    }
    bitstream_buf_ = bs.bitstreamBuffer;

    return true;
}

bool NvencEncoder::set_bitrate(uint32_t bitrate_bps, std::string& error_out) {
    if (!encoder_) {
        error_out = "Encoder not initialized.";
        return false;
    }
    const uint32_t clamped = std::clamp(bitrate_bps, 15'000'000u, 80'000'000u);
    bitrate_bps_ = clamped;

    encode_config_.rcParams.averageBitRate = clamped;
    encode_config_.rcParams.maxBitRate = std::min(80'000'000u, clamped + (clamped / 4u));
    encode_config_.rcParams.vbvBufferSize = clamped / 40u;
    encode_config_.rcParams.vbvInitialDelay = clamped / 80u;

    NV_ENC_RECONFIGURE_PARAMS reconf{};
    reconf.version = NV_ENC_RECONFIGURE_PARAMS_VER;
    reconf.reInitEncodeParams = init_params_;
    reconf.reInitEncodeParams.encodeConfig = &encode_config_;
    reconf.resetEncoder = 0;
    reconf.forceIDR = 0;

    const NVENCSTATUS st = api_.nvEncReconfigureEncoder(encoder_, &reconf);
    if (st != NV_ENC_SUCCESS) {
        error_out = nvenc_err_str("nvEncReconfigureEncoder", st);
        return false;
    }
    return true;
}

bool NvencEncoder::encode_frame(EncodedFrame& out_frame, std::string& error_out) {
    out_frame = EncodedFrame{};
    if (!encoder_ || !registered_resource_ || !bitstream_buf_) {
        error_out = "NVENC encoder not initialized.";
        return false;
    }

    const uint64_t t0 = qpc_now_us();

    NV_ENC_MAP_INPUT_RESOURCE map_res{};
    map_res.version = NV_ENC_MAP_INPUT_RESOURCE_VER;
    map_res.registeredResource = registered_resource_;
    NVENCSTATUS st = api_.nvEncMapInputResource(encoder_, &map_res);
    if (st != NV_ENC_SUCCESS) {
        error_out = nvenc_err_str("nvEncMapInputResource", st);
        return false;
    }

    struct MapGuard {
        NV_ENCODE_API_FUNCTION_LIST* api;
        void* enc;
        NV_ENC_INPUT_PTR ptr;
        ~MapGuard() {
            if (ptr) {
                api->nvEncUnmapInputResource(enc, ptr);
            }
        }
    } map_guard{&api_, encoder_, map_res.mappedResource};

    NV_ENC_PIC_PARAMS pic{};
    pic.version = NV_ENC_PIC_PARAMS_VER;
    pic.inputWidth = width_;
    pic.inputHeight = height_;
    pic.inputPitch = width_;
    pic.inputBuffer = map_res.mappedResource;
    pic.outputBitstream = bitstream_buf_;
    pic.bufferFmt = map_res.mappedBufferFmt;
    pic.pictureStruct = NV_ENC_PIC_STRUCT_FRAME;
    pic.frameIdx = frame_idx_++;
    pic.inputTimeStamp = t0;
    if (force_next_idr_) {
        pic.encodePicFlags = NV_ENC_PIC_FLAG_FORCEIDR | NV_ENC_PIC_FLAG_OUTPUT_SPSPPS;
        force_next_idr_ = false;
    }

    st = api_.nvEncEncodePicture(encoder_, &pic);
    if (st != NV_ENC_SUCCESS) {
        error_out = nvenc_err_str("nvEncEncodePicture", st);
        return false;
    }

    NV_ENC_LOCK_BITSTREAM lock_bs{};
    lock_bs.version = NV_ENC_LOCK_BITSTREAM_VER;
    lock_bs.outputBitstream = bitstream_buf_;
    st = api_.nvEncLockBitstream(encoder_, &lock_bs);
    if (st != NV_ENC_SUCCESS) {
        error_out = nvenc_err_str("nvEncLockBitstream", st);
        return false;
    }

    out_frame.annexb_bytes.resize(lock_bs.bitstreamSizeInBytes);
    if (lock_bs.bitstreamSizeInBytes > 0 && lock_bs.bitstreamBufferPtr) {
        std::memcpy(out_frame.annexb_bytes.data(), lock_bs.bitstreamBufferPtr, lock_bs.bitstreamSizeInBytes);
    }
    out_frame.is_keyframe =
        (lock_bs.pictureType == NV_ENC_PIC_TYPE_IDR) || (lock_bs.pictureType == NV_ENC_PIC_TYPE_I);

    api_.nvEncUnlockBitstream(encoder_, bitstream_buf_);

    const uint64_t t1 = qpc_now_us();
    out_frame.encode_us = static_cast<uint32_t>(t1 - t0);
    return true;
}

void NvencEncoder::shutdown() {
    if (encoder_) {
        if (bitstream_buf_) {
            api_.nvEncDestroyBitstreamBuffer(encoder_, bitstream_buf_);
            bitstream_buf_ = nullptr;
        }
        if (registered_resource_) {
            api_.nvEncUnregisterResource(encoder_, registered_resource_);
            registered_resource_ = nullptr;
        }
        api_.nvEncDestroyEncoder(encoder_);
        encoder_ = nullptr;
    }
    nvenc_dll_.reset();
}

} // namespace nashdesk::host
