cmake_minimum_required(VERSION 3.22)
project(nashdesk_host VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT WIN32)
    message(FATAL_ERROR "host-windows must be built natively on Windows.")
endif()

include(FetchContent)

# Shared protocol (header + crypto + UDP fragmenter/reassembler)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../shared-protocol ${CMAKE_CURRENT_BINARY_DIR}/shared-protocol)

# MIT-licensed nv-codec-headers (n13.0.19.0 matches NVIDIA 582.05 NVENC 13.0 ABI)
FetchContent_Declare(
    nv_codec_headers
    GIT_REPOSITORY https://github.com/FFmpeg/nv-codec-headers.git
    GIT_TAG n13.0.19.0
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(nv_codec_headers)

add_executable(nashdesk_host WIN32
    src/main.cpp
    src/virtual_display.cpp
    src/dxgi_capture.cpp
    src/nvenc_encoder.cpp
    src/pairing_store.cpp
    src/input_injector.cpp
    src/mdns_advertiser.cpp
    src/udp_sender.cpp
    src/host_session.cpp
    src/tray_app.cpp
    src/clipboard_sync.cpp
    src/resource.rc
)

target_include_directories(nashdesk_host PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${nv_codec_headers_SOURCE_DIR}/include
)

target_compile_definitions(nashdesk_host PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE
    _WIN32_WINNT=0x0A00
    NTDDI_VERSION=0x0A00000C
)

target_link_libraries(nashdesk_host PRIVATE
    nashdesk::protocol
    d3d11
    dxgi
    d3dcompiler
    ws2_32
    iphlpapi
    dnsapi
    setupapi
    cfgmgr32
    user32
    gdi32
    gdiplus
    shell32
    advapi32
    ole32
    shlwapi
    winmm
)

target_compile_options(nashdesk_host PRIVATE /W4 /permissive- /EHsc)
set_target_properties(nashdesk_host PROPERTIES
    WIN32_EXECUTABLE TRUE
)
