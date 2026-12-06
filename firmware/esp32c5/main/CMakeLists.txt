# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

set(PEDALFUNK_SRCS air_time.c led.c main.c radio.c usb_link.c usb_record.c)
set(PEDALFUNK_INCLUDE_DIRS .)

# Der Sendeteil liegt außerhalb von main/, damit check_no_tx.sh die Betriebsfirmware unverändert
# prüfen kann (der Quellen-grep läuft über main/). Eingebunden wird er nur für Sendefirmware.
if(CONFIG_PEDALFUNK_TX_ENABLED)
    list(APPEND PEDALFUNK_SRCS ../tx/radio_tx.c ../tx/tx_limits.c)
    list(APPEND PEDALFUNK_INCLUDE_DIRS ../tx)
endif()

# RF-Testmodus der PHY, nur für Messungen (docs/senden.md) – braucht esp_phy
if(CONFIG_PEDALFUNK_TX_DIAGNOSE_RFTEST)
    list(APPEND PEDALFUNK_SRCS ../tx/rf_test.c)
endif()

# Trägertest über den Tongenerator der PHY, nur für Messungen (docs/senden.md)
if(CONFIG_PEDALFUNK_TONE_TEST)
    list(APPEND PEDALFUNK_SRCS ../tx/tone_test.c)
endif()

idf_component_register(
    SRCS ${PEDALFUNK_SRCS}
    INCLUDE_DIRS ${PEDALFUNK_INCLUDE_DIRS}
    PRIV_REQUIRES esp_driver_rmt esp_driver_usb_serial_jtag esp_event esp_phy esp_timer esp_wifi nvs_flash
)
