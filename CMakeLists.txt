cmake_minimum_required(VERSION 3.14)
project(memory_pool CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ── macOS: 确保使用最新 SDK 的 libc++ 头文件 ─────────
if(APPLE)
    execute_process(
        COMMAND xcrun --sdk macosx --show-sdk-path
        OUTPUT_VARIABLE MACOS_SDK_PATH
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    include_directories(SYSTEM "${MACOS_SDK_PATH}/usr/include/c++/v1")
endif()

# ── 头文件目录 ────────────────────────────────────────
include_directories(include)

# ── 查找系统安装的 GoogleTest ─────────────────────────
find_package(GTest REQUIRED)

enable_testing()

# ── 单元测试可执行文件 ────────────────────────────────
add_executable(test_mempool
    tests/test_mempool.cpp
)

target_link_libraries(test_mempool
    PRIVATE
    GTest::gtest_main
)

include(GoogleTest)
gtest_discover_tests(test_mempool)
