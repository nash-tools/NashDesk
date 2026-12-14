<p align="center">
  <img src="assets/nashdesk_logo.svg" width="96" alt="NashDesk Logo" />
</p>

# NashDesk v1.0.0

Ultra-low-latency native Wi-Fi LAN wireless second display turning an Android smartphone (**Xiaomi Redmi Note 14 Pro+ 5G**) into a full-bleed **`2712 × 1220 @ 120 Hz`** (landscape) / **`1220 × 2712 @ 120 Hz`** (portrait) extended monitor for **Windows 11**.

---

## Verified Hardware & Software Stack

- **Host:** Windows 11 (x64, native C++20 + MSVC), NVIDIA GeForce RTX 5050 Laptop GPU (`NVENC` HEVC 8-bit Full-Range BT.709, Ultra-Low-Latency) + DXGI Desktop Duplication + D3D11 Hardware Cursor compositing
- **Virtual Display:** [MTT Virtual Display Driver `26.12.3`](https://github.com/VirtualDisplay/Virtual-Display-Driver/releases/tag/26.12.3) (`Root\MttVDD`, `IddCx 1.11`, SignPath-signed), bound directly to the RTX 5050 for zero-copy capture/encode
- **Client:** Android 15 / HyperOS 2.0 (`arm64-v8a` ONLY), Kotlin + C++20 NDK (`AMediaCodec` `c2.qti.hevc.decoder.low_latency` → `SurfaceView`)

---

## Features

- **Full-Bleed 120 Hz Extended Display:** `2712 × 1220 @ 120 Hz` landscape and `1220 × 2712 @ 120 Hz` portrait with automatic orientation switching and `200%` Windows DPI scaling.
- **Zero-PIN LAN Auto-Connect:** mDNS discovery (`_nashdesk._tcp`) with manual IPv4 fallback and encrypted TCP control/input (`X25519` + `HKDF-SHA256` + `ChaCha20-Poly1305` via Mbed TLS 3.6.2).
- **Low-Latency UDP Video + PLI Recovery:** MTU-safe (`<= 1360 B`) UDP fragments, keyframe micro-pacing, damage-driven frame pacing, and automatic PLI/IDR self-healing + `DXGI_ERROR_ACCESS_LOST` recovery.
- **Direct 10-Finger Multi-Touch & Trackpad Mode:** Live `MONITORINFO`-mapped `InjectSyntheticPointerInput` (`PT_TOUCH`) plus an Overlay Pill toggle for **Trackpad Emulation** (1-finger move/tap/double-tap-drag, 2-finger right-click/scroll).
- **Bidirectional Clipboard Sync:** UTF-8 text and PNG image/snapshot sync (`FileProvider` + Windows `CF_DIB`/`"PNG"`) with echo-loop prevention.
- **Android Keyboard Forwarding & Overlay Pill:** Local IME bridge (`Unicode` + `Ctrl`/`Alt`/`Esc`/`Tab`/`Enter`/`Arrows`), live bitrate switcher (`15`–`80 Mbps`), telemetry HUD, and screen-off/autosleep prevention (`FLAG_KEEP_SCREEN_ON`, `PARTIAL_WAKE_LOCK`, `AutoDim` toggle).
- **Clean GPU Idle Lifecycle:** Virtual display automatically detaches on disconnect, sleep (`WM_POWERBROADCAST`), or host startup orphan recovery so the dGPU returns cleanly to idle.

---

## Repository Layout

- `shared-protocol/` — C++20 header/static protocol, crypto framing, UDP fragmenter/reassembler, and unit tests
- `host-windows/` — Windows 11 C++20 host engine, DXGI capture + HW cursor shader, NVENC HEVC encoder, virtual display & tray app
- `client-android/` — Android Gradle project (Kotlin UI + C++20 NDK `arm64-v8a` client)
- `scripts/` — PowerShell setup, firewall, VDD control, build, icon generation, and Wireless ADB deploy scripts
- `assets/` — Brand SVG, PNG, and multi-resolution Windows `.ico`

---

## Quick Start (Windows 11 + Android)

1. **Install & Configure Virtual Display Driver (`26.12.3`) & Firewall (Admin PowerShell):**
   ```powershell
   .\scripts\setup-vdd.ps1
   .\scripts\setup-firewall.ps1
   ```
2. **Build Windows Host & Register Elevated Tray Task:**
   ```powershell
   .\scripts\build-host.ps1
   # Run once as Administrator:
   .\scripts\register-elevated-task.ps1
   schtasks /run /tn NashDeskHostElevated
   ```
3. **Build & Deploy Android APK (`arm64-v8a` only) via Wireless ADB:**
   ```powershell
   .\scripts\build-android.ps1 -Variant Release
   .\scripts\deploy-android.ps1 -Target "<PHONE_IP>:<ADB_PORT>" -Variant Release
   ```
4. **Launch:** Open **NashDesk** on Android; it discovers your laptop over Wi-Fi and extends your desktop automatically.

---

## Running Protocol Unit Tests & Headless Host Benchmark

```powershell
# Shared-protocol unit tests
cmake -S shared-protocol -B build-protocol -DNASHDESK_PROTOCOL_BUILD_TESTS=ON
cmake --build build-protocol --config Release
ctest --test-dir build-protocol -C Release --output-on-failure

# Windows host 120-frame headless DXGI+NVENC benchmark (host tray closed)
.\build-host-release\nashdesk_host.exe --benchmark-headless
```
