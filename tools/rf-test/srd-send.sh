#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Sendet mit dem HackRF im SRD-Band für den ESP32-Empfänger, der dabei auch am Smartphone hängen darf
# (docs/rf-test.md, Abschnitt ESP32). Liest den ESP nicht – das macht esp-test.sh bzw. die App.
#
#   srd-send.sh frames <MHz> <tx-vga> <s>       Testrahmen (BPSK, 3 Mbit/s) in Schleife
#   srd-send.sh replay <pcap> <MHz> <tx-vga>    echte Rahmen eines Mitschnitts je einmal (QPSK, 6 Mbit/s)
#
# Über die Luft, deshalb nur im SRD-Band 5725–5875 MHz und nie im ITS-Band: Mittenfrequenz
# 5730–5850 MHz, 10 MHz breit. Ohne Vorverstärker, höchstens 40 dB TX-VGA.
set -euo pipefail

usage() {
    echo "Aufruf: $0 frames <MHz> <tx-vga> <s> | $0 replay <pcap> <MHz> <tx-vga>" >&2
    exit 2
}

tool_dir="$(cd "$(dirname "$0")" && pwd)"
project="$(cd "${tool_dir}/../.." && pwd)"
work_dir="${project}/build/rf-test"
mkdir -p "${work_dir}"

mode="${1:-}"
case "${mode}" in
    frames)
        [[ $# -eq 4 ]] || usage
        frequency_mhz="$2"; tx_vga="$3"; seconds="$4"
        [[ "${seconds}" =~ ^[0-9]+$ ]] || usage
        iq_file="${work_dir}/gen-10mhz-bpsk.iq"
        if [[ ! -f "${iq_file}.json" || "${tool_dir}/dot11p_gen.py" -nt "${iq_file}" ]]; then
            python3 "${tool_dir}/dot11p_gen.py" "${iq_file}" --bandwidth 10 --rate bpsk
        fi
        ;;
    replay)
        [[ $# -eq 4 ]] || usage
        pcap="$(realpath -m "$2")"; frequency_mhz="$3"; tx_vga="$4"; seconds=""
        [[ -f "${pcap}" ]] || { echo "pcap nicht gefunden: $2" >&2; exit 2; }
        # Wie rf-test.sh replay: jeder Rahmen einmal – der GN-Router verwirft Wiederholungen ohnehin
        iq_file="${work_dir}/replay-$(basename "${pcap}" .pcap)-qpsk.iq"
        if [[ ! -f "${iq_file}.json" || "${pcap}" -nt "${iq_file}" || "${tool_dir}/dot11p_gen.py" -nt "${iq_file}" ]]; then
            python3 "${tool_dir}/dot11p_gen.py" "${iq_file}" --bandwidth 10 --rate qpsk --gap-ms 3 --pcap "${pcap}"
        fi
        ;;
    *)
        usage
        ;;
esac

[[ "${frequency_mhz}" =~ ^[0-9]{4}$ && "${tx_vga}" =~ ^[0-9]+$ ]] || usage
if (( frequency_mhz < 5730 || frequency_mhz > 5850 )); then
    echo "Nur 5730–5850 MHz: der 10-MHz-Kanal bleibt so im SRD-Band und unter dem ITS-Band (ab 5855 MHz)" >&2
    exit 2
fi
(( tx_vga <= 40 )) || { echo "TX-VGA höchstens 40" >&2; exit 2; }
command -v hackrf_transfer >/dev/null || { echo "hackrf_transfer fehlt" >&2; exit 1; }

read -r sample_rate frames duration < <(python3 -c '
import json, sys
meta = json.load(open(sys.argv[1]))
print(meta["sample_rate"], meta["frames"], meta["duration_s"])' "${iq_file}.json")

log="${work_dir}/srd-send.log"
status=0
if [[ -n "${seconds}" ]]; then
    echo "HackRF sendet ${seconds} s Testrahmen auf ${frequency_mhz} MHz, TX-VGA ${tx_vga} dB ..."
    timeout "${seconds}" hackrf_transfer -t "${iq_file}" -f "$(( frequency_mhz * 1000000 ))" -s "${sample_rate}" \
        -b "${sample_rate}" -a 0 -x "${tx_vga}" -R > "${log}" 2>&1 || status=$?
    # 124: von timeout beendet, so gewollt
    (( status == 124 )) && status=0
else
    # Dezimalpunkt aus Python: unter deutschem Locale erwartet printf ein Komma
    LC_ALL=C printf 'HackRF sendet %s echte Rahmen einmal (%.0f s) auf %s MHz, TX-VGA %s dB ...\n' \
        "${frames}" "${duration}" "${frequency_mhz}" "${tx_vga}"
    hackrf_transfer -t "${iq_file}" -f "$(( frequency_mhz * 1000000 ))" -s "${sample_rate}" \
        -b "${sample_rate}" -a 0 -x "${tx_vga}" > "${log}" 2>&1 || status=$?
fi
if (( status != 0 )); then
    echo "hackrf_transfer fehlgeschlagen (${status}), siehe ${log}" >&2
    exit 1
fi
