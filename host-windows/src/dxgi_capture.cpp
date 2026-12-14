#include "dxgi_capture.hpp"

#include <d3dcompiler.h>

#include <algorithm>
#include <chrono>
#include <cstring>

namespace nashdesk::host {

namespace {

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

struct alignas(16) CursorConstants {
    float cursor_rect_px[4]; // x, y, w, h in pixels
    float screen_size_px[2]; // screen_w, screen_h
    uint32_t mode;           // 0 = COLOR, 1 = MASKED_COLOR, 2 = MONOCHROME
    uint32_t pad;
};

constexpr const char* kCursorShaderHlsl = R"(
cbuffer CursorCB : register(b0) {
    float4 cursor_rect_px;
    float2 screen_size_px;
    uint mode;
    uint pad;
};

Texture2D desktop_tex : register(t0);
Texture2D cursor_tex  : register(t1);
SamplerState samp0    : register(s0);

struct VSOut {
    float4 pos : SV_Position;
    float2 screen_uv : TEXCOORD0;
    float2 cursor_uv : TEXCOORD1;
};

VSOut VSMain(uint vid : SV_VertexID) {
    float2 quad[4] = {
        float2(0.0, 0.0),
        float2(1.0, 0.0),
        float2(0.0, 1.0),
        float2(1.0, 1.0)
    };
    float2 c = quad[vid];
    float2 px = cursor_rect_px.xy + c * cursor_rect_px.zw;
    float2 suv = px / screen_size_px;
    VSOut o;
    o.pos = float4(suv.x * 2.0 - 1.0, 1.0 - suv.y * 2.0, 0.0, 1.0);
    o.screen_uv = suv;
    o.cursor_uv = c;
    return o;
}

float4 PSMain(VSOut i) : SV_Target {
    float4 dst = desktop_tex.Sample(samp0, i.screen_uv);
    float4 src = cursor_tex.Sample(samp0, i.cursor_uv);

    if (mode == 0) {
        // DXGI_OUTDUPL_POINTER_SHAPE_TYPE_COLOR (premultiplied alpha)
        return float4(saturate(src.rgb + dst.rgb * (1.0 - src.a)), 1.0);
    }

    uint3 d = uint3(round(dst.rgb * 255.0));
    uint3 s = uint3(round(src.rgb * 255.0));
    uint  a = uint(round(src.a * 255.0));

    if (mode == 1) {
        // DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MASKED_COLOR
        uint3 res = (a == 0) ? s : (d ^ s);
        return float4(res / 255.0, 1.0);
    }

    // DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MONOCHROME: (dst & AND) ^ XOR
    uint3 res = (d & a) ^ s;
    return float4(res / 255.0, 1.0);
}
)";

} // namespace

bool DxgiCapture::initialize(const std::wstring& gdi_device_name, std::string& error_out) {
    shutdown();
    target_gdi_name_ = gdi_device_name;

    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        error_out = "CreateDXGIFactory1 failed.";
        return false;
    }

    bool found = false;
    for (UINT a = 0;; ++a) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adp;
        if (factory->EnumAdapters1(a, &adp) == DXGI_ERROR_NOT_FOUND) {
            break;
        }
        for (UINT o = 0;; ++o) {
            Microsoft::WRL::ComPtr<IDXGIOutput> outp;
            if (adp->EnumOutputs(o, &outp) == DXGI_ERROR_NOT_FOUND) {
                break;
            }
            DXGI_OUTPUT_DESC od{};
            if (SUCCEEDED(outp->GetDesc(&od)) && _wcsicmp(od.DeviceName, gdi_device_name.c_str()) == 0) {
                adapter_ = adp;
                output_ = outp;
                found = true;
                break;
            }
        }
        if (found) {
            break;
        }
    }

    if (!found) {
        error_out = "Could not locate DXGI output matching virtual display GDI device.";
        return false;
    }

    DXGI_ADAPTER_DESC1 ad{};
    adapter_->GetDesc1(&ad);

    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL actual_level{};
    hr = D3D11CreateDevice(
        adapter_.Get(),
        D3D_DRIVER_TYPE_UNKNOWN,
        nullptr,
        flags,
        levels,
        static_cast<UINT>(std::size(levels)),
        D3D11_SDK_VERSION,
        &device_,
        &actual_level,
        &context_);
    if (FAILED(hr)) {
        error_out = "D3D11CreateDevice on virtual display adapter failed.";
        return false;
    }

    if (!create_duplication(error_out)) {
        return false;
    }
    if (!init_cursor_pipeline(error_out)) {
        return false;
    }

    return true;
}

bool DxgiCapture::create_duplication(std::string& error_out) {
    duplication_.Reset();

    Microsoft::WRL::ComPtr<IDXGIOutput5> out5;
    HRESULT hr = output_.As(&out5);
    if (SUCCEEDED(hr)) {
        const DXGI_FORMAT formats[] = {DXGI_FORMAT_B8G8R8A8_UNORM};
        hr = out5->DuplicateOutput1(device_.Get(), 0, 1, formats, &duplication_);
    } else {
        Microsoft::WRL::ComPtr<IDXGIOutput1> out1;
        hr = output_.As(&out1);
        if (FAILED(hr)) {
            error_out = "QI IDXGIOutput1 failed.";
            return false;
        }
        hr = out1->DuplicateOutput(device_.Get(), &duplication_);
    }

    if (FAILED(hr)) {
        error_out = "DuplicateOutput failed (hr=" + std::to_string(static_cast<long>(hr)) + ").";
        return false;
    }

    DXGI_OUTDUPL_DESC dupl_desc{};
    duplication_->GetDesc(&dupl_desc);
    const bool size_changed =
        (!composite_tex_) || (width_ != dupl_desc.ModeDesc.Width) || (height_ != dupl_desc.ModeDesc.Height);
    width_ = dupl_desc.ModeDesc.Width;
    height_ = dupl_desc.ModeDesc.Height;

    if (size_changed) {
        desktop_copy_srv_.Reset();
        desktop_copy_tex_.Reset();
        composite_rtv_.Reset();
        composite_tex_.Reset();

        D3D11_TEXTURE2D_DESC td{};
        td.Width = width_;
        td.Height = height_;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        hr = device_->CreateTexture2D(&td, nullptr, &desktop_copy_tex_);
        if (FAILED(hr)) {
            error_out = "CreateTexture2D desktop_copy_tex_ failed.";
            return false;
        }
        hr = device_->CreateShaderResourceView(desktop_copy_tex_.Get(), nullptr, &desktop_copy_srv_);
        if (FAILED(hr)) {
            error_out = "CreateShaderResourceView desktop_copy_srv_ failed.";
            return false;
        }

        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        hr = device_->CreateTexture2D(&td, nullptr, &composite_tex_);
        if (FAILED(hr)) {
            error_out = "CreateTexture2D composite_tex_ failed.";
            return false;
        }
        hr = device_->CreateRenderTargetView(composite_tex_.Get(), nullptr, &composite_rtv_);
        if (FAILED(hr)) {
            error_out = "CreateRenderTargetView composite_rtv_ failed.";
            return false;
        }
    }

    has_desktop_frame_ = false;
    return true;
}

bool DxgiCapture::init_cursor_pipeline(std::string& error_out) {
    Microsoft::WRL::ComPtr<ID3DBlob> vs_blob;
    Microsoft::WRL::ComPtr<ID3DBlob> ps_blob;
    Microsoft::WRL::ComPtr<ID3DBlob> err_blob;

    HRESULT hr = D3DCompile(
        kCursorShaderHlsl,
        std::strlen(kCursorShaderHlsl),
        nullptr,
        nullptr,
        nullptr,
        "VSMain",
        "vs_5_0",
        D3DCOMPILE_OPTIMIZATION_LEVEL3,
        0,
        &vs_blob,
        &err_blob);
    if (FAILED(hr)) {
        error_out = "Cursor VS compile failed.";
        return false;
    }

    hr = D3DCompile(
        kCursorShaderHlsl,
        std::strlen(kCursorShaderHlsl),
        nullptr,
        nullptr,
        nullptr,
        "PSMain",
        "ps_5_0",
        D3DCOMPILE_OPTIMIZATION_LEVEL3,
        0,
        &ps_blob,
        &err_blob);
    if (FAILED(hr)) {
        error_out = "Cursor PS compile failed.";
        return false;
    }

    if (FAILED(device_->CreateVertexShader(vs_blob->GetBufferPointer(), vs_blob->GetBufferSize(), nullptr, &cursor_vs_)) ||
        FAILED(device_->CreatePixelShader(ps_blob->GetBufferPointer(), ps_blob->GetBufferSize(), nullptr, &cursor_ps_))) {
        error_out = "CreateVertexShader / CreatePixelShader failed.";
        return false;
    }

    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth = sizeof(CursorConstants);
    cbd.Usage = D3D11_USAGE_DYNAMIC;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(device_->CreateBuffer(&cbd, nullptr, &cursor_cb_))) {
        error_out = "CreateBuffer cursor_cb_ failed.";
        return false;
    }

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    if (FAILED(device_->CreateSamplerState(&sd, &point_sampler_))) {
        error_out = "CreateSamplerState failed.";
        return false;
    }

    return true;
}

bool DxgiCapture::update_cursor_shape(
    const DXGI_OUTDUPL_POINTER_SHAPE_INFO& shape_info,
    const std::vector<uint8_t>& raw) {
    if (shape_info.Width == 0 || shape_info.Height == 0) {
        return false;
    }

    uint32_t w = shape_info.Width;
    uint32_t h = shape_info.Height;
    uint32_t mode = 0;
    std::vector<uint8_t> rgba;

    if (shape_info.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MONOCHROME) {
        h = shape_info.Height / 2;
        if (h == 0) {
            return false;
        }
        mode = 2;
        rgba.resize(static_cast<size_t>(w) * h * 4);
        const uint32_t pitch = shape_info.Pitch;
        for (uint32_t y = 0; y < h; ++y) {
            const uint8_t* and_row = raw.data() + static_cast<size_t>(y) * pitch;
            const uint8_t* xor_row = raw.data() + static_cast<size_t>(y + h) * pitch;
            for (uint32_t x = 0; x < w; ++x) {
                const uint8_t mask = static_cast<uint8_t>(0x80u >> (x & 7u));
                const uint8_t and_bit = (and_row[x >> 3] & mask) ? 255u : 0u;
                const uint8_t xor_bit = (xor_row[x >> 3] & mask) ? 255u : 0u;
                const size_t idx = (static_cast<size_t>(y) * w + x) * 4;
                rgba[idx + 0] = xor_bit;
                rgba[idx + 1] = xor_bit;
                rgba[idx + 2] = xor_bit;
                rgba[idx + 3] = and_bit;
            }
        }
    } else {
        mode = (shape_info.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MASKED_COLOR) ? 1u : 0u;
        rgba.resize(static_cast<size_t>(w) * h * 4);
        for (uint32_t y = 0; y < h; ++y) {
            std::memcpy(
                rgba.data() + static_cast<size_t>(y) * w * 4,
                raw.data() + static_cast<size_t>(y) * shape_info.Pitch,
                static_cast<size_t>(w) * 4);
        }
    }

    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA init{};
    init.pSysMem = rgba.data();
    init.SysMemPitch = w * 4;

    cursor_tex_.Reset();
    cursor_srv_.Reset();
    if (FAILED(device_->CreateTexture2D(&td, &init, &cursor_tex_))) {
        return false;
    }
    if (FAILED(device_->CreateShaderResourceView(cursor_tex_.Get(), nullptr, &cursor_srv_))) {
        return false;
    }

    cursor_w_ = w;
    cursor_h_ = h;
    cursor_mode_ = mode;
    return true;
}

void DxgiCapture::render_cursor_composite() {
    context_->CopyResource(composite_tex_.Get(), desktop_copy_tex_.Get());

    if (!cursor_visible_ || !cursor_srv_ || cursor_w_ == 0 || cursor_h_ == 0) {
        return;
    }

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(context_->Map(cursor_cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        auto* cb = static_cast<CursorConstants*>(mapped.pData);
        cb->cursor_rect_px[0] = static_cast<float>(cursor_x_);
        cb->cursor_rect_px[1] = static_cast<float>(cursor_y_);
        cb->cursor_rect_px[2] = static_cast<float>(cursor_w_);
        cb->cursor_rect_px[3] = static_cast<float>(cursor_h_);
        cb->screen_size_px[0] = static_cast<float>(width_);
        cb->screen_size_px[1] = static_cast<float>(height_);
        cb->mode = cursor_mode_;
        cb->pad = 0;
        context_->Unmap(cursor_cb_.Get(), 0);
    }

    D3D11_VIEWPORT vp{};
    vp.Width = static_cast<float>(width_);
    vp.Height = static_cast<float>(height_);
    vp.MaxDepth = 1.0f;

    ID3D11RenderTargetView* rtvs[] = {composite_rtv_.Get()};
    ID3D11ShaderResourceView* srvs[] = {desktop_copy_srv_.Get(), cursor_srv_.Get()};
    ID3D11Buffer* cbs[] = {cursor_cb_.Get()};
    ID3D11SamplerState* samps[] = {point_sampler_.Get()};

    context_->IASetInputLayout(nullptr);
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    context_->VSSetShader(cursor_vs_.Get(), nullptr, 0);
    context_->VSSetConstantBuffers(0, 1, cbs);
    context_->PSSetShader(cursor_ps_.Get(), nullptr, 0);
    context_->PSSetConstantBuffers(0, 1, cbs);
    context_->PSSetShaderResources(0, 2, srvs);
    context_->PSSetSamplers(0, 1, samps);
    context_->OMSetRenderTargets(1, rtvs, nullptr);
    context_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
    context_->RSSetViewports(1, &vp);
    context_->Draw(4, 0);

    // Unbind SRVs/RTV so desktop_copy_tex_ / composite_tex_ have zero state hazards
    ID3D11ShaderResourceView* null_srvs[2] = {nullptr, nullptr};
    ID3D11RenderTargetView* null_rtvs[1] = {nullptr};
    context_->PSSetShaderResources(0, 2, null_srvs);
    context_->OMSetRenderTargets(1, null_rtvs, nullptr);
}

CaptureStatus DxgiCapture::acquire_and_composite(
    uint32_t timeout_ms,
    CapturedFrameInfo& out_info,
    std::string& error_out) {
    out_info = CapturedFrameInfo{};

    DXGI_OUTDUPL_FRAME_INFO fi{};
    Microsoft::WRL::ComPtr<IDXGIResource> res;
    HRESULT hr = duplication_->AcquireNextFrame(timeout_ms, &fi, &res);

    if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
        return CaptureStatus::Timeout;
    }

    if (hr == DXGI_ERROR_ACCESS_LOST) {
        std::string rec_err;
        if (!create_duplication(rec_err)) {
            error_out = "DXGI_ERROR_ACCESS_LOST recovery failed: " + rec_err;
            return CaptureStatus::FatalError;
        }
        return CaptureStatus::AccessLostRecovered;
    }

    if (FAILED(hr)) {
        error_out = "AcquireNextFrame failed (hr=" + std::to_string(static_cast<long>(hr)) + ").";
        return CaptureStatus::FatalError;
    }

    const uint64_t t0 = qpc_now_us();

    struct FrameReleaseGuard {
        IDXGIOutputDuplication* dup;
        ~FrameReleaseGuard() { dup->ReleaseFrame(); }
    } frame_guard{duplication_.Get()};

    const bool desktop_changed = (fi.LastPresentTime.QuadPart != 0) || !has_desktop_frame_;
    const bool pointer_moved = (fi.LastMouseUpdateTime.QuadPart != 0);

    if (desktop_changed && res) {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> acquired_tex;
        if (SUCCEEDED(res.As(&acquired_tex))) {
            context_->CopyResource(desktop_copy_tex_.Get(), acquired_tex.Get());
            has_desktop_frame_ = true;
            out_info.desktop_updated = true;
        }
    }

    if (pointer_moved) {
        cursor_visible_ = (fi.PointerPosition.Visible != FALSE);
        cursor_x_ = fi.PointerPosition.Position.x;
        cursor_y_ = fi.PointerPosition.Position.y;
        out_info.cursor_updated = true;

        if (fi.PointerShapeBufferSize > 0) {
            pointer_shape_buf_.resize(fi.PointerShapeBufferSize);
            UINT req_size = 0;
            DXGI_OUTDUPL_POINTER_SHAPE_INFO shape_info{};
            if (SUCCEEDED(duplication_->GetFramePointerShape(
                    fi.PointerShapeBufferSize,
                    pointer_shape_buf_.data(),
                    &req_size,
                    &shape_info))) {
                update_cursor_shape(shape_info, pointer_shape_buf_);
            }
        }
    }

    if (!has_desktop_frame_ || (!out_info.desktop_updated && !out_info.cursor_updated)) {
        return CaptureStatus::Timeout;
    }

    render_cursor_composite();
    context_->Flush();

    const uint64_t t1 = qpc_now_us();
    out_info.timestamp_us = t1;
    out_info.capture_us = static_cast<uint32_t>(t1 - t0);
    return CaptureStatus::Captured;
}

void DxgiCapture::shutdown() {
    cursor_srv_.Reset();
    cursor_tex_.Reset();
    point_sampler_.Reset();
    cursor_cb_.Reset();
    cursor_ps_.Reset();
    cursor_vs_.Reset();
    composite_rtv_.Reset();
    composite_tex_.Reset();
    desktop_copy_srv_.Reset();
    desktop_copy_tex_.Reset();
    duplication_.Reset();
    context_.Reset();
    device_.Reset();
    output_.Reset();
    adapter_.Reset();
    has_desktop_frame_ = false;
}

} // namespace nashdesk::host
