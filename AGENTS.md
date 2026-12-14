# NashDesk v1 — Architecture Guardrails & Engineering Rules

## 1. Mission & Locked Scope

**NashDesk v1** is a custom, ultra-low-latency, native Wi-Fi LAN screen extension system turning a **Xiaomi Redmi Note 14 Pro+ 5G** into a native full-bleed **`2712 × 1220 @ 120 Hz`** secondary monitor for a **Windows 11** laptop.

### In Scope (v1 + v2 Expansion)
- Wi-Fi LAN-only transport (mDNS auto-discovery + manual IPv4 fallback).
- Full-bleed `2712 × 1220 @ 120 Hz` (landscape) & `1220 × 2712 @ 120 Hz` (portrait) extended display via **MTT Virtual Display Driver `26.12.3`** (`IddCx 1.11`) explicitly bound to the **NVIDIA GeForce RTX 5050 Laptop GPU**, with automatic portrait/landscape rotation.
- Zero-copy GPU capture (**DXGI Desktop Duplication** + **D3D11 Hardware Cursor** compositing) → **NVENC HEVC 8-bit 4:2:0** (`NV_ENC_TUNING_INFO_ULTRA_LOW_LATENCY`, Full-Range BT.709, conformance crop) → UDP micro-paced streaming.
- Hardware decode on Android via native C++20 NDK **`AMediaCodec`** (`KEY_LOW_LATENCY = 1`, Full-Range BT.709) directly to **`SurfaceView`** (`ANativeWindow`).
- Zero-PIN LAN auto-connect (`AuthMode::AutoTrust`) + optional PIN/token pairing, X25519 + HKDF-SHA256 + ChaCha20-Poly1305 encrypted TCP control/input session, and unencrypted low-latency UDP video with PLI/IDR self-healing.
- **Direct Multi-Touch** (up to 10 pointers) mapped dynamically to the virtual monitor's live Windows `MONITORINFO` rectangle via `InjectSyntheticPointerInput`, plus toggleable **Trackpad Emulation Mode** (`SendInput` relative cursor, clicks, 2-finger scroll).
- **Android Keyboard Forwarding** (Unicode UTF-8 + special keys/modifiers) injected via `SendInput`.
- **Bidirectional Clipboard Sync** (UTF-8 text Windows ↔ Android with echo-loop prevention).
- **Screen-Off / Autosleep Prevention** (`FLAG_KEEP_SCREEN_ON`, `SurfaceView.keepScreenOn`, `PARTIAL_WAKE_LOCK`, `AutoDim` default OFF).
- Collapsible draggable **Overlay Pill** (HUD, bitrate `15–80 Mbps` [default `40`], Touch/Trackpad toggle, keyboard trigger + modifier bar, auto-dim toggle, disconnect).

### Explicitly Out of Scope (Do Not Implement)
- USB wired / ADB-tunneled video streaming
- Audio redirection
- WSL or Docker builds (Native Windows 11 ONLY)

---

## 2. Verified Hardware & Toolchain Baseline

### Host Machine (Windows 11 Laptop)
- **Model:** Lenovo Legion 5 15AHP10 (`83M0`)
- **OS:** Windows 11 Home Single Language 64-bit (`Version 10.0.26300`, `Build 26300`)
- **CPU / RAM:** AMD Ryzen 7 260 (8C/16T), 24 GiB DDR5-5600
- **dGPU (Target Encoder & Virtual Display Adapter):** NVIDIA GeForce RTX 5050 Laptop GPU (`PCI\VEN_10DE&DEV_2D98`, PCI Bus `00000000:01:00.0`, Driver `582.05` / `32.0.15.8205`, `nvEncodeAPI64.dll` verified in `C:\Windows\System32`)
- **iGPU:** AMD Radeon 780M (`PCI\VEN_1002&DEV_1900`, drives internal `2560 × 1600 @ 165 Hz` panel)
- **Network:** MediaTek Wi-Fi 7 MT7925
- **Display Driver Baseline:** No orphaned GlideX virtual display devices (`oem17.inf` RTX 5050 + `oem77.inf` Radeon 780M only). *Note: phantom `ROOT\UNKNOWN\0000` Error Code 10 exists for USB ADB; always use Wireless ADB.*

### Host Toolchains
- **MSVC / CMake / Ninja:** Visual Studio Enterprise 2026 (`18.13.12503.80`, instance `a1555a32`) at `C:\Program Files\Microsoft Visual Studio\2026\Enterprise`
  - MSVC Toolset: `14.52.37025` (`x64`)
  - Windows 11 SDK: `10.0.26100.0`
  - CMake: `4.3.1-msvc1` (`Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe`)
  - Ninja: `1.13.2` (`Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe`)
- **Java:** `C:\Program Files\Android\openjdk\jdk-21.0.13.1` (OpenJDK `21.0.13.1+2-LTS`). *Note: host `JAVA_HOME` may point to stale `jdk-21.0.8`; scripts must explicitly verify/override `JAVA_HOME` to `jdk-21.0.13.1`.*
- **Android SDK:** `C:\Program Files (x86)\Android\android-sdk` (writable; configured via `client-android/local.properties`, never hardcode user secrets).

### Client Device (Android Phone)
- **Model:** Xiaomi Redmi Note 14 Pro+ 5G (`24115RA8EG`, `amethyst_global`)
- **OS:** Android 15 (API 35), Xiaomi HyperOS 2.0 (`OS2.0.2.0.VOPMIXM`), Locked Bootloader
- **SoC / GPU / RAM:** Qualcomm Snapdragon 7s Gen 3 (`SM7635`), Adreno 810, 12 GB RAM
- **CRITICAL ABI CONSTRAINT:** **`arm64-v8a` ONLY** (`ro.product.cpu.abilist32` is empty). Never build, link, or bundle 32-bit (`armeabi-v7a` / `x86`) native libraries.
- **Display:** 6.67" Curved AMOLED, `1220 × 2712` px (`480` dpi), `60 / 90 / 120 Hz`, `104 px` top-center punch-hole cutout, `104 px` corner radius.
- **Wireless ADB:** mDNS service `_adb-tls-connect._tcp`, GUID `adb-6279e171-XhVxrx` (ephemeral dynamic port; never hardcode `IP:PORT` across sessions; prompt user if mDNS is blocked).

---

## 3. Monorepo Layout & Responsibility Boundaries

- `shared-protocol/` — C++20 header-only (plus minimal CMake library/tests) wire protocol: fixed-width little-endian binary structs, `codec_id` (`0x01 = HEVC_8BIT`), X25519 + HKDF + AEAD framing (`libsodium` or `mbedTLS`), UDP fragmentation/reassembly, PLI/IDR, touch, and keyboard packets.
- `host-windows/` — C++20 MSVC + CMake Windows host engine (`nv-codec-headers` `n13.1.x` + dynamic `nvEncodeAPI64.dll`), DXGI duplication + D3D11 hardware cursor shader, NVENC HEVC encoder, micro-paced UDP sender, encrypted TCP server, `InjectSyntheticPointerInput`, `SendInput`, mDNS advertisement, MTT VDD lifecycle & orphan cleanup, `WM_POWERBROADCAST` sleep handler, and Win32 System Tray UI.
- `client-android/` — Gradle + Kotlin + C++20 NDK (`arm64-v8a` ONLY) Android app (`compileSdk 35/36`, `targetSdk 35`, `minSdk 33`). Native UDP RX, reassembly, PLI, `AMediaCodec` → `SurfaceView`, full-bleed `120 Hz` HyperOS handling, `WIFI_MODE_FULL_LOW_LATENCY`, `FLAG_KEEP_SCREEN_ON` + idle auto-dim, 10-finger touch forwarding, and draggable Overlay Pill.
- `scripts/` — PowerShell (`pwsh`) scripts for environment checks, firewall rules, MTT VDD setup/attach/detach, builds, Wireless ADB deploy, and diagnostics.

---

## 4. Coding & Safety Guardrails

1. **Strict Phase Execution:** Execute `Phase 0` → `Phase 5` sequentially. Verify every gate before proceeding.
2. **Driver Safety Gate:** Never install or modify Windows drivers without first creating/verifying a Windows System Restore point, presenting exact release URLs/commands, and receiving explicit user confirmation.
3. **MTT VDD Pinning & Identity:** Pin strictly to **GitHub Release `26.12.3`** (`IddCx 1.11`, SignPath-signed). Never use WinGet `25.7.23`. Always identify the virtual display by adapter/monitor device identity, never by hardcoded monitor index.
4. **Zero-Copy & Same-GPU Rule:** Bind DXGI Desktop Duplication and NVENC to the **RTX 5050** (`00000000:01:00.0`) adapter matching the MTT VDD output.
5. **1220 Alignment Rule:** `2712` is mod-8 aligned; `1220` is mod-4 aligned. Explicitly configure NVENC HEVC conformance window cropping (`2720 × 1232` coded → `2712 × 1220` active) and Full-Range (`0–255`) BT.709 VUI.
6. **MTU & Burst Protection:** Cap UDP video fragments at `1200–1380` bytes. Micro-pace IDR keyframes over `~1–2 ms`.
7. **Orphan & Power Safety:** Cleanly detach the virtual monitor on disconnect, on `WM_POWERBROADCAST` suspend, and on host startup if an orphaned virtual display from a crash is detected.
8. **Shared Protocol Parity:** Both `host-windows` and `client-android` must compile against the exact same `shared-protocol/` headers. Use `static_assert` on struct sizes and alignments.
9. **No Secrets in Git:** Never commit paired tokens, private keys, or user-specific local paths (`local.properties` must be `.gitignore`d).
10. **Clean C++20:** Warnings treated seriously (`/W4` on MSVC, `-Wall -Wextra` on Clang/NDK), RAII for all COM/DXGI/NVENC/Win32/socket/NDK handles, no raw owning pointers.
