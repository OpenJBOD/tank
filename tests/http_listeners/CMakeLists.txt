# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(http_listeners)

# certificate.h embeds these. An HTTPS listener needs a certificate that parses.
foreach(der server_cert.der server_privkey.der)
  generate_inc_file_for_target(app
    ${ZEPHYR_BASE}/samples/net/sockets/http_server/src/certs/${der}
    ${ZEPHYR_BINARY_DIR}/include/generated/${der}.inc)
endforeach()

target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../src)
target_compile_definitions(app PRIVATE CONFIG_NET_HTTP_SERVICE=1 CONFIG_NET_HTTPS_SERVICE=1
			   CONFIG_NET_HTTPS_SERVER_SERVICE_PORT=443)
target_sources(app PRIVATE src/main.c ../../src/http/router.c ../../src/http/server_control.c)
# The server is stopped through an eventfd. Zephyr leaves its own out of builds that use the
# host C library, and the host's does not work with Zephyr sockets.
target_sources(app PRIVATE ${ZEPHYR_BASE}/lib/posix/eventfd/eventfd.c)
zephyr_linker_sources(SECTIONS ../../sections-rom.ld)
