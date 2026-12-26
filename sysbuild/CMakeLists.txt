# SPDX-License-Identifier: Apache-2.0
# Sysbuild 入口。自定义板在仓库根 boards/；应用 CMakeLists.txt 里的 BOARD_ROOT
# 对 sysbuild 不可见，必须在这里追加，MCUboot 与主应用才能解析 esp32c6_devkitm。

list(APPEND BOARD_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)

find_package(Sysbuild REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(sysbuild LANGUAGES)
