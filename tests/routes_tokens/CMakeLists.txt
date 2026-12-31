# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(routes_tokens)

target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../src)
# Size the client context's URL and header fields without building the server.
target_compile_definitions(app PRIVATE
			   CONFIG_HTTP_SERVER=1
			   CONFIG_HTTP_SERVER_CLIENT_BUFFER_SIZE=256
			   CONFIG_HTTP_SERVER_MAX_STREAMS=1
			   CONFIG_HTTP_SERVER_MAX_CONTENT_TYPE_LENGTH=64
			   CONFIG_HTTP_SERVER_MAX_URL_LENGTH=256
			   CONFIG_HTTP_SERVER_MAX_HEADER_LEN=256
			   CONFIG_HTTP_SERVER_HUFFMAN_DECODE_BUFFER_SIZE=256
			   CONFIG_HTTP_SERVER_CAPTURE_HEADERS=1
			   CONFIG_HTTP_SERVER_CAPTURE_HEADER_COUNT=4
			   CONFIG_HTTP_SERVER_CAPTURE_HEADER_BUFFER_SIZE=512)
target_sources(app PRIVATE src/main.c ../../src/http/api_token.c ../../src/http/auth.c
			   ../../src/http/cookie.c ../../src/http/session.c
			   ../../src/http/routes/routes_tokens.c)
# Twister makes warnings errors. The firmware build warns about the first, and gets
# stdio.h for session.c through another header.
set_source_files_properties(../../src/http/api_token.c PROPERTIES
			    COMPILE_OPTIONS "-Wno-unused-variable")
set_source_files_properties(../../src/http/session.c PROPERTIES
			    COMPILE_OPTIONS "-include;stdio.h")
