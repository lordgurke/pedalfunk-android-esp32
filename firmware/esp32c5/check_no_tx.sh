#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Sendeverbot (docs/plan-esp32.md): Die Firmware darf nie über Funk senden. Geprüft werden die
# eigenen Quellen, die Konfiguration und die gelinkte Firmware.
#
#   check_no_tx.sh <Projekt> <Bauverzeichnis>
set -euo pipefail

project="$1"
build="$2"
failed=0

fail() {
    echo "Sendeverbot verletzt: $*" >&2
    failed=1
}

# Aufrufe, mit denen WLAN, ESP-NOW, Bluetooth oder 802.15.4 senden oder sich anmelden
forbidden='esp_wifi_80211_tx|esp_now_|esp_wifi_connect|esp_wifi_scan_start|WIFI_MODE_STA|WIFI_MODE_AP|esp_bt_|esp_ble_|nimble|esp_ieee802154_'
if grep -rnE "${forbidden}" "${project}/main"; then
    fail "verbotener Aufruf in den Quellen"
fi

for option in CONFIG_BT_ENABLED CONFIG_IEEE802154_ENABLED; do
    if grep -q "^${option}=y" "${build}/sdkconfig"; then
        fail "${option} ist eingeschaltet"
    fi
done
if ! grep -q "^CONFIG_ESP_CONSOLE_SECONDARY_NONE=y" "${build}/sdkconfig"; then
    fail "Konsole wird auf USB-Serial/JTAG gespiegelt (CONFIG_ESP_CONSOLE_SECONDARY_NONE fehlt)"
fi

# Sendefunktionen dürfen gar nicht erst gelinkt sein
elf="${build}/pedalfunk-esp32c5.elf"
linked=$(riscv32-esp-elf-nm "${elf}" | grep -E " [TtWw] (esp_wifi_80211_tx|esp_now_send|esp_wifi_connect|esp_wifi_scan_start|esp_ble_gap_start_advertising|esp_ieee802154_transmit)$" || true)
if [[ -n "${linked}" ]]; then
    fail "gelinkt: ${linked}"
fi

if (( failed )); then
    exit 1
fi
echo "Sendeverbot geprüft: keine Sendefunktionen in Quellen, Konfiguration und Firmware"
