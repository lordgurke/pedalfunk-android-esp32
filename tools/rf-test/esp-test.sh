#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Labortest des ESP32-Empfängers im SRD-Band (docs/rf-test.md, Abschnitt ESP32): Der HackRF sendet
# 802.11p-Testrahmen, der ESP mit Testfirmware empfängt sie und meldet sie über USB.
#
#   esp-test.sh <MHz> <tx-vga> [s]
#
# Der ESP hat nur eine Platinenantenne, gesendet wird also über die Luft. Deshalb nur im SRD-Band
# 5725–5875 MHz (25 mW EIRP) und nie im ITS-Band: Mittenfrequenz 5730–5850 MHz, 10 MHz breit.
set -euo pipefail

usage() {
    echo "Aufruf: $0 <MHz 5730-5850> <tx-vga 0-40> [Sekunden]" >&2
    exit 2
}

[[ $# -ge 2 ]] || usage
frequency_mhz="$1"
tx_vga="$2"
seconds="${3:-10}"
[[ "${frequency_mhz}" =~ ^[0-9]{4}$ && "${tx_vga}" =~ ^[0-9]+$ && "${seconds}" =~ ^[0-9]+$ ]] || usage
if (( frequency_mhz < 5730 || frequency_mhz > 5850 )); then
    echo "Nur 5730–5850 MHz: der 10-MHz-Kanal bleibt so im SRD-Band und unter dem ITS-Band (ab 5855 MHz)" >&2
    exit 2
fi
# Wie rf-test.sh: ohne Vorverstärker, höchstens 40 dB TX-VGA
(( tx_vga <= 40 )) || { echo "TX-VGA höchstens 40" >&2; exit 2; }

device="${ESP_DEVICE:-/dev/ttyACM0}"
tool_dir="$(cd "$(dirname "$0")" && pwd)"
project="$(cd "${tool_dir}/../.." && pwd)"
out_dir="${project}/build/rf-test/$(date +%Y%m%d-%H%M%S)-esp-${frequency_mhz}-x${tx_vga}"
iq_file="${project}/build/rf-test/gen-10mhz-bpsk.iq"
mkdir -p "${out_dir}"

command -v python3 >/dev/null || { echo "python3 fehlt" >&2; exit 1; }
[[ -c "${device}" ]] || { echo "ESP nicht gefunden: ${device}" >&2; exit 1; }

# Der ESP muss auf derselben Frequenz hören – sonst ist "nichts empfangen" kein Ergebnis.
# Zugleich leert das den Rückstau: Liest niemand, sammelt der ESP Status im Sendepuffer.
esp_status="$(python3 "${tool_dir}/esp_status.py" --device "${device}" --seconds 2.5)"
read -r esp_channel esp_ready < <(python3 -c '
import json, sys
status = json.loads(sys.argv[1])["lastStatus"] or {}
print(status.get("channelMhz", 0), status.get("radioReady", False))' "${esp_status}")
if [[ "${esp_channel}" != "${frequency_mhz}" || "${esp_ready}" != "True" ]]; then
    echo "ESP hört auf ${esp_channel} MHz (Funk bereit: ${esp_ready}), Test braucht ${frequency_mhz} MHz:" >&2
    echo "  FIRMWARE_FREQUENCY_MHZ=${frequency_mhz} docker compose run --rm build-firmware" >&2
    echo "  FIRMWARE_DIST=pedalfunk-esp32c5-test-${frequency_mhz} docker compose run --rm flash-firmware" >&2
    exit 1
fi

if [[ ! -f "${iq_file}.json" || "${tool_dir}/dot11p_gen.py" -nt "${iq_file}" ]]; then
    python3 "${tool_dir}/dot11p_gen.py" "${iq_file}" --bandwidth 10 --rate bpsk
fi
read -r frames_per_loop loop_seconds < <(python3 -c '
import json, sys
meta = json.load(open(sys.argv[1]))
print(meta["frames"], meta["duration_s"])' "${iq_file}.json")

# Mitlesen über die ganze Sendezeit, damit nichts im USB hängen bleibt
python3 "${tool_dir}/esp_status.py" --device "${device}" --seconds $(( seconds + 4 )) > "${out_dir}/esp.json" &
reader=$!
sleep 1.5
"${tool_dir}/srd-send.sh" frames "${frequency_mhz}" "${tx_vga}" "${seconds}" || echo "Senden fehlgeschlagen" >&2
wait "${reader}"

python3 - "${out_dir}/esp.json" "${frames_per_loop}" "${loop_seconds}" "${seconds}" <<'EOF' | tee "${out_dir}/summary.txt"
import json, sys
result = json.load(open(sys.argv[1]))
frames_per_loop, loop_seconds, seconds = int(sys.argv[2]), float(sys.argv[3]), float(sys.argv[4])
first, last = result["firstStatus"], result["lastStatus"]
expected = int(frames_per_loop * seconds / loop_seconds)
print(f"gesendet (geschätzt):     {expected}")
if first and last:
    print(f"ESP empfangen:            {last['receivedFrames'] - first['receivedFrames']}"
          f"  (Firmware {last['firmware']}, {last['channelMhz']} MHz)")
    print(f"ESP verworfen:            Warteschlange {last['queueFull'] - first['queueFull']},"
          f" USB {last['usbFull'] - first['usbFull']}")
if last and first and "diagnostics" in last and "diagnostics" in first:
    delta = {name: last["diagnostics"][name] - first["diagnostics"][name] for name in last["diagnostics"]}
    print(f"ESP-Funk gesehen:         {delta['framesSeen']}, gestört {delta['rxErrors']},"
          f" nicht Broadcast {delta['notBroadcast']}, falsche Länge {delta['badLength']},"
          f" 11p erneuert {delta['phyReapplied']}×")
print(f"am Rechner angekommen:    {result['framesFromSource']} vom Testsender, {result['frames']} insgesamt")
if result.get("rssiMedianDbm") is not None:
    print(f"RSSI (Median, dBm):       {result['rssiMedianDbm']}")
print(f"Lücken (> 20 ms):         {result['gapsOver20ms']}, größte {result['maxGapMs']:.1f} ms")
print(f"Fehler im USB-Strom:      {result['errors']}")
EOF
echo "Ergebnisse: ${out_dir}"
