# Changelog

All notable changes to **NashDesk** are documented in this file.

## [1.0.0] - 2026-12-14

### Added
- **Shared Wire Protocol (`shared-protocol/`):** C++20 little-endian wire framing, `X25519 + HKDF-SHA256 + ChaCha20-Poly1305` encrypted TCP control/input channel, MTU-safe (`<= 1360 B`) UDP fragmentation/reassembly, PLI/IDR recovery, `ClipboardSync` (UTF-8 text & PNG images), `SetOrientation`/`VideoConfigChanged`, `MouseInput`, and unit tests.
- **Windows 11 Host (`host-windows/`):**
  - Identity-based **MTT Virtual Display Driver `26.12.3`** attach/detach bound to NVIDIA RTX GPU with `WM_POWERBROADCAST` sleep detach and startup orphan cleanup.
  - Zero-copy **DXGI Desktop Duplication** with D3D11 hardware cursor shader compositing and automatic `DXGI_ERROR_ACCESS_LOST` recovery.
  - **NVENC HEVC 8-bit Full-Range BT.709** Ultra-Low-Latency encoder with `1220`-height conformance cropping, runtime `15–80 Mbps` bitrate switching, and UDP keyframe micro-pacing.
  - Dynamic `MONITORINFO` multi-touch (`InjectSyntheticPointerInput`), `SendInput` relative trackpad & Unicode/VK keyboard injection, bidirectional GDI+ PNG/CF_DIB/Unicode clipboard sync, mDNS (`DnsServiceRegister`), zero-PIN auto-trust LAN connect, and Win32 System Tray app with embedded `1.0.0` icon & version metadata.
- **Native Android Client (`client-android/`):**
  - C++20 NDK (`arm64-v8a` only) UDP RX, frame reassembler, PLI signaling, and Qualcomm hardware `AMediaCodec` (`c2.qti.hevc.decoder.low_latency`) → `SurfaceView` pipeline.
  - Full-bleed `120 Hz` landscape (`2712 × 1220`) and portrait (`1220 × 2712`) auto-rotation, `WIFI_MODE_FULL_LOW_LATENCY`, `FLAG_KEEP_SCREEN_ON` + `PARTIAL_WAKE_LOCK` (`AutoDim` toggle), bidirectional `FileProvider` PNG + text clipboard sync, Touch/Trackpad toggle, Android IME keyboard bridge, and draggable Overlay Pill with NashDesk brand icon.
- **Branding & Tooling (`assets/`, `scripts/`):** Unified SVG/PNG/ICO brand assets, adaptive/legacy Android icons, elevated Scheduled Task setup, firewall rule installer, and Release build/deploy scripts.
