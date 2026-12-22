# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(routes_abort)

target_include_directories(app PRIVATE src ${CMAKE_CURRENT_SOURCE_DIR}/../../src)
target_sources(app PRIVATE
  src/stubs.c
  src/eventfd_native.c
  src/route.c
  src/server.c
  ../../src/http/auth.c
  ../../src/http/cookie.c
  ../../src/http/headers.c
  ../../src/http/routes/routes_settings.c
  ../../src/http/routes/routes_users.c
  ../../src/firmware_update.c
  ../../src/http/routes/routes_auth.c
  ../../src/http/routes/routes_certificates.c
  ../../src/http/routes/routes_core.c
  ../../src/http/routes/routes_environment.c
  ../../src/http/routes/routes_reset.c
  ../../src/http/routes/routes_tokens.c
)

# Restore and firmware upload: stubbed storage, and no reboot gets scheduled.
target_compile_definitions(app PRIVATE
  CONFIG_SETTINGS_FILE_PATH="/settings/settings.dat"
  CONFIG_IMG_BLOCK_BUF_SIZE=512)
set_source_files_properties(../../src/firmware_update.c ../../src/http/routes/routes_reset.c
  PROPERTIES COMPILE_DEFINITIONS k_work_schedule=stub_work_schedule)

zephyr_linker_sources(SECTIONS sections-rom.ld)
zephyr_iterable_section(NAME http_resource_desc_test_service KVMA RAM_REGION GROUP RODATA_REGION)
