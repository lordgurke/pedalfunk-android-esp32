#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Gegenstück zu check_no_tx.sh für die Sendefirmware (docs/senden.md): Senden ist erlaubt, aber nur
# innerhalb der Grenzen. Geprüft werden die Frequenz, die Leistung, die Grenzprüfung und dass außer
# dem einen Sendeaufruf nichts anderes funken kann.
#
#   check_tx_limits.sh <Projekt> <Bauverzeichnis>
set -euo pipefail

project="$1"
build="$2"
failed=0

fail() {
    echo "Sendegrenzen verletzt: $*" >&2
    failed=1
}

sdkconfig="${build}/sdkconfig"

# 1. Die Sendefrequenz muss im SRD-Band liegen, über dem Band der Mauterfassung und unter dem
#    ITS-Band. Gesendet wird allein im TX-Testmodus, deshalb zählt dessen Frequenz – die des
#    Normalbetriebs darf der ITS-Kanal sein, dort lehnt radio_tx_submit() jeden Rahmen ab.
frequency=$(sed -n 's/^CONFIG_PEDALFUNK_TEST_FREQUENCY_MHZ=\([0-9]*\)$/\1/p' "${sdkconfig}")
if [[ -z "${frequency}" ]]; then
    fail "CONFIG_PEDALFUNK_TEST_FREQUENCY_MHZ fehlt"
elif (( frequency < 5820 || frequency > 5850 )); then
    fail "Testfrequenz ${frequency} MHz liegt nicht zwischen 5820 und 5850 (SRD-Band, über der Maut, unter ITS)"
fi

# 2. Die Sendeleistung muss klein bleiben. 32 Viertel-dBm sind 8 dBm; mit der Platinenantenne
#    liegt das noch deutlich unter dem Grenzwert von 25 mW EIRP.
power=$(sed -n 's/^CONFIG_PEDALFUNK_TX_POWER_QDBM=\([0-9]*\)$/\1/p' "${sdkconfig}")
if [[ -z "${power}" ]]; then
    fail "CONFIG_PEDALFUNK_TX_POWER_QDBM fehlt"
elif (( power < 8 || power > 32 )); then
    fail "Sendeleistung ${power} Viertel-dBm liegt nicht zwischen 8 und 32"
fi

# 3. Die Grenzen der Norm (EN 302 571, 4.2.10) dürfen nicht aufgeweicht sein
off_time=$(sed -n 's/^CONFIG_PEDALFUNK_TX_MIN_OFF_MS=\([0-9]*\)$/\1/p' "${sdkconfig}")
if [[ -z "${off_time}" ]]; then
    fail "CONFIG_PEDALFUNK_TX_MIN_OFF_MS fehlt"
elif (( off_time < 25 )); then
    fail "Mindestabstand ${off_time} ms liegt unter den 25 ms der Norm"
fi
duty=$(sed -n 's/^CONFIG_PEDALFUNK_TX_MAX_DUTY_PERMILLE=\([0-9]*\)$/\1/p' "${sdkconfig}")
if [[ -z "${duty}" ]]; then
    fail "CONFIG_PEDALFUNK_TX_MAX_DUTY_PERMILLE fehlt"
elif (( duty > 30 )); then
    fail "Duty Cycle ${duty} Promille liegt über den 3 % der Norm"
fi

# 4. Außer dem einen Sendeaufruf darf nichts funken: kein Verbinden, kein Suchen, kein ESP-NOW,
#    kein Bluetooth, kein 802.15.4
forbidden='esp_now_|esp_wifi_connect|esp_wifi_scan_start|esp_bt_|esp_ble_|nimble|esp_ieee802154_'
if grep -rnE "${forbidden}" "${project}/main" "${project}/tx"; then
    fail "verbotener Aufruf in den Quellen"
fi
for option in CONFIG_BT_ENABLED CONFIG_IEEE802154_ENABLED; do
    if grep -q "^${option}=y" "${sdkconfig}"; then
        fail "${option} ist eingeschaltet"
    fi
done

# 5. Gesendet wird nur aus radio_tx.c, und die Grenzprüfung muss davor liegen
sending_files=$(grep -rlE 'esp_wifi_80211_tx' "${project}/main" "${project}/tx" || true)
if [[ "${sending_files}" != "${project}/tx/radio_tx.c" ]]; then
    fail "esp_wifi_80211_tx steht nicht allein in tx/radio_tx.c, sondern in: ${sending_files:-nichts}"
fi
if ! grep -q 'tx_limits_check' "${project}/tx/radio_tx.c"; then
    fail "radio_tx.c fragt die Grenzprüfung nicht"
fi

# 6. Im ELF müssen die Grenzprüfung und der Sendeaufruf stehen, die verbotenen Wege nicht
#
# Die Symbolliste wird einmal eingesammelt und danach im Speicher durchsucht. Mit "nm | grep -q"
# wäre es unzuverlässig: grep beendet sich beim ersten Treffer, nm bekommt SIGPIPE, und set -o
# pipefail macht daraus einen Fehlschlag – je nachdem, wie früh das Symbol in der Ausgabe steht.
elf="${build}/pedalfunk-esp32c5.elf"
symbols=$(riscv32-esp-elf-nm "${elf}")
for symbol in esp_wifi_80211_tx tx_limits_check tx_limits_record radio_tx_submit; do
    if ! grep -qE " [TtWw] ${symbol}\$" <<<"${symbols}"; then
        fail "${symbol} ist nicht gelinkt"
    fi
done
linked=$(grep -E " [TtWw] (esp_now_send|esp_wifi_connect|esp_wifi_scan_start|esp_ble_gap_start_advertising|esp_ieee802154_transmit)\$" <<<"${symbols}" || true)
if [[ -n "${linked}" ]]; then
    fail "gelinkt: ${linked}"
fi

if (( failed )); then
    exit 1
fi
echo "Sendegrenzen geprüft: ${frequency} MHz, ${power} Viertel-dBm, Toff ab ${off_time} ms, Duty bis ${duty} Promille"
