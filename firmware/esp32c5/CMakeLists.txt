# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Pedalfunk-Empfänger auf dem ESP32-C5 (docs/esp32.md). Bauen: docker compose run --rm build-firmware

cmake_minimum_required(VERSION 3.22)

# Versionsnummer nur in main/version.h
file(STRINGS ${CMAKE_CURRENT_LIST_DIR}/main/version.h version_lines REGEX "#define FIRMWARE_VERSION_(MAJOR|MINOR|PATCH) ")
foreach(line IN LISTS version_lines)
    string(REGEX MATCH "FIRMWARE_VERSION_([A-Z]+) ([0-9]+)" _ "${line}")
    set(version_${CMAKE_MATCH_1} ${CMAKE_MATCH_2})
endforeach()
set(PROJECT_VER "${version_MAJOR}.${version_MINOR}.${version_PATCH}")

# Nur main und was es braucht – sonst baut ESP-IDF alle Komponenten mit (TLS, Thread …)
set(COMPONENTS main)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(pedalfunk-esp32c5)
