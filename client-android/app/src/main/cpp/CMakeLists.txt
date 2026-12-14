cmake_minimum_required(VERSION 3.22)
project(nashdesk_client_native LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Reuse already-cloned Mbed TLS source if present in host build tree to avoid redundant network clone
set(_host_mbedtls "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../build-host-release/_deps/mbedtls-src")
if(EXISTS "${_host_mbedtls}/CMakeLists.txt")
    set(FETCHCONTENT_SOURCE_DIR_MBEDTLS "${_host_mbedtls}" CACHE PATH "" FORCE)
endif()

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../../../../shared-protocol shared-protocol-build)

add_library(nashdesk_client SHARED
    native_client.cpp
    jni_bridge.cpp
)

target_include_directories(nashdesk_client PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(nashdesk_client PRIVATE
    nashdesk::protocol
    mediandk
    android
    log
)

target_compile_options(nashdesk_client PRIVATE -Wall -Wextra -Wno-unused-parameter)
