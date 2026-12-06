# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Vanetza und die Bibliotheken ohne Pi-Abhängigkeiten – eingebunden von src/CMakeLists.txt und vom
# NDK-Build der App (android/app/src/main/cpp). Erwartet VANETZA_SOURCE_DIR; Optionen von Vanetza
# wie VANETZA_WITH_OPENSSL setzt der Aufrufer vorher.

set(CITSBIKE_SOURCE_DIR ${CMAKE_CURRENT_LIST_DIR})
set(CITSBIKE_WARNINGS -Wall -Wextra -Wpedantic)

if(NOT EXISTS "${VANETZA_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "VANETZA_SOURCE_DIR zeigt nicht auf einen Vanetza-Checkout: '${VANETZA_SOURCE_DIR}'")
endif()

# Keine C++20-Module im Projekt: Ohne das scannt CMake jede Datei von Vanetza danach
# (Vanetza setzt seine Policies bis 3.31, CMP0155 greift dort)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

# Vanetza als Unterprojekt (statisch), ohne dessen Tools/Tests
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_SOCKTAP OFF CACHE BOOL "" FORCE)
add_subdirectory(${VANETZA_SOURCE_DIR} vanetza EXCLUDE_FROM_ALL)

# Asio (nur Header) für die Engine; die Ziele aus Vanetzas find_package sind hier nicht sichtbar
find_package(Boost 1.83 REQUIRED CONFIG)
find_package(Threads REQUIRED)
find_package(ZLIB REQUIRED)

# --- Kernlogik ohne Vanetza (unit-testbar) ---
add_library(citsbike-core STATIC
    ${CITSBIKE_SOURCE_DIR}/core/btp_port_counter.cpp
    ${CITSBIKE_SOURCE_DIR}/core/cam_sender.cpp
    ${CITSBIKE_SOURCE_DIR}/core/collision_assessor.cpp
    ${CITSBIKE_SOURCE_DIR}/core/crc32.cpp
    ${CITSBIKE_SOURCE_DIR}/core/crossing_announcer.cpp
    ${CITSBIKE_SOURCE_DIR}/core/dot11_frame.cpp
    ${CITSBIKE_SOURCE_DIR}/core/ego_report.cpp
    ${CITSBIKE_SOURCE_DIR}/core/event_generator.cpp
    ${CITSBIKE_SOURCE_DIR}/core/geo.cpp
    ${CITSBIKE_SOURCE_DIR}/core/observations.cpp
    ${CITSBIKE_SOURCE_DIR}/core/signal_announcer.cpp
    ${CITSBIKE_SOURCE_DIR}/core/situation_tracker.cpp
    ${CITSBIKE_SOURCE_DIR}/core/traffic_light_tracker.cpp
    ${CITSBIKE_SOURCE_DIR}/core/usb_stream.cpp
)
target_include_directories(citsbike-core PUBLIC ${CITSBIKE_SOURCE_DIR}/core)
target_compile_options(citsbike-core PRIVATE ${CITSBIKE_WARNINGS})

# --- ASN.1-Dekodierung via Vanetza ---
add_library(citsbike-v2x STATIC
    ${CITSBIKE_SOURCE_DIR}/v2x/cam_encoder.cpp
    ${CITSBIKE_SOURCE_DIR}/v2x/message_decoder.cpp
)
target_include_directories(citsbike-v2x PUBLIC ${CITSBIKE_SOURCE_DIR}/v2x)
target_link_libraries(citsbike-v2x PUBLIC citsbike-core vanetza)
target_compile_options(citsbike-v2x PRIVATE ${CITSBIKE_WARNINGS})

# --- Offline-Straßenkarte (dieselbe Datei wie in der App) ---
add_library(citsbike-map STATIC
    ${CITSBIKE_SOURCE_DIR}/map/junction_advisor.cpp
    ${CITSBIKE_SOURCE_DIR}/map/road_map.cpp
    ${CITSBIKE_SOURCE_DIR}/map/road_map_set.cpp
)
target_include_directories(citsbike-map PUBLIC ${CITSBIKE_SOURCE_DIR}/map)
target_link_libraries(citsbike-map PUBLIC citsbike-core ZLIB::ZLIB)
target_compile_options(citsbike-map PRIVATE ${CITSBIKE_WARNINGS})

# --- CBOR-Protokoll zur App, ohne Boost.JSON und OpenSSL ---
add_library(citsbike-protocol-cbor STATIC
    ${CITSBIKE_SOURCE_DIR}/protocol/cbor.cpp
    ${CITSBIKE_SOURCE_DIR}/protocol/map_order.cpp
    ${CITSBIKE_SOURCE_DIR}/protocol/message_cbor.cpp
)
target_include_directories(citsbike-protocol-cbor PUBLIC ${CITSBIKE_SOURCE_DIR}/protocol)
target_link_libraries(citsbike-protocol-cbor PUBLIC citsbike-core)
target_compile_options(citsbike-protocol-cbor PRIVATE ${CITSBIKE_WARNINGS})

# --- Empfangsweg, Bewertung und Verteilung wie in its-rx, ohne gpsd, BlueZ und HTTP ---
add_library(citsbike-engine STATIC
    ${CITSBIKE_SOURCE_DIR}/engine/cbor_client_session.cpp
    ${CITSBIKE_SOURCE_DIR}/engine/ego_source.cpp
    ${CITSBIKE_SOURCE_DIR}/engine/esp_link.cpp
    ${CITSBIKE_SOURCE_DIR}/engine/its_receiver.cpp
    ${CITSBIKE_SOURCE_DIR}/engine/its_transmitter.cpp
    ${CITSBIKE_SOURCE_DIR}/engine/receiver_engine.cpp
    ${CITSBIKE_SOURCE_DIR}/engine/receiver_wiring.cpp
    ${CITSBIKE_SOURCE_DIR}/engine/situation_publisher.cpp
    ${CITSBIKE_SOURCE_DIR}/engine/time_trigger.cpp
)
target_include_directories(citsbike-engine PUBLIC ${CITSBIKE_SOURCE_DIR}/engine)
target_link_libraries(citsbike-engine PUBLIC citsbike-v2x citsbike-map citsbike-protocol-cbor Boost::headers Threads::Threads)
target_compile_options(citsbike-engine PRIVATE ${CITSBIKE_WARNINGS})
