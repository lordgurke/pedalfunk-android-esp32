# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Native Bibliothek der App (docs/plan-esp32.md, Stufe 4): derselbe C++-Code wie its-rx auf dem Pi.
# Pfade und Abhängigkeiten liefert Gradle aus der Umgebung des Containers build-android.

cmake_minimum_required(VERSION 3.20)
project(itsengine LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

foreach(_path_variable CITSBIKE_SOURCE_DIR VANETZA_SOURCE_DIR ANDROID_DEPS_DIR)
    if(NOT IS_DIRECTORY "${${_path_variable}}")
        message(FATAL_ERROR "${_path_variable} fehlt oder ist kein Verzeichnis: '${${_path_variable}}' (Build im Container build-android)")
    endif()
endforeach()

# Boost, GeographicLib und OpenSSL, vorgebaut je ABI (docker/android/build-native-deps.sh)
list(APPEND CMAKE_FIND_ROOT_PATH "${ANDROID_DEPS_DIR}/${ANDROID_ABI}")

# Vanetza wie auf dem Pi. OpenSSL liefert nur SHA-256/384 (ohne geht die Security-Komponente nicht),
# Signaturen prüft auch its-rx nicht. Crypto++ bleibt draußen.
set(VANETZA_WITH_CRYPTOPP OFF CACHE BOOL "" FORCE)
set(VANETZA_WITH_OPENSSL ON CACHE BOOL "" FORCE)
include(${CITSBIKE_SOURCE_DIR}/libraries.cmake)
# asn1c erkennt Bionic nicht und fiele auf _timezone zurück.
# Bionic hat tm_gmtoff und timegm() wie glibc.
target_compile_definitions(asn1_support PRIVATE HAVE_TM_GMTOFF)

add_library(itsengine SHARED
    jni_bridge.cpp
)
target_include_directories(itsengine PRIVATE ${CITSBIKE_SOURCE_DIR}/tests/fixtures)
target_link_libraries(itsengine PRIVATE citsbike-engine)
target_compile_options(itsengine PRIVATE ${CITSBIKE_WARNINGS})
# Nur die JNI-Funktionen exportieren,
# damit der Linker Ungenutztes aus Vanetza und OpenSSL verwerfen kann
set_target_properties(itsengine PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
target_link_options(itsengine PRIVATE -Wl,--exclude-libs,ALL -Wl,--gc-sections)
