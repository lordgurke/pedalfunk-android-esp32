# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20)
project(cits-bicycle VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(CITSBIKE_BUILD_TESTS "Unit-Tests bauen" OFF)
option(CITSBIKE_BUILD_SIM "Simulator its-sim bauen" ON)
set(VANETZA_SOURCE_DIR "$ENV{VANETZA_SOURCE_DIR}" CACHE PATH "Quellverzeichnis von Vanetza")

# Vanetza, Kern, Dekodierung, Karte, CBOR-Protokoll und Engine – gemeinsam mit dem NDK-Build der App
include(libraries.cmake)

find_package(Boost 1.83 REQUIRED COMPONENTS program_options json CONFIG)
find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBGPS REQUIRED IMPORTED_TARGET libgps)

# --- Protokoll zwischen its-rx und Clients: JSON (Anzeige), Anmeldung und Paketaufteilung (BLE) ---
find_package(OpenSSL REQUIRED)
add_library(citsbike-protocol STATIC
    protocol/challenge_auth.cpp
    protocol/fragmentation.cpp
    protocol/map_order_json.cpp
    protocol/message_json.cpp
)
target_include_directories(citsbike-protocol PUBLIC protocol)
target_link_libraries(citsbike-protocol PUBLIC citsbike-protocol-cbor Boost::json OpenSSL::Crypto)
target_compile_options(citsbike-protocol PRIVATE ${CITSBIKE_WARNINGS})

# --- Bluetooth LE (BlueZ über D-Bus) ---
find_package(sdbus-c++ 2 REQUIRED)
add_library(citsbike-ble STATIC
    its-rx/ble/ble_peripheral.cpp
    its-rx/ble/ble_transport.cpp
    its-rx/ble/dbus_asio_loop.cpp
    its-rx/ble/gatt_application.cpp
)
target_include_directories(citsbike-ble PUBLIC its-rx its-rx/ble)
target_link_libraries(citsbike-ble PUBLIC citsbike-engine citsbike-protocol SDBusCpp::sdbus-c++ Threads::Threads)
target_compile_options(citsbike-ble PRIVATE ${CITSBIKE_WARNINGS})

# --- Empfänger ---
add_executable(its-rx
    its-rx/app_config.cpp
    its-rx/gpsd_ego_source.cpp
    its-rx/main.cpp
    its-rx/rx_only_link.cpp
    its-rx/serial_esp_reader.cpp
    its-rx/simulation_control.cpp
    its-rx/ui_server.cpp
    its-rx/websocket_sink.cpp
)
target_link_libraries(its-rx PRIVATE
    citsbike-engine
    citsbike-protocol
    citsbike-ble
    Boost::program_options
    PkgConfig::LIBGPS
    Threads::Threads
)
target_compile_options(its-rx PRIVATE ${CITSBIKE_WARNINGS})

# --- Simulator ---
if(CITSBIKE_BUILD_SIM)
    add_executable(its-sim
        its-sim/main.cpp
        its-sim/timeline.cpp
    )
    target_link_libraries(its-sim PRIVATE citsbike-engine Boost::program_options Boost::json Threads::Threads)
    install(TARGETS its-sim RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    target_compile_options(its-sim PRIVATE ${CITSBIKE_WARNINGS})
endif()

# --- Tests ---
if(CITSBIKE_BUILD_TESTS)
    # Karten-Abfrage für die Auswertung aufgezeichneter Fahrten (Entwicklungswerkzeug, wird nicht installiert)
    add_executable(its-map-query its-map-query/main.cpp)
    target_link_libraries(its-map-query PRIVATE citsbike-map Boost::program_options)
    target_compile_options(its-map-query PRIVATE ${CITSBIKE_WARNINGS})

    # Leser für die Dateien von its-record.service (docs/mitschnitt.md)
    add_library(citsbike-record STATIC
        record/gnss_track.cpp
        record/pcap_reader.cpp
        record/ride_log.cpp
        record/station_log.cpp
        record/usb_capture.cpp
    )
    target_include_directories(citsbike-record PUBLIC record)
    target_link_libraries(citsbike-record PUBLIC citsbike-core Boost::json ZLIB::ZLIB)
    target_compile_options(citsbike-record PRIVATE ${CITSBIKE_WARNINGS})

    # Auswertung eines Mitschnitts mit dem Empfangsweg und dem Ampel-Tracker von its-rx (Entwicklungswerkzeug)
    add_library(citsbike-record-replay STATIC
        its-record-report/replay.cpp
        its-record-report/report.cpp
    )
    target_include_directories(citsbike-record-replay PUBLIC its-record-report)
    target_link_libraries(citsbike-record-replay PUBLIC citsbike-engine citsbike-record)
    target_compile_options(citsbike-record-replay PRIVATE ${CITSBIKE_WARNINGS})

    add_executable(its-record-report its-record-report/main.cpp)
    target_link_libraries(its-record-report PRIVATE citsbike-record-replay Boost::program_options)
    target_compile_options(its-record-report PRIVATE ${CITSBIKE_WARNINGS})

    # Eigene CAMs als pcap für den Trockentest und den Sendeversuch über den HackRF (docs/senden.md).
    # Wird nicht installiert: ein Werkzeug für den Schreibtisch, kein Teil des Betriebs.
    add_executable(its-cam-pcap
        its-cam-pcap/main.cpp
        its-sim/timeline.cpp
    )
    target_include_directories(its-cam-pcap PRIVATE its-sim)
    target_link_libraries(its-cam-pcap PRIVATE citsbike-engine citsbike-record Boost::program_options Boost::json)
    target_compile_options(its-cam-pcap PRIVATE ${CITSBIKE_WARNINGS})

    # Kodierung der ESP32-Firmware (reines C), geprüft gegen dieselben Vektoren wie its-rx und esp-sim
    add_library(citsbike-firmware-record STATIC ../firmware/esp32c5/main/usb_record.c)
    target_include_directories(citsbike-firmware-record PUBLIC ../firmware/esp32c5/main)
    target_compile_options(citsbike-firmware-record PRIVATE ${CITSBIKE_WARNINGS})

    # Grenzprüfung der Sendefirmware (reines C, ohne ESP-IDF): Hier entscheidet sich, ob ein
    # Rahmen über die Luft darf, deshalb wird sie mitgetestet.
    add_library(citsbike-firmware-tx STATIC ../firmware/esp32c5/tx/tx_limits.c ../firmware/esp32c5/main/air_time.c)
    target_include_directories(citsbike-firmware-tx PUBLIC ../firmware/esp32c5/tx ../firmware/esp32c5/main)
    target_compile_options(citsbike-firmware-tx PRIVATE ${CITSBIKE_WARNINGS})

    enable_testing()
    find_package(GTest REQUIRED)
    add_executable(citsbike-tests
        tests/air_time_test.cpp
        tests/tx_limits_test.cpp
        tests/btp_port_counter_test.cpp
        tests/cam_encoder_test.cpp
        tests/cam_sender_test.cpp
        tests/cbor_test.cpp
        tests/challenge_auth_test.cpp
        tests/collision_assessor_test.cpp
        tests/cbor_client_session_test.cpp
        tests/crossing_announcer_test.cpp
        tests/dot11_frame_test.cpp
        tests/esp_link_test.cpp
        tests/firmware_record_test.cpp
        tests/fragmentation_test.cpp
        tests/its_receiver_test.cpp
        tests/its_transmitter_test.cpp
        tests/message_cbor_test.cpp
        tests/ego_report_test.cpp
        tests/event_generator_test.cpp
        tests/geo_test.cpp
        tests/junction_advisor_test.cpp
        tests/map_order_test.cpp
        tests/message_decoder_test.cpp
        tests/message_json_test.cpp
        tests/protocol_vectors_test.cpp
        tests/receiver_engine_test.cpp
        tests/road_map_test.cpp
        tests/ride_log_test.cpp
        tests/signal_announcer_test.cpp
        tests/situation_tracker_test.cpp
        tests/timeline_test.cpp
        its-sim/timeline.cpp
        tests/simulation_control_test.cpp
        its-rx/simulation_control.cpp
        tests/traffic_light_decoder_test.cpp
        tests/traffic_light_tracker_test.cpp
        tests/usb_stream_test.cpp
        tests/record_test.cpp
    )
    target_link_libraries(citsbike-tests PRIVATE citsbike-engine citsbike-protocol citsbike-record-replay citsbike-firmware-record citsbike-firmware-tx GTest::gtest_main)
    target_compile_definitions(citsbike-tests PRIVATE CITSBIKE_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    include(GoogleTest)
    gtest_discover_tests(citsbike-tests)

    # GATT-Objekte gegen einen privaten D-Bus (ohne BlueZ/Bluetooth-Hardware)
    find_program(DBUS_RUN_SESSION dbus-run-session)
    if(DBUS_RUN_SESSION)
        add_executable(citsbike-dbus-tests tests/gatt_dbus_test.cpp)
        target_link_libraries(citsbike-dbus-tests PRIVATE citsbike-ble GTest::gtest_main)
        add_test(NAME gatt_dbus COMMAND ${DBUS_RUN_SESSION} -- $<TARGET_FILE:citsbike-dbus-tests>)
    else()
        message(WARNING "dbus-run-session fehlt – GATT-D-Bus-Test wird nicht gebaut")
    endif()
endif()

# --- Installation / Debian-Paket ---
include(GNUInstallDirs)
install(TARGETS its-rx RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
# Lizenzangaben, auch zur statisch gelinkten Bibliothek Vanetza (docs/lizenzen.md)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/../deploy/debian/copyright DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/its-rx)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/../NOTICE DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/its-rx)
install(DIRECTORY public/ DESTINATION ${CMAKE_INSTALL_DATADIR}/its-rx/public)
# Absoluter Pfad: GNUInstallDirs würde bei Präfix /usr sonst /usr/etc liefern
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/../config/its-rx.conf.example DESTINATION /etc/its-rx)
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/../deploy/systemd/ DESTINATION lib/systemd/system)
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/../deploy/examples/ DESTINATION ${CMAKE_INSTALL_DATADIR}/its-rx/examples)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/../deploy/udev/70-its-ocb.rules DESTINATION lib/udev/rules.d)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/../deploy/sysctl/70-its-ocb.conf DESTINATION lib/sysctl.d)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/../deploy/sysusers/its-rx.conf DESTINATION lib/sysusers.d)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/../deploy/networkmanager/its-ocb.conf DESTINATION lib/NetworkManager/conf.d)
install(PROGRAMS
    ${CMAKE_CURRENT_SOURCE_DIR}/../deploy/scripts/its-ocb-setup
    ${CMAKE_CURRENT_SOURCE_DIR}/../deploy/scripts/its-kiosk
    ${CMAKE_CURRENT_SOURCE_DIR}/../deploy/scripts/its-mqtt-feed-setup
    ${CMAKE_CURRENT_SOURCE_DIR}/../deploy/scripts/its-scenario
    ${CMAKE_CURRENT_SOURCE_DIR}/../deploy/scripts/its-record
    DESTINATION ${CMAKE_INSTALL_BINDIR})
# Szenario-Übersetzer für den Simulator (docs/simulator.md); braucht python3-yaml
install(FILES
    ${CMAKE_CURRENT_SOURCE_DIR}/../tools/scenario/compile_scenario.py
    ${CMAKE_CURRENT_SOURCE_DIR}/../tools/scenario/geometry.py
    ${CMAKE_CURRENT_SOURCE_DIR}/../tools/scenario/gpx.py
    ${CMAKE_CURRENT_SOURCE_DIR}/../tools/scenario/roadgraph.py
    ${CMAKE_CURRENT_SOURCE_DIR}/../tools/scenario/scenario.py
    ${CMAKE_CURRENT_SOURCE_DIR}/../tools/scenario/vehicle.py
    DESTINATION ${CMAKE_INSTALL_DATADIR}/its-rx/scenario)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/../tools/roadmap/roadmap.py DESTINATION ${CMAKE_INSTALL_DATADIR}/its-rx/roadmap)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/../deploy/tmpfiles/its-scenario.conf DESTINATION lib/tmpfiles.d)
# Karten-Lade-Dienst (docs/karten-verteilung.md); braucht nur python3
install(PROGRAMS ${CMAKE_CURRENT_SOURCE_DIR}/../tools/map-loader/its_map_loader.py
    DESTINATION ${CMAKE_INSTALL_BINDIR} RENAME its-map-loader)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/../deploy/tmpfiles/its-maps.conf DESTINATION lib/tmpfiles.d)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/../deploy/sysusers/its-maps.conf DESTINATION lib/sysusers.d)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/../docs/simulator.md DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/its-rx)

# MQTT-Brücke (Testwerkzeug, braucht python3-paho-mqtt)
install(PROGRAMS ${CMAKE_CURRENT_SOURCE_DIR}/../tools/mqtt-bridge/its_mqtt_bridge.py
    DESTINATION ${CMAKE_INSTALL_BINDIR} RENAME its-mqtt-bridge)

set(CPACK_GENERATOR DEB)
set(CPACK_PACKAGE_NAME its-rx)
set(CPACK_PACKAGE_CONTACT "max+cld@maxderdepp.de")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "C-ITS-Empfänger (ITS-G5) mit Kollisionswarnung für Fahrräder")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_SECTION net)
set(CPACK_DEBIAN_PACKAGE_DEPENDS
    "libboost-program-options1.83.0, libboost-json1.83.0, libgps30t64, libgeographiclib26, libssl3t64, libsdbus-c++2, zlib1g, bluez, iw, iproute2, gpsd")
set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA "${CMAKE_CURRENT_SOURCE_DIR}/../deploy/debian/postinst")
set(CPACK_DEBIAN_PACKAGE_CONTROL_STRICT_PERMISSION TRUE)
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "chromium, cage, chrony, pps-tools")
set(CPACK_DEBIAN_PACKAGE_SUGGESTS "python3-paho-mqtt, tcpdump")
include(CPack)
