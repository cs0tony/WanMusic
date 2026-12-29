# SPDX-License-Identifier: Apache-2.0
# Inspect the actual executable, including copied bundles without a build tree.
cmake_minimum_required(VERSION 3.22)
if(NOT EXISTS "${WANMUSIC_BINARY}" OR IS_DIRECTORY "${WANMUSIC_BINARY}")
    message(FATAL_ERROR "Missing desktop executable: ${WANMUSIC_BINARY}")
endif()
file(STRINGS "${WANMUSIC_BINARY}" test_marker
    LENGTH_MINIMUM 12 LIMIT_COUNT 1
    REGEX "WANMUSIC_(SHELL|PC43|LIFE116)_DRIVER|WANMUSIC_TEST_HOTKEYS|--ipc-self-test|--self-check")
if(test_marker)
    message(FATAL_ERROR "Cannot package a test executable. Rebuild with WANMUSIC_ENABLE_UI_TESTS=OFF.")
endif()
