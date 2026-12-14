cmake_minimum_required(VERSION 3.22)
project(nashdesk_shared_protocol VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)

# Fetch Mbed TLS 3.6.2 LTS (self-contained CMake build; provides X25519, HKDF-SHA256, ChaCha20-Poly1305)
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    mbedtls
    GIT_REPOSITORY https://github.com/Mbed-TLS/mbedtls.git
    GIT_TAG v3.6.2
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(mbedtls)

add_library(nashdesk_protocol STATIC
    src/crypto.cpp
    src/udp_fragmenter.cpp
    src/udp_reassembler.cpp
)
add_library(nashdesk::protocol ALIAS nashdesk_protocol)

target_include_directories(nashdesk_protocol PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(nashdesk_protocol PUBLIC
    mbedcrypto
)

target_compile_features(nashdesk_protocol PUBLIC cxx_std_20)

if(MSVC)
    target_compile_options(nashdesk_protocol PRIVATE /W4 /WX /permissive-)
else()
    target_compile_options(nashdesk_protocol PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

option(NASHDESK_PROTOCOL_BUILD_TESTS "Build shared-protocol unit tests" OFF)
if(NASHDESK_PROTOCOL_BUILD_TESTS)
    enable_testing()
    add_executable(nashdesk_protocol_tests
        tests/protocol_tests.cpp
    )
    target_link_libraries(nashdesk_protocol_tests PRIVATE nashdesk::protocol)
    if(MSVC)
        target_compile_options(nashdesk_protocol_tests PRIVATE /W4 /WX /permissive-)
    else()
        target_compile_options(nashdesk_protocol_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    add_test(NAME nashdesk_protocol_tests COMMAND nashdesk_protocol_tests)
endif()
