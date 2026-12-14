#pragma once

#include <d3d11.h>
#include <dxgi1_5.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <vector>

namespace nashdesk::host {

enum class CaptureStatus {
    Captured,
    Timeout,
    AccessLostRecovered,
    FatalError,
};

struct CapturedFrameInfo {
    uint64_t timestamp_us = 0;
    uint32_t capture_us = 0;
    bool desktop_updated = false;
    bool cursor_updated = false;
};

class DxgiCapture {
public:
    DxgiCapture() = default;
    ~DxgiCapture() = default;

    DxgiCapture(const DxgiCapture&) = delete;
    DxgiCapture& operator=(const DxgiCapture&) = delete;

    bool initialize(const std::wstring& gdi_device_name, std::string& error_out);
    void shutdown();

    // Acquires next frame; if desktop or cursor changed, composites into output_texture().
    CaptureStatus acquire_and_composite(uint32_t timeout_ms, CapturedFrameInfo& out_info, std::string& error_out);

    ID3D11Device* device() const noexcept { return device_.Get(); }
    ID3D11DeviceContext* context() const noexcept { return context_.Get(); }
    ID3D11Texture2D* output_texture() const noexcept { return composite_tex_.Get(); }
    uint32_t width() const noexcept { return width_; }
    uint32_t height() const noexcept { return height_; }

private:
    bool create_duplication(std::string& error_out);
    bool init_cursor_pipeline(std::string& error_out);
    bool update_cursor_shape(const DXGI_OUTDUPL_POINTER_SHAPE_INFO& shape_info, const std::vector<uint8_t>& raw);
    void render_cursor_composite();

    std::wstring target_gdi_name_;
    uint32_t width_ = 0;
    uint32_t height_ = 0;

    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter_;
    Microsoft::WRL::ComPtr<IDXGIOutput> output_;
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<IDXGIOutputDuplication> duplication_;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> desktop_copy_tex_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> desktop_copy_srv_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> composite_tex_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> composite_rtv_;

    // Cursor GPU resources
    Microsoft::WRL::ComPtr<ID3D11VertexShader> cursor_vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> cursor_ps_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> cursor_cb_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> point_sampler_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> cursor_tex_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> cursor_srv_;

    bool has_desktop_frame_ = false;
    bool cursor_visible_ = false;
    int32_t cursor_x_ = 0;
    int32_t cursor_y_ = 0;
    uint32_t cursor_w_ = 0;
    uint32_t cursor_h_ = 0;
    uint32_t cursor_mode_ = 0; // 0 = COLOR, 1 = MASKED_COLOR, 2 = MONOCHROME
    std::vector<uint8_t> pointer_shape_buf_;
};

} // namespace nashdesk::host
