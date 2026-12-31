# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(settings_recovery)

target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../src)
target_sources(app PRIVATE src/main.c ../../src/settings.c
			   ../../src/http/routes/routes_reset.c)
# The test cuts the power inside fs_rename().
target_link_options(app PUBLIC -Wl,--wrap=fs_rename -Wl,--wrap=fs_unlink)
