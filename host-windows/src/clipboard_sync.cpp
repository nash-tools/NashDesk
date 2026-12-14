#include "clipboard_sync.hpp"

#include <objidl.h>
#include <windows.h>
#include <gdiplus.h>

#include <algorithm>
#include <cstring>

namespace nashdesk::host {

namespace {

constexpr UINT kApplyRemoteClipboardMsg = WM_APP + 50;

struct RemoteClipPayload {
    nashdesk::protocol::ClipboardFormat format;
    std::vector<uint8_t> data;
};

bool get_png_encoder_clsid(CLSID& out_clsid) {
    UINT num = 0;
    UINT size = 0;
    if (Gdiplus::GetImageEncodersSize(&num, &size) != Gdiplus::Ok || size == 0) {
        return false;
    }
    std::vector<uint8_t> buf(size);
    auto* codecs = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
    if (Gdiplus::GetImageEncoders(num, size, codecs) != Gdiplus::Ok) {
        return false;
    }
    for (UINT i = 0; i < num; ++i) {
        if (codecs[i].MimeType && wcscmp(codecs[i].MimeType, L"image/png") == 0) {
            out_clsid = codecs[i].Clsid;
            return true;
        }
    }
    return false;
}

std::vector<uint8_t> encode_bitmap_to_png(Gdiplus::Bitmap& bmp) {
    CLSID png_clsid{};
    if (!get_png_encoder_clsid(png_clsid)) {
        return {};
    }
    IStream* raw_stream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &raw_stream)) || !raw_stream) {
        return {};
    }
    struct StreamReleaser {
        IStream* s;
        ~StreamReleaser() { if (s) s->Release(); }
    } guard{raw_stream};

    if (bmp.Save(raw_stream, &png_clsid, nullptr) != Gdiplus::Ok) {
        return {};
    }

    HGLOBAL hg = nullptr;
    if (FAILED(GetHGlobalFromStream(raw_stream, &hg)) || !hg) {
        return {};
    }
    const SIZE_T sz = GlobalSize(hg);
    if (sz == 0 || sz > nashdesk::protocol::kMaxClipboardBytes) {
        return {};
    }
    const void* ptr = GlobalLock(hg);
    if (!ptr) {
        return {};
    }
    std::vector<uint8_t> out(sz);
    std::memcpy(out.data(), ptr, sz);
    GlobalUnlock(hg);
    return out;
}

bool write_remote_text_to_clipboard(HWND owner, std::span<const uint8_t> utf8_bytes) {
    const int wide_len = utf8_bytes.empty()
                             ? 1
                             : MultiByteToWideChar(
                                   CP_UTF8,
                                   0,
                                   reinterpret_cast<const char*>(utf8_bytes.data()),
                                   static_cast<int>(utf8_bytes.size()),
                                   nullptr,
                                   0) +
                                   1;
    if (wide_len <= 0) {
        return false;
    }

    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, static_cast<size_t>(wide_len) * sizeof(wchar_t));
    if (!hmem) {
        return false;
    }
    auto* dst = static_cast<wchar_t*>(GlobalLock(hmem));
    if (!dst) {
        GlobalFree(hmem);
        return false;
    }
    if (!utf8_bytes.empty()) {
        MultiByteToWideChar(
            CP_UTF8,
            0,
            reinterpret_cast<const char*>(utf8_bytes.data()),
            static_cast<int>(utf8_bytes.size()),
            dst,
            wide_len - 1);
    }
    dst[wide_len - 1] = L'\0';
    GlobalUnlock(hmem);

    if (!OpenClipboard(owner)) {
        GlobalFree(hmem);
        return false;
    }
    EmptyClipboard();
    if (!SetClipboardData(CF_UNICODETEXT, hmem)) {
        GlobalFree(hmem);
        CloseClipboard();
        return false;
    }
    CloseClipboard();
    return true;
}

bool write_remote_png_to_clipboard(HWND owner, std::span<const uint8_t> png_bytes) {
    if (png_bytes.empty()) {
        return false;
    }

    // Decode PNG to 32-bit BGRA DIB via GDI+ so legacy & modern Windows apps can paste
    HGLOBAL hstream_mem = GlobalAlloc(GMEM_MOVEABLE, png_bytes.size());
    if (!hstream_mem) {
        return false;
    }
    if (void* p = GlobalLock(hstream_mem)) {
        std::memcpy(p, png_bytes.data(), png_bytes.size());
        GlobalUnlock(hstream_mem);
    }
    IStream* raw_stream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(hstream_mem, TRUE, &raw_stream)) || !raw_stream) {
        GlobalFree(hstream_mem);
        return false;
    }
    struct StreamReleaser {
        IStream* s;
        ~StreamReleaser() { if (s) s->Release(); }
    } stream_guard{raw_stream};

    std::unique_ptr<Gdiplus::Bitmap> bmp(Gdiplus::Bitmap::FromStream(raw_stream));
    if (!bmp || bmp->GetLastStatus() != Gdiplus::Ok || bmp->GetWidth() == 0 || bmp->GetHeight() == 0) {
        return false;
    }

    const UINT w = bmp->GetWidth();
    const UINT h = bmp->GetHeight();
    Gdiplus::Rect rc(0, 0, static_cast<INT>(w), static_cast<INT>(h));
    Gdiplus::BitmapData bd{};
    if (bmp->LockBits(&rc, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &bd) != Gdiplus::Ok) {
        return false;
    }

    const size_t row_bytes = static_cast<size_t>(w) * 4;
    const size_t dib_size = sizeof(BITMAPINFOHEADER) + row_bytes * h;
    HGLOBAL hdib = GlobalAlloc(GMEM_MOVEABLE, dib_size);
    if (hdib) {
        if (auto* dib_ptr = static_cast<uint8_t*>(GlobalLock(hdib))) {
            auto* bih = reinterpret_cast<BITMAPINFOHEADER*>(dib_ptr);
            std::memset(bih, 0, sizeof(BITMAPINFOHEADER));
            bih->biSize = sizeof(BITMAPINFOHEADER);
            bih->biWidth = static_cast<LONG>(w);
            bih->biHeight = static_cast<LONG>(h); // bottom-up DIB for GDI CF_BITMAP & WinForms compatibility
            bih->biPlanes = 1;
            bih->biBitCount = 32;
            bih->biCompression = BI_RGB;
            bih->biSizeImage = static_cast<DWORD>(row_bytes * h);

            uint8_t* px_dst = dib_ptr + sizeof(BITMAPINFOHEADER);
            const auto* px_src = static_cast<const uint8_t*>(bd.Scan0);
            for (UINT y = 0; y < h; ++y) {
                const UINT src_y = h - 1u - y;
                std::memcpy(px_dst + static_cast<size_t>(y) * row_bytes,
                            px_src + static_cast<ptrdiff_t>(src_y) * bd.Stride,
                            row_bytes);
            }
            GlobalUnlock(hdib);
        }
    }
    bmp->UnlockBits(&bd);

    HGLOBAL hpng = GlobalAlloc(GMEM_MOVEABLE, png_bytes.size());
    if (hpng) {
        if (void* p = GlobalLock(hpng)) {
            std::memcpy(p, png_bytes.data(), png_bytes.size());
            GlobalUnlock(hpng);
        }
    }

    if (!OpenClipboard(owner)) {
        if (hdib) GlobalFree(hdib);
        if (hpng) GlobalFree(hpng);
        return false;
    }
    EmptyClipboard();
    const UINT png_fmt = RegisterClipboardFormatW(L"PNG");
    if (hpng && png_fmt != 0) {
        if (!SetClipboardData(png_fmt, hpng)) {
            GlobalFree(hpng);
        }
    } else if (hpng) {
        GlobalFree(hpng);
    }
    if (hdib) {
        if (!SetClipboardData(CF_DIB, hdib)) {
            GlobalFree(hdib);
        }
    }
    CloseClipboard();
    return true;
}

} // namespace

uint64_t ClipboardSync::hash_payload(
    nashdesk::protocol::ClipboardFormat format,
    std::span<const uint8_t> data) noexcept {
    uint64_t h = 14695981039346656037ull;
    h ^= static_cast<uint8_t>(format);
    h *= 1099511628211ull;
    for (uint8_t b : data) {
        h ^= b;
        h *= 1099511628211ull;
    }
    return h;
}

void ClipboardSync::start(OutboundCallback on_local_change) {
    stop();
    callback_ = std::move(on_local_change);
    running_.store(true);
    worker_ = std::thread(&ClipboardSync::thread_main, this);
}

void ClipboardSync::stop() {
    running_.store(false);
    HWND hw = static_cast<HWND>(hwnd_.load());
    if (hw) {
        PostMessageW(hw, WM_CLOSE, 0, 0);
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    hwnd_.store(nullptr);
    thread_id_.store(0);
}

void ClipboardSync::apply_remote(
    nashdesk::protocol::ClipboardFormat format,
    std::span<const uint8_t> data) {
    if (data.empty() || data.size() > nashdesk::protocol::kMaxClipboardBytes) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(hash_mu_);
        last_hash_ = hash_payload(format, data);
    }

    HWND hw = static_cast<HWND>(hwnd_.load());
    if (!hw) {
        return;
    }
    auto* msg = new RemoteClipPayload{format, std::vector<uint8_t>(data.begin(), data.end())};
    if (!PostMessageW(hw, kApplyRemoteClipboardMsg, 0, reinterpret_cast<LPARAM>(msg))) {
        delete msg;
    }
}

void ClipboardSync::thread_main() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Gdiplus::GdiplusStartupInput gdip_in;
    ULONG_PTR gdip_token = 0;
    Gdiplus::GdiplusStartup(&gdip_token, &gdip_in, nullptr);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"NashDeskClipboardMsgWnd";
    wc.lpfnWndProc = [](HWND hw, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
        auto* self = reinterpret_cast<ClipboardSync*>(GetWindowLongPtrW(hw, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hw, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        if (msg == WM_CLIPBOARDUPDATE && self) {
            self->handle_local_clipboard_update();
            return 0;
        }
        if (msg == kApplyRemoteClipboardMsg && lp != 0) {
            std::unique_ptr<RemoteClipPayload> payload(reinterpret_cast<RemoteClipPayload*>(lp));
            if (payload->format == nashdesk::protocol::ClipboardFormat::Utf8Text) {
                write_remote_text_to_clipboard(hw, payload->data);
            } else if (payload->format == nashdesk::protocol::ClipboardFormat::PngImage) {
                write_remote_png_to_clipboard(hw, payload->data);
            }
            return 0;
        }
        if (msg == WM_CLOSE) {
            DestroyWindow(hw);
            return 0;
        }
        if (msg == WM_DESTROY) {
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(hw, msg, wp, lp);
    };
    RegisterClassExW(&wc);

    HWND hw = CreateWindowExW(
        0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, this);
    hwnd_.store(hw);
    thread_id_.store(GetCurrentThreadId());

    if (hw) {
        AddClipboardFormatListener(hw);
        MSG msg{};
        while (running_.load() && GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        RemoveClipboardFormatListener(hw);
    }

    if (gdip_token) {
        Gdiplus::GdiplusShutdown(gdip_token);
    }
    CoUninitialize();
}

void ClipboardSync::handle_local_clipboard_update() {
    if (!callback_) {
        return;
    }

    HWND hw = static_cast<HWND>(hwnd_.load());
    if (!OpenClipboard(hw)) {
        return;
    }
    struct ClipCloser {
        ~ClipCloser() { CloseClipboard(); }
    } closer;

    if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        HANDLE h = GetClipboardData(CF_UNICODETEXT);
        if (h) {
            const auto* wstr = static_cast<const wchar_t*>(GlobalLock(h));
            if (wstr) {
                const int wlen = static_cast<int>(wcslen(wstr));
                if (wlen > 0) {
                    const int u8len = WideCharToMultiByte(CP_UTF8, 0, wstr, wlen, nullptr, 0, nullptr, nullptr);
                    if (u8len > 0 && static_cast<size_t>(u8len) <= nashdesk::protocol::kMaxClipboardBytes) {
                        std::vector<uint8_t> utf8(static_cast<size_t>(u8len));
                        WideCharToMultiByte(
                            CP_UTF8, 0, wstr, wlen, reinterpret_cast<char*>(utf8.data()), u8len, nullptr, nullptr);
                        GlobalUnlock(h);

                        const uint64_t hval = hash_payload(nashdesk::protocol::ClipboardFormat::Utf8Text, utf8);
                        {
                            std::lock_guard<std::mutex> lock(hash_mu_);
                            if (hval == last_hash_) {
                                return;
                            }
                            last_hash_ = hval;
                        }
                        callback_(nashdesk::protocol::ClipboardFormat::Utf8Text, utf8);
                        return;
                    }
                }
                GlobalUnlock(h);
            }
        }
    }

    const UINT png_fmt = RegisterClipboardFormatW(L"PNG");
    if (png_fmt != 0 && IsClipboardFormatAvailable(png_fmt)) {
        HANDLE h = GetClipboardData(png_fmt);
        if (h) {
            const SIZE_T sz = GlobalSize(h);
            const void* ptr = GlobalLock(h);
            if (ptr && sz > 0 && sz <= nashdesk::protocol::kMaxClipboardBytes) {
                std::vector<uint8_t> png(sz);
                std::memcpy(png.data(), ptr, sz);
                GlobalUnlock(h);

                const uint64_t hval = hash_payload(nashdesk::protocol::ClipboardFormat::PngImage, png);
                {
                    std::lock_guard<std::mutex> lock(hash_mu_);
                    if (hval == last_hash_) {
                        return;
                    }
                    last_hash_ = hval;
                }
                callback_(nashdesk::protocol::ClipboardFormat::PngImage, png);
                return;
            }
            if (ptr) GlobalUnlock(h);
        }
    }

    if (IsClipboardFormatAvailable(CF_DIB)) {
        HANDLE h = GetClipboardData(CF_DIB);
        if (h) {
            const SIZE_T sz = GlobalSize(h);
            const auto* bi = static_cast<const BITMAPINFO*>(GlobalLock(h));
            std::vector<uint8_t> png;
            if (bi && sz >= sizeof(BITMAPINFOHEADER)) {
                size_t palette_entries = bi->bmiHeader.biClrUsed;
                if (palette_entries == 0 && bi->bmiHeader.biBitCount <= 8) {
                    palette_entries = 1ull << bi->bmiHeader.biBitCount;
                }
                const size_t offset = sizeof(BITMAPINFOHEADER) + palette_entries * sizeof(RGBQUAD) +
                                      ((bi->bmiHeader.biCompression == BI_BITFIELDS) ? 12 : 0);
                if (offset < sz) {
                    const void* bits = reinterpret_cast<const uint8_t*>(bi) + offset;
                    Gdiplus::Bitmap bmp(bi, const_cast<void*>(bits));
                    if (bmp.GetLastStatus() == Gdiplus::Ok) {
                        png = encode_bitmap_to_png(bmp);
                    }
                }
            }
            if (bi) GlobalUnlock(h);

            if (!png.empty()) {
                const uint64_t hval = hash_payload(nashdesk::protocol::ClipboardFormat::PngImage, png);
                {
                    std::lock_guard<std::mutex> lock(hash_mu_);
                    if (hval == last_hash_) {
                        return;
                    }
                    last_hash_ = hval;
                }
                callback_(nashdesk::protocol::ClipboardFormat::PngImage, png);
                return;
            }
        }
    }

    if (IsClipboardFormatAvailable(CF_BITMAP)) {
        auto hbmp = static_cast<HBITMAP>(GetClipboardData(CF_BITMAP));
        if (hbmp) {
            Gdiplus::Bitmap bmp(hbmp, nullptr);
            if (bmp.GetLastStatus() == Gdiplus::Ok) {
                auto png = encode_bitmap_to_png(bmp);
                if (!png.empty()) {
                    const uint64_t hval = hash_payload(nashdesk::protocol::ClipboardFormat::PngImage, png);
                    {
                        std::lock_guard<std::mutex> lock(hash_mu_);
                        if (hval == last_hash_) {
                            return;
                        }
                        last_hash_ = hval;
                    }
                    callback_(nashdesk::protocol::ClipboardFormat::PngImage, png);
                }
            }
        }
    }
}

} // namespace nashdesk::host
