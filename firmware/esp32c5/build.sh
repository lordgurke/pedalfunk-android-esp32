#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Firmware im Container bauen (docker compose run --rm build-firmware) -> dist/pedalfunk-esp32c5/
set -euo pipefail

project="/workspace/firmware/esp32c5"
build="/workspace/build/firmware"
dist="/workspace/dist/pedalfunk-esp32c5"

mkdir -p "${build}"

# FIRMWARE_FREQUENCY_MHZ: Testfirmware für den Labortest im SRD-Band, landet getrennt von der Betriebsfirmware
# FIRMWARE_TX=1: Sendefirmware (docs/senden.md), nur zusammen mit einer Frequenz im SRD-Band
defaults="${project}/sdkconfig.defaults"
override="${build}/sdkconfig.override"
: > "${override}"
if [[ -n "${FIRMWARE_FREQUENCY_MHZ:-}" && "${FIRMWARE_FREQUENCY_MHZ}" != "5900" ]]; then
    [[ "${FIRMWARE_FREQUENCY_MHZ}" =~ ^[0-9]{4}$ ]] || { echo "FIRMWARE_FREQUENCY_MHZ: vier Ziffern in MHz" >&2; exit 2; }
    printf 'CONFIG_PEDALFUNK_FREQUENCY_MHZ=%s\n' "${FIRMWARE_FREQUENCY_MHZ}" >> "${override}"
    defaults="${defaults};${override}"
    dist="${dist}-test-${FIRMWARE_FREQUENCY_MHZ}"
fi
# FIRMWARE_TEST_FREQUENCY_MHZ: Frequenz des TX-Testmodus, auf die die App unterwegs umschalten
# kann (docs/senden.md). Die Frequenz des Normalbetriebs bleibt davon unberührt.
if [[ -n "${FIRMWARE_TEST_FREQUENCY_MHZ:-}" ]]; then
    [[ "${FIRMWARE_TEST_FREQUENCY_MHZ}" =~ ^[0-9]{4}$ ]] \
        || { echo "FIRMWARE_TEST_FREQUENCY_MHZ: vier Ziffern in MHz" >&2; exit 2; }
    printf 'CONFIG_PEDALFUNK_TEST_FREQUENCY_MHZ=%s\n' "${FIRMWARE_TEST_FREQUENCY_MHZ}" >> "${override}"
    [[ "${defaults}" == *"${override}"* ]] || defaults="${defaults};${override}"
fi

transmit=0
if [[ "${FIRMWARE_TX:-0}" == "1" ]]; then
    # Gesendet wird nur im TX-Testmodus: Dessen Frequenz muss im SRD-Band liegen, die des
    # Normalbetriebs darf der ITS-Kanal sein. Die Kconfig-Abhängigkeit sperrt es ebenso, hier wird
    # es früh und lesbar abgelehnt.
    frequency="${FIRMWARE_TEST_FREQUENCY_MHZ:-5825}"
    if (( frequency < 5820 || frequency > 5850 )); then
        echo "FIRMWARE_TX=1 braucht FIRMWARE_TEST_FREQUENCY_MHZ zwischen 5820 und 5850 (SRD-Band), nicht ${frequency}" >&2
        exit 2
    fi
    printf 'CONFIG_PEDALFUNK_TX_ENABLED=y\n' >> "${override}"
    # Für die Messreihe über den Stellbereich (docs/senden.md); die Kconfig-Grenzen gelten weiter
    if [[ -n "${FIRMWARE_TX_POWER_QDBM:-}" ]]; then
        [[ "${FIRMWARE_TX_POWER_QDBM}" =~ ^[0-9]{1,2}$ ]] \
            || { echo "FIRMWARE_TX_POWER_QDBM: Zahl in Viertel-dBm" >&2; exit 2; }
        if (( FIRMWARE_TX_POWER_QDBM < 8 || FIRMWARE_TX_POWER_QDBM > 32 )); then
            echo "FIRMWARE_TX_POWER_QDBM muss zwischen 8 und 32 liegen (2 bis 8 dBm), nicht ${FIRMWARE_TX_POWER_QDBM}" >&2
            exit 2
        fi
        printf 'CONFIG_PEDALFUNK_TX_POWER_QDBM=%s\n' "${FIRMWARE_TX_POWER_QDBM}" >> "${override}"
    fi
    # FIRMWARE_TX_NO_11P=1: Diagnose-Variante ohne 11p (docs/senden.md), eigenes Dist-Verzeichnis
    suffix=""
    # FIRMWARE_PHY_11P_ARG: zweiter Parameter von phy_11p_set, zur Fehlersuche
    if [[ -n "${FIRMWARE_PHY_11P_ARG:-}" ]]; then
        printf 'CONFIG_PEDALFUNK_PHY_11P_ARG=%s\n' "${FIRMWARE_PHY_11P_ARG}" >> "${override}"
        suffix="${suffix}-arg${FIRMWARE_PHY_11P_ARG}"
    fi
    # FIRMWARE_TX_RATE_MBIT: feste Datenrate zur Fehlersuche (docs/senden.md), eigenes Dist-Verzeichnis
    if [[ -n "${FIRMWARE_TX_RATE_MBIT:-}" ]]; then
        [[ "${FIRMWARE_TX_RATE_MBIT}" =~ ^(6|9|12|18|24|36|48|54)$ ]] \
            || { echo "FIRMWARE_TX_RATE_MBIT: 6, 9, 12, 18, 24, 36, 48 oder 54" >&2; exit 2; }
        printf 'CONFIG_PEDALFUNK_TX_DIAGNOSE_RATE_MBIT=%s\n' "${FIRMWARE_TX_RATE_MBIT}" >> "${override}"
        suffix="${suffix}-rate${FIRMWARE_TX_RATE_MBIT}"
    fi
    # FIRMWARE_TX_RFTEST=1: RF-Testmodus der PHY (docs/senden.md), Kanal und Backoff dazu
    if [[ "${FIRMWARE_TX_RFTEST:-0}" == "1" ]]; then
        printf 'CONFIG_PEDALFUNK_TX_DIAGNOSE_RFTEST=y\n' >> "${override}"
        # Erst damit linkt die IDF librftest.a dazu, sonst fehlen die Symbole
        printf 'CONFIG_ESP_PHY_ENABLE_CERT_TEST=y\n' >> "${override}"
        suffix="${suffix}-rftest"
        # FIRMWARE_RFTEST_SWEEP=1: alle conf-Werte durchprobieren (docs/senden.md)
        if [[ "${FIRMWARE_RFTEST_SWEEP:-0}" == "1" ]]; then
            printf 'CONFIG_PEDALFUNK_TX_RFTEST_SWEEP=y\n' >> "${override}"
            suffix="${suffix}-sweep"
        fi
        for pair in "CHANNEL:${FIRMWARE_RFTEST_CHANNEL:-}" "BACKOFF:${FIRMWARE_RFTEST_BACKOFF:-}" \
                    "SWEEP_FROM:${FIRMWARE_RFTEST_FROM:-}" "SWEEP_TO:${FIRMWARE_RFTEST_TO:-}"; do
            name="${pair%%:*}"; value="${pair##*:}"
            [[ -z "${value}" ]] && continue
            [[ "${value}" =~ ^[0-9]{1,3}$ ]] || { echo "FIRMWARE_RFTEST_${name}: Zahl erwartet" >&2; exit 2; }
            printf 'CONFIG_PEDALFUNK_TX_RFTEST_%s=%s\n' "${name}" "${value}" >> "${override}"
            suffix="${suffix}-$(echo "${name}" | tr 'A-Z' 'a-z')${value}"
        done
    fi
    # FIRMWARE_CONSOLE_USB=1: Konsole auf USB-Serial/JTAG statt UART0. Dann ist das Log ohne
    # UART-Kabel lesbar (cat /dev/ttyACM0), aber der Protokollstrom ist unbrauchbar – nur zur
    # Fehlersuche, etwa um eine Panic-Meldung zu sehen.
    if [[ "${FIRMWARE_CONSOLE_USB:-0}" == "1" ]]; then
        printf 'CONFIG_ESP_CONSOLE_UART_DEFAULT=n\n' >> "${override}"
        printf 'CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y\n' >> "${override}"
        suffix="${suffix}-consoleusb"
    fi
    # FIRMWARE_TX_TXCAL=1: Kalibrier-Debugmodus der PHY vor dem Senden (docs/senden.md)
    if [[ "${FIRMWARE_TX_TXCAL:-0}" == "1" ]]; then
        printf 'CONFIG_PEDALFUNK_TX_TXCAL_DEBUG=y\n' >> "${override}"
        suffix="${suffix}-txcal"
        if [[ "${FIRMWARE_TX_TXCAL_PER_FRAME:-0}" == "1" ]]; then
            printf 'CONFIG_PEDALFUNK_TX_TXCAL_PER_FRAME=y\n' >> "${override}"
            suffix="${suffix}-perframe"
        fi
    fi
    # FIRMWARE_TONE=1: Trägertest über den Tongenerator der PHY (docs/senden.md)
    if [[ "${FIRMWARE_TONE:-0}" == "1" ]]; then
        printf 'CONFIG_PEDALFUNK_TONE_TEST=y\n' >> "${override}"
        # Erst damit linkt die IDF librftest.a dazu – dort liegen esp_phy_wifi_tx_tone und
        # rftest_set_chan, die der Trägertest als Positivkontrolle braucht
        printf 'CONFIG_ESP_PHY_ENABLE_CERT_TEST=y\n' >> "${override}"
        # Die Firmware führt kein USB-Protokoll: Die Konsole darf auf USB-Serial/JTAG, damit die
        # Messwerte ohne UART-Kabel lesbar sind (cat /dev/ttyACM0)
        printf 'CONFIG_ESP_CONSOLE_UART_DEFAULT=n\n' >> "${override}"
        printf 'CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y\n' >> "${override}"
        suffix="${suffix}-tone"
        # FIRMWARE_TONE_SWEEP=1: Stellbereich durchfahren (Messung A, docs/senden.md)
        if [[ "${FIRMWARE_TONE_SWEEP:-0}" == "1" ]]; then
            printf 'CONFIG_PEDALFUNK_TONE_SWEEP=y\n' >> "${override}"
            suffix="${suffix}-sweep"
        fi
        for pair in "CHANFREQ_MODE:${FIRMWARE_TONE_MODE:-}" \
                    "CARRIER_SECONDS:${FIRMWARE_TONE_CARRIER:-}" \
                    "CARRIER_BACKOFF:${FIRMWARE_TONE_BACKOFF:-}"; do
            name="${pair%%:*}"; value="${pair##*:}"
            [[ -z "${value}" ]] && continue
            [[ "${value}" =~ ^[0-9]{1,3}$ ]] || { echo "FIRMWARE_TONE_*: Zahl erwartet" >&2; exit 2; }
            printf 'CONFIG_PEDALFUNK_TONE_%s=%s\n' "${name}" "${value}" >> "${override}"
            suffix="${suffix}-$(echo "${name%%_*}" | tr 'A-Z' 'a-z')${value}"
        done
    fi
    # FIRMWARE_TX_COUNTRY: Länderkennung für den Treiber (docs/senden.md)
    if [[ -n "${FIRMWARE_TX_COUNTRY:-}" ]]; then
        [[ "${FIRMWARE_TX_COUNTRY}" =~ ^[A-Z0-9]{2}$ ]] \
            || { echo "FIRMWARE_TX_COUNTRY: zwei Zeichen, z.B. US oder 01" >&2; exit 2; }
        printf 'CONFIG_PEDALFUNK_TX_COUNTRY="%s"\n' "${FIRMWARE_TX_COUNTRY}" >> "${override}"
        suffix="${suffix}-${FIRMWARE_TX_COUNTRY,,}"
    fi
    if [[ "${FIRMWARE_TX_COUNTRY_AUTO:-0}" == "1" ]]; then
        printf 'CONFIG_PEDALFUNK_TX_COUNTRY_AUTO=y\n' >> "${override}"
        suffix="${suffix}-auto"
    fi
    # FIRMWARE_TX_BAND_5G=1: Treiber auf reines 5-GHz-Band, 802.11a, 20 MHz (docs/senden.md)
    if [[ "${FIRMWARE_TX_BAND_5G:-0}" == "1" ]]; then
        printf 'CONFIG_PEDALFUNK_TX_BAND_MODE_5G=y\n' >> "${override}"
        suffix="${suffix}-band5g"
    fi
    # FIRMWARE_TX_NO_RESTORE=1: Empfang nach dem Start nicht wiederherstellen (docs/senden.md)
    if [[ "${FIRMWARE_TX_NO_RESTORE:-0}" == "1" ]]; then
        printf 'CONFIG_PEDALFUNK_TX_DIAGNOSE_NO_RESTORE=y\n' >> "${override}"
        suffix="${suffix}-norestore"
    fi
    # FIRMWARE_TX_CHANFREQ=1: Frequenz über phy_set_chanfreq, Sendepfad an (docs/senden.md)
    if [[ "${FIRMWARE_TX_CHANFREQ:-0}" == "1" ]]; then
        printf 'CONFIG_PEDALFUNK_TX_DIAGNOSE_CHANFREQ=y\n' >> "${override}"
        suffix="${suffix}-chanfreq"
    fi
    # FIRMWARE_TX_PLAIN_CHANNEL=1: Zielfrequenz über esp_wifi_set_channel (docs/senden.md)
    if [[ "${FIRMWARE_TX_PLAIN_CHANNEL:-0}" == "1" ]]; then
        printf 'CONFIG_PEDALFUNK_TX_DIAGNOSE_PLAIN_CHANNEL=y\n' >> "${override}"
        suffix="${suffix}-plainch"
    fi
    if [[ "${FIRMWARE_TX_NO_11P:-0}" == "1" ]]; then
        printf 'CONFIG_PEDALFUNK_TX_DIAGNOSE_NO_11P=y\n' >> "${override}"
        suffix="${suffix}-no11p"
    fi
    # FIRMWARE_TX_AP=1: Diagnose im Access-Point-Modus (docs/senden.md)
    if [[ "${FIRMWARE_TX_AP:-0}" == "1" ]]; then
        printf 'CONFIG_PEDALFUNK_TX_DIAGNOSE_AP=y\n' >> "${override}"
        suffix="${suffix}-ap"
        # FIRMWARE_TX_CHANNEL: Diagnose auf einem gewöhnlichen WLAN-Kanal (docs/senden.md)
        if [[ -n "${FIRMWARE_TX_CHANNEL:-}" ]]; then
            printf 'CONFIG_PEDALFUNK_TX_DIAGNOSE_CHANNEL=%s\n' "${FIRMWARE_TX_CHANNEL}" >> "${override}"
            suffix="${suffix}-ch${FIRMWARE_TX_CHANNEL}"
        fi
    fi
    [[ "${defaults}" == *"${override}"* ]] || defaults="${defaults};${override}"
    # Im Namen steht die Sendefrequenz; eine abweichende Empfangsfrequenz kommt davor dazu
    receive="${FIRMWARE_FREQUENCY_MHZ:-5900}"
    [[ "${receive}" == "5900" ]] && receive="" || receive="-rx${receive}"
    dist="${dist%-test-*}${receive}-tx-${frequency}${suffix}"
    transmit=1
fi

# sdkconfig entsteht im Bauverzeichnis, nicht neben den Quellen – und jedes Mal frisch aus den Vorgaben,
# sonst bliebe eine Testfrequenz vom letzten Bau stehen
rm -f "${build}/sdkconfig"
idf.py -C "${project}" -B "${build}" -DSDKCONFIG="${build}/sdkconfig" -DSDKCONFIG_DEFAULTS="${defaults}" build
if (( transmit )); then
    if grep -q "^CONFIG_PEDALFUNK_TX_DIAGNOSE_RFTEST=y\|^CONFIG_PEDALFUNK_TONE_TEST=y" "${build}/sdkconfig"; then
        echo "PHY-Testmodus: die PHY sendet selbst, tx_limits.c greift nicht – keine Betriebsfirmware" >&2
    else
        bash "${project}/check_tx_limits.sh" "${project}" "${build}"
    fi
else
    bash "${project}/check_no_tx.sh" "${project}" "${build}"
fi

# Wie im Bauverzeichnis abgelegt, damit flash_args mit seinen relativen Pfaden passt
rm -rf "${dist}"
mkdir -p "${dist}/bootloader" "${dist}/partition_table"
cp "${build}/bootloader/bootloader.bin" "${dist}/bootloader/"
cp "${build}/partition_table/partition-table.bin" "${dist}/partition_table/"
cp "${build}/pedalfunk-esp32c5.bin" "${build}/pedalfunk-esp32c5.elf" "${build}/flash_args" "${dist}/"
grep "^CONFIG_PEDALFUNK_FREQUENCY_MHZ=" "${build}/sdkconfig"
if grep "^CONFIG_PEDALFUNK_TX_ENABLED=" "${build}/sdkconfig"; then
    grep "^CONFIG_PEDALFUNK_TX_POWER_QDBM=" "${build}/sdkconfig"
else
    echo "CONFIG_PEDALFUNK_TX_ENABLED ist aus: reine Empfangsfirmware"
fi
ls -l "${dist}" "${dist}/bootloader" "${dist}/partition_table"
