# NashDesk v1 — Phased Execution Plan & Verification Log

Last Updated: 2026-12-14

---

## Phase 6: v2 Feature Expansion (Clipboard, Auto-Rotation, Trackpad, Screen-On)
- [x] Update `C:\VirtualDisplayDriver\vdd_settings.xml` + `scripts/setup-vdd.ps1` to expose both `2712×1220 @ 120 Hz` (landscape) and `1220×2712 @ 120 Hz` (portrait).
- [x] Extend `shared-protocol/` with `ClipboardSync` (text + PNG snapshot), `SetOrientation` / `VideoConfigChanged`, and `MouseInput` packets + unit tests (`ctest`: `nashdesk_protocol_tests` 1/1 passed).
- [x] Implement Windows host bidirectional clipboard listener (`WM_CLIPBOARDUPDATE`, UTF-8 text + GDI+ PNG / bottom-up `CF_DIB`), dynamic orientation switch (VDD + DXGI + NVENC), and relative trackpad `SendInput` (`INPUT_MOUSE`).
- [x] Implement Android client bidirectional clipboard sync (`FileProvider` `snapshot.png` + text with echo-loop guard), `fullUser` auto-rotation + `AMediaCodec` reconfiguration with surface-race retry, Touch/Trackpad mode toggle in Overlay Pill, and hardened screen-off/autosleep prevention (`FLAG_KEEP_SCREEN_ON`, `SurfaceView.keepScreenOn`, `PARTIAL_WAKE_LOCK`, `AutoDim: OFF`).
- [x] Verified all 4 features live over Wi-Fi LAN between Legion 5 (`192.168.0.13`) and Redmi Note 14 Pro+ 5G (`192.168.0.8:40261`):
  - **Screen-Off Prevention:** `mHoldingDisplaySuspendBlocker=true`, `PARTIAL_WAKE_LOCK 'NashDesk:StreamWakeLock'` active while streaming, `AutoDim: OFF`.
  - **Bidirectional Clipboard (Text + PNG):** Windows → Phone text (`21 B`) & `320×180` PNG (`1055 B` -> `cache/clipboard/snapshot.png`); Phone → Windows text (`[FromPhone-Text-v2]`) & `240×160` PNG (`ContainsImage=True`, `GetImage=True`, `CF_DIB=240x160`).
  - **Trackpad Emulation:** Cursor snapped onto virtual display `(4465, 678)` and moved relatively on swipe to `(4770, 1119)`, delta `(305, 441)`.
  - **Portrait ↔ Landscape Auto-Rotation:** Live switch `1220×2712 @ 120 Hz` → `2712×1220 @ 120 Hz` (`VideoConfigChanged` + `c2.qti.hevc.decoder.low_latency` reconfig, up to `105 FPS` damage-driven decode, `enc_us` `2.87–7.29 ms`, `dec_us` `9.08–16.63 ms`), followed by clean disconnect (`Disabled Root\MttVDD.`) returning RTX 5050 to `2 %`, `116 MiB`.

---

## Phase 0: Environment, Toolchain & Live Device Audit (No System Changes)
- [x] Create `D:\GitHub\nas-tools\NashDesk`, `AGENTS.md`, and `PLAN.md`.
- [x] Audit VS 2026 Enterprise (`vswhere`) for MSVC x64 C++20, CMake, Ninja, Windows 11 SDK.
- [x] Audit `C:\Program Files (x86)\Android\android-sdk` for `platforms;android-35`, `build-tools`, `ndk`, `cmake`, and write permissions.
- [x] Verify `nvEncodeAPI64.dll` in `System32` and confirm no orphaned GlideX virtual display devices remain.
- [x] Connect to Redmi Note 14 Pro+ 5G via Wireless ADB (`192.168.0.8:40261`) and audit `dumpsys media.player` / `MediaCodecList` for Qualcomm hardware low-latency HEVC decoder component name and color/crop capabilities.

**Phase 0 Findings Log:**
- **VS 2026 Enterprise (`18.13.12503.80`, `a1555a32`):** Verified MSVC `14.52.37025`, CMake `4.3.1-msvc1`, Ninja `1.13.2`, Windows 11 SDK `10.0.26100.0` (all present).
- **Java:** `JAVA_HOME` in environment points to `C:\Program Files\Android\openjdk\jdk-21.0.8` (missing), while `C:\Program Files\Android\openjdk\jdk-21.0.13.1` (`21.0.13.1+2-LTS`) is actually installed.
- **Android SDK (`C:\Program Files (x86)\Android\android-sdk`):** Writable. Installed: `platform-tools` (`37.0.1`), `cmdline-tools;latest`, `platforms;android-36`, `build-tools;34.0.0`, `build-tools;37.0.0`. Installing `platforms;android-35`, `build-tools;35.0.1`, `ndk;28.2.13676358`, `cmake;3.31.6`.
- **NVENC & Display Drivers:** `C:\Windows\System32\nvEncodeAPI64.dll` present (`32.0.15.8205`, 1,057,512 bytes). Display devices: `NVIDIA GeForce RTX 5050 Laptop GPU` (`oem17.inf`) and `AMD Radeon(TM) 780M Graphics` (`oem77.inf`). Zero orphaned GlideX virtual display devices (`oem155.inf` `glidexsharedcam.inf` is only a Camera driver-store entry, not an active display).
- **Network:** Wi-Fi (`Nasha5G@unifi 2`) is `Private` profile, host IPv4 `192.168.0.13`.
- **Redmi Note 14 Pro+ 5G (`24115RA8EG`, `amethyst_global`, `192.168.0.8:40261`):**
  - ABI: `arm64-v8a` only (`abilist32` empty). Physical display: `1220x2712`, `480` dpi, modes: `id=1` (`120.00001 Hz`), `id=2` (`90.0 Hz`), `id=3` (`60.000004 Hz`).
  - Hardware HEVC decoders: `c2.qti.hevc.decoder.low_latency` (alias `OMX.qcom.video.decoder.hevc.low_latency`, `feature-low-latency`, `alignment=2x2`, `size-range=96x96-4096x4096`, `frame-rate-range=1-240`, `Surface` `0x7f000789`, `bitrate-range=1-30000000` advertised) and `c2.qti.hevc.decoder` (`bitrate-range=1-100000000`). Note: do not pass `KEY_BIT_RATE` on decoder `AMediaFormat` so `c2.qti.hevc.decoder.low_latency` accepts `40–80 Mbps` streams cleanly.

---

## Phase 1: Monorepo Scaffold & Shared Protocol (`shared-protocol/`)
- [x] Initialize Git repository (`.gitignore`, directory scaffold: `shared-protocol/`, `host-windows/`, `client-android/`, `scripts/`).
- [x] Implement C++20 binary wire protocol (`codec_id = 0x01` HEVC_8BIT, 6-digit PIN pairing + X25519/HKDF/AEAD session key exchange, encrypted TCP framing, MTU-safe `<=1380 B` UDP video fragmentation/reassembly, PLI/IDR request, bitrate control, 10-finger multi-touch, Unicode/VK keyboard packets).
- [x] Build & run native C++ unit tests verifying packet serialization, encryption round-trip, UDP fragmentation/reassembly, and missing-fragment PLI detection. (`ctest`: `nashdesk_protocol_tests` 1/1 passed in Release MSVC `/W4 /WX`.)

---

## Phase 2: Virtual Display Setup — MANDATORY SAFETY & CONFIRMATION GATE
- [x] **GATE:** Created fresh Windows System Restore point (`#139`, `NashDesk Pre-MTT-VDD 26.12.3`).
- [x] **GATE:** Obtained explicit user approval before installing MTT VDD `26.12.3`.
- [x] Installed MTT VDD `26.12.3` (`Root\MttVDD` -> `ROOT\DISPLAY\0000`, SignPath-signed `MttVDD.cat`), bound via `vdd_settings.xml` to `NVIDIA GeForce RTX 5050 Laptop GPU,1` (`VID=0x10DE DID=0x2D98`), configured `2712 × 1220 @ 120 Hz`.
- [x] Verified `scripts/vdd-control.ps1`: dynamic identity detection (`MTT1337` / `Root\MttVDD`, tested on `\\.\DISPLAY14` / `15` / `16`), auto-set `200%` DPI scaling, confirmed DXGI output on RTX 5050, and verified clean `Detach` returning RTX 5050 to idle (`0 %`, `0 MiB`).
- [x] Created and ran `scripts/setup-firewall.ps1` (Private profile: TCP `48200`, UDP `48201`, mDNS `5353/UDP`).

---

## Phase 3: Windows 11 Host Engine (`host-windows/`)
- [x] CMake + MSVC C++20 project with `nv-codec-headers` (`n13.0.19.0`, matching Driver `582.05` NVENC 13.0 ABI) and dynamic `nvEncodeAPI64.dll` loading.
- [x] DXGI Desktop Duplication + D3D11 Hardware Cursor compositing (`COLOR`, `MASKED_COLOR`, `MONOCHROME` HLSL shader) + `DXGI_ERROR_ACCESS_LOST` auto-recovery + damage-driven 120 FPS pacing.
- [x] NVENC HEVC Full-Range BT.709 Ultra-Low-Latency encoder (`2712 × 1220` with NVENC conformance crop), runtime bitrate (`15–80 Mbps`), forced IDR on PLI, UDP keyframe micro-pacing (`~1.5 ms`).
- [x] mDNS advertisement (`DnsServiceRegister`), 6-digit PIN pairing, encrypted TCP server (`X25519 + HKDF + ChaCha20-Poly1305`), `InjectSyntheticPointerInput` multi-touch (dynamic `MONITORINFO`), `SendInput` keyboard receiver, `WM_POWERBROADCAST` sleep detach, startup orphan cleanup, Win32 System Tray UI.
- [x] Verified clean Release x64 build (`nashdesk_host.exe`) & headless capture/encode benchmark at `2712 × 1220 @ 120 Hz` (`frames=120`, `avg_cap_us=1262`, `avg_enc_us=2761`, `max_udp_pkt=1360`, `vps=1 sps=1 pps=1`, clean VDD detach).

---

## Phase 4: Native Android Client (`client-android/`)
- [x] Configured Gradle + Kotlin + C++20 NDK (`arm64-v8a` ONLY) referencing `C:\Program Files (x86)\Android\android-sdk` in `local.properties` and OpenJDK `21.0.13.1`.
- [x] Implemented native C++20 UDP receiver, `UdpReassembler`, PLI trigger, and `AMediaCodec` (`c2.qti.hevc.decoder.low_latency`, `low-latency=1`, Full-Range BT.709) → `SurfaceView` (`ANativeWindow`).
- [x] Implemented mDNS (`NsdManager`) discovery + manual IP fallback, 6-digit PIN pairing UI, persistent token storage, full-bleed `120 Hz` HyperOS 2.0 mode locking, `WIFI_MODE_FULL_LOW_LATENCY`, `FLAG_KEEP_SCREEN_ON` + 5-min idle auto-dim, 10-finger touch forwarding, draggable Overlay Pill (HUD, bitrate selector, Android Keyboard Forwarding IME + modifier bar, idle auto-dim toggle, disconnect).
- [x] Built `app-debug.apk` cleanly (`lib/arm64-v8a/libnashdesk_client.so` + `libc++_shared.so` ONLY verified).
- [x] Installed `app-debug.apk` onto Redmi Note 14 Pro+ 5G (`192.168.0.8:40261`) via Wireless ADB (`Success`).

---

## Post-v1 Enhancement: Zero-PIN Auto-Connect
- [x] Added `AuthMode::AutoTrust` + `derive_auto_psk()` in `shared-protocol/` (`nashdesk_protocol_tests` 1/1 passed).
- [x] Updated `host-windows/` (`HostSession`, `TrayApp`) to accept LAN auto-connect without PIN while preserving X25519 + HKDF-SHA256 + ChaCha20-Poly1305 AEAD encryption, and added `AtLogOn` trigger to `scripts/register-elevated-task.ps1` (`NashDeskHostElevated`).
- [x] Updated `client-android/` (`MainActivity`, `StreamActivity`, `NativeClient`) to auto-discover `_nashdesk._tcp` and auto-connect straight into the `2712 × 1220 @ 120 Hz` second screen on launch (verified from fresh `pm clear` state with zero taps and zero PIN).

---

## Phase 5: End-to-End LAN Verification & Latency Tuning
- [x] Full pairing & 1-tap token reconnect streaming over Wi-Fi LAN (`NASH-LEGION` `192.168.0.13` ↔ Redmi Note 14 Pro+ 5G `192.168.0.8`, mDNS `_nashdesk._tcp` auto-discovery verified).
- [x] Verified `2712 × 1220 @ 120 Hz` full-bleed output (`videoSurface=[0,0][2712,1220]`, `renderFrameRate=120.00001`), Qualcomm `c2.qti.hevc.decoder.low_latency` `Rect crop(0, 0, 2711, 1219)` (zero green-bar artifacts), Full-Range BT.709 (`color-range=1`, `color-standard=1`, `color-transfer=3`).
- [x] Verified Direct Multi-Touch (`TOUCH_HIT #1 local=(348, 118)`) before and after relocating virtual display (`MoveY(0 -> 200)`).
- [x] Verified Android Keyboard Forwarding (Unicode text + Backspace + Enter -> `[NashDeskV1]`) and live bitrate switching (`40M -> 80M -> 40M`).
- [x] Verified `DXGI_ERROR_ACCESS_LOST` recovery (`60 Hz -> 120 Hz` live mode switch mid-stream, recovering to `120 FPS` with zero drop) and unit-tested PLI/IDR packet-loss recovery (`nashdesk_protocol_tests`).
- [x] Verified clean virtual monitor detachment on disconnect (`Disabled Root\MttVDD.`, RTX 5050 returning to `0 %, 0 MiB`).

### Measured Performance Log (Phase 5)
| Metric | Target | Measured | Notes |
|---|---:|---:|---|
| DXGI Capture + H-Cursor Composite | < 2.0 ms | **0.09–0.13 ms** (`92–131 µs`) | Steady-state GPU copy + HLSL cursor pass |
| NVENC HEVC Encode (40 Mbps) | < 3.0 ms | **2.40–2.82 ms** (`2397–2817 µs`) | RTX 5050 `P1` Ultra-Low-Latency Full-Range BT.709 |
| Android `AMediaCodec` Decode | < 4.0 ms | **11.2–13.1 ms** (`11228–13145 µs`) | `c2.qti.hevc.decoder.low_latency` `queueInput`→`dequeueOutput` end-to-end |
| End-to-End Sustained FPS | 120 FPS | **114–120 FPS** (host), **114 FPS** (Android RX/Dec) | Peak `120 FPS` on host post-recovery; `114 FPS` sustained over Wi-Fi LAN |
