#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Messung B aus docs/senden.md: die abgestrahlte Leistung des ESP über das Linkbudget.
#
# Der ESP sendet eigene CAMs im TX-Testmodus, der Pi hört mit seiner ath9k-Karte im OCB-Modus auf
# derselben Frequenz. Aus dem Empfangspegel und dem Abstand fällt die EIRP heraus; den absoluten
# Bezug liefert die gemessene Empfindlichkeit des Pi-Aufbaus (docs/rf-test.md, 2026-10-23).
#
#   tools/rf-test/eirp-measure.sh [Abstand in Metern] [Sekunden]
#
# Ohne Abstand wird nur gemessen und der Empfangspegel gemeldet – gerechnet wird dann von Hand mit
# eirp.py. Das ist die übliche Reihenfolge: erst messen, dann den Abstand nachtragen.
#
# Umgebung:
#   ITS_PI_HOST=<name>.local   Pflicht
#   ITS_PI_ADDRESS=<ip>        falls mDNS nicht auflöst (Host-Schlüssel bleibt der von ITS_PI_HOST)
#   ESP_DEVICE=/dev/ttyACM0    USB des ESP
#   TX_PCAP=<datei>            Rahmen zum Senden; Vorgabe build/rf-test/cyclist-nonqos.pcap
#
# **Die Rahmen müssen Non-QoS sein** (Frame Control 0x08, nicht 0x88): QoS-Data lehnt der Treiber
# des ESP ab, es ginge nichts über die Luft (docs/senden.md).
#
# Der Pi wird am Ende in jedem Fall in den Betrieb zurückgestellt, der ESP in den Normalbetrieb.
set -euo pipefail

project="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
tool_dir="${project}/tools/rf-test"
distance="${1:-}"
seconds="${2:-30}"
device="${ESP_DEVICE:-/dev/ttyACM0}"
pcap="${TX_PCAP:-${project}/build/rf-test/cyclist-nonqos.pcap}"
# Die Frequenz des TX-Testmodus; der ESP meldet sie selbst, hier steht sie für den Pi
frequency=5825

if [[ -n "${distance}" && ! "${distance}" =~ ^[0-9]+([.][0-9]+)?$ ]]; then
    echo "Abstand in Metern erwartet, nicht ${distance}" >&2
    exit 2
fi
# Unter einem Meter ist es kein Fernfeld und der Empfänger womöglich übersteuert; eirp.py lehnt
# die Rechnung dann ab. Hier steht es vor der Messung, damit niemand erst 30 s sendet.
if [[ -n "${distance}" ]] && (( $(python3 -c "print(1 if float('${distance}') < 1.0 else 0)") )); then
    echo "Abstand ${distance} m ist zu klein: unter 1 m gilt die Freiraumformel nicht (docs/senden.md)." >&2
    echo "Empfohlen sind 2 bis 5 m mit freier Sichtlinie." >&2
    exit 2
fi
[[ -r "${pcap}" ]] || { echo "Rahmen fehlen: ${pcap} (TX_PCAP setzen)" >&2; exit 2; }
if [[ -z "${ITS_PI_HOST:-}" ]]; then
    echo "ITS_PI_HOST fehlt, z.B. ITS_PI_HOST=pedalfunk-xxxxxx.local" >&2
    exit 2
fi
command -v ssh >/dev/null || { echo "ssh fehlt" >&2; exit 2; }

ssh_options=(-o "UserKnownHostsFile=${ITS_PI_KNOWN_HOSTS:-${project}/build/ssh/known_hosts}"
             -o "HostKeyAlias=${ITS_PI_HOST}" -o BatchMode=yes -o ConnectTimeout=10)
pi_target="root@${ITS_PI_ADDRESS:-${ITS_PI_HOST}}"

pi() {
    ssh "${ssh_options[@]}" "${pi_target}" "$@"
}

esp() {
    python3 "${tool_dir}/esp_tx.py" --device "${device}" "$@"
}

# Absender-MAC aus dem pcap: unter der meldet der Pi den Empfangspegel
source_mac="$(python3 -c '
import struct, sys
data = open(sys.argv[1], "rb").read()
# Erster Datensatz hinter dem 24-Byte-Kopf; Adresse 2 steht ab Offset 10 im 802.11-Rahmen
frame = data[40:40 + struct.unpack_from("<I", data, 32)[0]]
print(":".join(f"{b:02x}" for b in frame[10:16]))' "${pcap}")"
echo "Rahmen von ${source_mac}, ${seconds} s, Abstand ${distance} m"

record_state=inactive
restore() {
    local start_record=""
    [[ "${record_state}" == active ]] && start_record="systemctl start its-record"
    esp mode normal >/dev/null 2>&1 || echo "ESP nicht zurückgestellt – esp_tx.py mode normal" >&2
    pi "ip link set its0 down
        systemctl restart its-ocb
        ${start_record}" >/dev/null 2>&1 \
        || echo "its0 nicht wiederhergestellt – auf dem Pi: systemctl restart its-ocb" >&2
}

record_state="$(pi systemctl is-active its-record || true)"
trap restore EXIT

echo "its0 auf ${frequency} MHz ..."
pi "systemctl stop its-record
    set -a; [ -r /etc/default/its-ocb ] && . /etc/default/its-ocb; set +a
    /usr/bin/its-ocb-setup its0 ${frequency} >/dev/null"
# its-rx baut seinen Socket nach dem Ausfall des Interface alle 5 s neu auf
sleep 7

echo "ESP in den TX-Testmodus ..."
esp mode txtest | sed -n 's/^ *"channelMhz": /  ESP sendet auf /p'

before="$(pi cat /sys/class/net/its0/statistics/rx_packets)"
# Die Station muss aus einer vorigen Messung verschwunden sein, sonst steht dort ein alter Pegel
pi "iw dev its0 station del ${source_mac} 2>/dev/null || true"
esp send "${pcap}" --seconds "${seconds}" --rate 10 | sed -n 's/^ *"framesSent": /  gesendet (ESP-Zähler): /p'

read -r received signal <<<"$(pi "
    echo \$(( \$(cat /sys/class/net/its0/statistics/rx_packets) - ${before} ))
    iw dev its0 station get ${source_mac} 2>/dev/null | sed -n 's/^[[:space:]]*signal:[[:space:]]*\([-0-9]*\).*/\1/p'
" | tr '\n' ' ')"

echo "  empfangen (Pi):      ${received}"
if [[ -z "${signal}" ]]; then
    echo "Kein Empfangspegel: Der Pi hat keinen Rahmen von ${source_mac} gesehen." >&2
    echo "Entweder reicht die Strecke nicht, oder die Frequenzen passen nicht zusammen." >&2
    exit 1
fi
echo "  Empfangspegel (Pi):  ${signal} dBm"
echo
if [[ -z "${distance}" ]]; then
    echo "Kein Abstand angegeben – gemessen ist der Pegel, gerechnet wird damit:"
    echo "  python3 tools/rf-test/eirp.py --receiver ath9k --frequency ${frequency} \\"
    echo "      --rssi ${signal} --distance <Meter>"
    exit 0
fi
python3 "${tool_dir}/eirp.py" --receiver ath9k --frequency "${frequency}" \
    --rssi "${signal}" --distance "${distance}"
