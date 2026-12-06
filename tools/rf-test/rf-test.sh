#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Labortest der Funkkarte: der HackRF sendet 802.11a/p-Rahmen, der Pi empfängt (docs/rf-test.md).
#
#   tools/rf-test/rf-test.sh monitor <MHz> <10|20> <tx-vga> [sekunden]
#       Testrahmen, frisches mon0 auf der Frequenz, Mitschnitt mit FCS-Fehlern, Auswertung je Kette
#   tools/rf-test/rf-test.sh ocb <tx-vga> [sekunden]
#       Testrahmen im Betriebsweg: its0 bleibt im OCB-Modus, gezählt werden die Pakete am Netdev
#   tools/rf-test/rf-test.sh capture-mqtt [sekunden]
#       echte Rahmen eines entfernten Empfängers per MQTT mitschneiden (nur lesend, .env wie bei der MQTT-Brücke)
#   tools/rf-test/rf-test.sh replay <pcap> <tx-vga> [qpsk|bpsk]
#       echte Rahmen (pcap, Linktyp 105) je einmal in den Betriebsweg senden, its-rx-Dekodierung vorher/nachher
#
#   Über die Luft (Antenne am HackRF), nur im SRD-Band 5800–5850 MHz (ath9k: 5805 oder 5825), 10 MHz breit:
#   tools/rf-test/rf-test.sh --air [--amp] monitor <MHz> 10 <tx-vga> [sekunden]
#   tools/rf-test/rf-test.sh --air [--amp] ocb <MHz> <tx-vga> [sekunden]
#   tools/rf-test/rf-test.sh --air [--amp] replay <pcap> <MHz> <tx-vga> [qpsk|bpsk]
#       ocb und replay stellen its0 auf <MHz> und danach wieder auf die Betriebsfrequenz.
#       --amp schaltet den Sendeverstärker des HackRF zu (rund 10 dB mehr).
#
#   ITS_PI_HOST=<name>.local   Pflicht außer bei capture-mqtt
#   ITS_PI_ADDRESS=<ip>        falls mDNS nicht auflöst (Host-Schlüssel bleibt der von ITS_PI_HOST)
#
# Der HackRF sendet ohne --amp ohne Verstärker, immer mit höchstens 40 dB TX-VGA. Ohne --air nur per Kabel an die
# Karte anschließen, nie an eine Antenne. Ergebnisse unter build/rf-test/<zeit>-<test>/.
set -euo pipefail

project="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
tool_dir="${project}/tools/rf-test"
work_dir="${project}/build/rf-test"
max_tx_vga=40
mqtt_image=cits-bicycle/mqtt-bridge

# Über die Luft nur im SRD-Band (5725–5875 MHz, 25 mW EIRP). Ab 5800, weil its-ocb-setup nichts darunter
# annimmt; bis 5850, damit der 10-MHz-Kanal unter dem ITS-Band (ab 5855 MHz) bleibt.
air_minimum_mhz=5800
air_maximum_mhz=5850

usage() {
    sed -n '/^#   tools\/rf-test/,/^#   ITS_PI_ADDRESS/p' "${BASH_SOURCE[0]}" | sed 's/^#//' >&2
    exit 2
}

require_number() {
    local name="$1" value="$2" minimum="$3" maximum="$4"
    if [[ ! "${value}" =~ ^[0-9]+$ ]] || (( value < minimum || value > maximum )); then
        echo "${name} muss zwischen ${minimum} und ${maximum} liegen: ${value}" >&2
        exit 2
    fi
}

require_commands() {
    for command in "$@"; do
        command -v "${command}" >/dev/null || { echo "${command} fehlt" >&2; exit 1; }
    done
}

air=0
amp=0
while [[ "${1:-}" == --* ]]; do
    case "$1" in
        --air) air=1 ;;
        --amp) amp=1 ;;
        *) usage ;;
    esac
    shift
done
if (( amp && ! air )); then
    echo "--amp nur zusammen mit --air" >&2
    exit 2
fi

# Über die Luft nennen ocb und replay die Frequenz selbst: Sie kommt nie ungeprüft von its0
mode="${1:-}"
case "${mode}" in
    monitor)
        [[ $# -ge 4 && $# -le 5 ]] || usage
        frequency="$2"; bandwidth="$3"; tx_vga="$4"; seconds="${5:-10}"
        require_number "Frequenz (MHz)" "${frequency}" 5150 5925
        [[ "${bandwidth}" == 10 || "${bandwidth}" == 20 ]] || { echo "Kanalbreite muss 10 oder 20 sein" >&2; exit 2; }
        require_number "Dauer (s)" "${seconds}" 1 60
        air_frequency="${frequency}"
        ;;
    ocb)
        if (( air )); then
            [[ $# -ge 3 && $# -le 4 ]] || usage
            air_frequency="$2"; tx_vga="$3"; seconds="${4:-10}"
        else
            [[ $# -ge 2 && $# -le 3 ]] || usage
            tx_vga="$2"; seconds="${3:-10}"
        fi
        bandwidth=10
        require_number "Dauer (s)" "${seconds}" 1 60
        ;;
    capture-mqtt)
        [[ $# -le 2 ]] || usage
        (( ! air )) || { echo "--air gilt nur für monitor, ocb und replay" >&2; exit 2; }
        seconds="${2:-120}"
        require_number "Dauer (s)" "${seconds}" 1 3600
        ;;
    replay)
        if (( air )); then
            [[ $# -ge 4 && $# -le 5 ]] || usage
            air_frequency="$3"; tx_vga="$4"; replay_rate="${5:-qpsk}"
        else
            [[ $# -ge 3 && $# -le 4 ]] || usage
            tx_vga="$3"; replay_rate="${4:-qpsk}"
        fi
        replay_pcap="$(realpath -m "$2")"; bandwidth=10
        [[ -f "${replay_pcap}" ]] || { echo "pcap nicht gefunden: $2" >&2; exit 2; }
        [[ "${replay_rate}" == qpsk || "${replay_rate}" == bpsk ]] || { echo "Rate muss qpsk oder bpsk sein" >&2; exit 2; }
        ;;
    *)
        usage
        ;;
esac
if (( air )); then
    require_number "Frequenz über die Luft (MHz)" "${air_frequency}" "${air_minimum_mhz}" "${air_maximum_mhz}"
    [[ "${bandwidth}" == 10 ]] || { echo "Über die Luft nur 10 MHz breit" >&2; exit 2; }
fi
mkdir -p "${work_dir}"

# --- Mitschnitt per MQTT: braucht weder Pi noch HackRF ---
if [[ "${mode}" == capture-mqtt ]]; then
    require_commands docker
    [[ -f "${project}/.env" ]] || { echo ".env mit ITS_MQTT_* fehlt (siehe docs/mqtt-bridge.md)" >&2; exit 1; }
    [[ -f "${project}/build/mqtt/password" ]] || { echo "build/mqtt/password fehlt" >&2; exit 1; }
    if ! docker image inspect "${mqtt_image}" >/dev/null 2>&1; then
        echo "Image ${mqtt_image} fehlt: docker compose --profile sim-mqtt build mqtt-bridge" >&2
        exit 1
    fi
    capture_name="mqtt-$(date +%Y%m%d-%H%M%S).pcap"
    docker run --rm --user "$(id -u):$(id -g)" --env-file "${project}/.env" \
        -v "${project}/build/mqtt/password:/run/mqtt-password:ro" \
        -v "${tool_dir}/mqtt_capture.py:/opt/mqtt_capture.py:ro" \
        -v "${work_dir}:/out" \
        "${mqtt_image}" python -u /opt/mqtt_capture.py "/out/${capture_name}" --seconds "${seconds}"
    echo "Mitschnitt: build/rf-test/${capture_name} (enthält Daten fremder Stationen, nicht ins Git)"
    exit 0
fi

require_number "TX-VGA (dB)" "${tx_vga}" 0 "${max_tx_vga}"
if [[ -z "${ITS_PI_HOST:-}" ]]; then
    echo "ITS_PI_HOST fehlt, z.B. ITS_PI_HOST=pedalfunk-xxxxxx.local" >&2
    exit 2
fi
require_commands hackrf_transfer tshark python3 ssh scp

ssh_options=(-o "UserKnownHostsFile=${ITS_PI_KNOWN_HOSTS:-${project}/build/ssh/known_hosts}"
             -o "HostKeyAlias=${ITS_PI_HOST}" -o BatchMode=yes -o ConnectTimeout=10)
pi_target="root@${ITS_PI_ADDRESS:-${ITS_PI_HOST}}"

pi() {
    ssh "${ssh_options[@]}" "${pi_target}" "$@"
}

# Sendesignal erzeugen bzw. wiederverwenden, solange Generator und Quelle unverändert sind
if [[ "${mode}" == replay ]]; then
    iq_file="${work_dir}/replay-$(basename "${replay_pcap}" .pcap)-${replay_rate}.iq"
    if [[ ! -f "${iq_file}.json" || "${replay_pcap}" -nt "${iq_file}" || "${tool_dir}/dot11p_gen.py" -nt "${iq_file}" ]]; then
        python3 "${tool_dir}/dot11p_gen.py" "${iq_file}" --bandwidth 10 --rate "${replay_rate}" --gap-ms 3 \
            --pcap "${replay_pcap}"
    fi
else
    iq_file="${work_dir}/gen-${bandwidth}mhz-bpsk.iq"
    if [[ ! -f "${iq_file}.json" || "${tool_dir}/dot11p_gen.py" -nt "${iq_file}" ]]; then
        python3 "${tool_dir}/dot11p_gen.py" "${iq_file}" --bandwidth "${bandwidth}" --rate bpsk
    fi
fi
read -r sample_rate duration < <(python3 -c '
import json, sys
meta = json.load(open(sys.argv[1]))
print(meta["sample_rate"], meta["duration_s"])' "${iq_file}.json")

# Ohne -R: einmal senden (Replay). Mit Dauer: Datei in Schleife bis zum Ablauf.
# Ein Fehlstart oder Abriss des HackRF (z.B. wackeliges USB) darf nicht als "0 empfangen" durchgehen.
transmit() {
    local center_hz="$1" log="$2" loop_seconds="${3:-}" status=0
    # Letzte Sperre vor der Antenne, egal woher die Frequenz kommt
    if (( air && (center_hz < air_minimum_mhz * 1000000 || center_hz > air_maximum_mhz * 1000000) )); then
        echo "Über die Luft wird auf ${center_hz} Hz nicht gesendet (nur ${air_minimum_mhz}–${air_maximum_mhz} MHz)" >&2
        return 1
    fi
    if [[ -n "${loop_seconds}" ]]; then
        timeout "${loop_seconds}" hackrf_transfer -t "${iq_file}" -f "${center_hz}" -s "${sample_rate}" \
            -b "${sample_rate}" -a "${amp}" -x "${tx_vga}" -R > "${log}" 2>&1 || status=$?
        # timeout meldet 124, wenn die Zeit regulär abgelaufen ist
        (( status == 124 )) && status=0
    else
        hackrf_transfer -t "${iq_file}" -f "${center_hz}" -s "${sample_rate}" -b "${sample_rate}" \
            -a "${amp}" -x "${tx_vga}" > "${log}" 2>&1 || status=$?
    fi
    if (( status != 0 )) || grep -qE '\(\) failed' "${log}"; then
        echo "HackRF-Fehler (Exit-Code ${status}), Sendelog ${log}:" >&2
        grep -E 'failed|not found' "${log}" | head -3 >&2
        return 1
    fi
}

ocb_frequency() {
    local frequency width
    read -r frequency width < <(pi "iw dev its0 info | sed -n 's/.*channel [0-9]* (\([0-9]*\) MHz), width: \([0-9]*\) MHz.*/\1 \2/p'")
    if [[ "${width:-}" != 10 ]]; then
        echo "its0 ist nicht im OCB-Modus mit 10 MHz" >&2
        exit 1
    fi
    echo "${frequency}"
}

# Über die Luft: its0 für ocb und replay auf die SRD-Frequenz und am Ende in jedem Fall zurück in den Betrieb.
# its-record hält so lange an, sonst bricht sein Mitschnitt beim Umschalten ab.
record_state=inactive
switch_its0() {
    record_state="$(pi systemctl is-active its-record || true)"
    trap restore_its0 EXIT
    echo "its0 auf ${air_frequency} MHz (über die Luft) ..."
    pi "systemctl stop its-record
        set -a; [ -r /etc/default/its-ocb ] && . /etc/default/its-ocb; set +a
        /usr/bin/its-ocb-setup its0 ${air_frequency} >/dev/null"
    # its-rx baut seinen Socket nach dem Ausfall des Interface alle 5 s neu auf
    sleep 7
}

restore_its0() {
    local start_record=""
    [[ "${record_state}" == active ]] && start_record="systemctl start its-record"
    pi "ip link set its0 down
        systemctl restart its-ocb
        ${start_record}
        echo \"its0 wiederhergestellt: \$(iw dev its0 info | grep channel | xargs)\"" \
        || echo "its0 nicht wiederhergestellt – auf dem Pi: systemctl restart its-ocb" >&2
}

if (( air )); then
    out_suffix="-air"
    (( amp )) && out_suffix+="-amp"
    [[ "${mode}" == monitor ]] || switch_its0
else
    out_suffix=""
fi

# --- Replay echter Rahmen im Betriebsweg ---
if [[ "${mode}" == replay ]]; then
    frequency="$(ocb_frequency)"
    out_dir="${work_dir}/$(date +%Y%m%d-%H%M%S)-replay-${frequency}-x${tx_vga}-${replay_rate}${out_suffix}"
    mkdir -p "${out_dir}"
    rx_before="$(pi cat /sys/class/net/its0/statistics/rx_packets)"
    stats_before="$(pi python3 - < "${tool_dir}/its_rx_stats.py")"
    transmit "$(( frequency * 1000000 ))" "${out_dir}/tx.log"
    # its-rx veröffentlicht die Statistik zeitversetzt
    sleep 2
    rx_after="$(pi cat /sys/class/net/its0/statistics/rx_packets)"
    stats_after="$(pi python3 - < "${tool_dir}/its_rx_stats.py")"
    python3 "${tool_dir}/replay_summary.py" "${replay_pcap}" "${iq_file}.json" "${stats_before}" "${stats_after}" \
        "${rx_before}" "${rx_after}" | tee "${out_dir}/summary.txt"
    echo "its0 gesendet: $(pi cat /sys/class/net/its0/statistics/tx_packets) (seit Start)" | tee -a "${out_dir}/summary.txt"
    exit 0
fi

read -r source_mac expected < <(python3 -c '
import json, sys
meta = json.load(open(sys.argv[1]))
print(meta["source_mac"], round(meta["frames"] * float(sys.argv[2]) / meta["duration_s"]))' "${iq_file}.json" "${seconds}")

# --- Testrahmen im Betriebsweg ---
if [[ "${mode}" == ocb ]]; then
    frequency="$(ocb_frequency)"
    out_dir="${work_dir}/$(date +%Y%m%d-%H%M%S)-ocb-${frequency}-x${tx_vga}${out_suffix}"
    mkdir -p "${out_dir}"
    before="$(pi cat /sys/class/net/its0/statistics/rx_packets)"
    transmit "$(( frequency * 1000000 ))" "${out_dir}/tx.log" "${seconds}"
    pi "
        echo \"its0 empfangen: \$(( \$(cat /sys/class/net/its0/statistics/rx_packets) - ${before} )) von ~${expected} gesendeten\"
        echo \"its0 gesendet:  \$(cat /sys/class/net/its0/statistics/tx_packets) (seit Start)\"
        iw dev its0 station get ${source_mac} 2>/dev/null | sed -n 's/^\s*signal:\s*/Pegel (dBm):    /p'
    " | tee "${out_dir}/summary.txt"
    exit 0
fi

# --- Testrahmen im Monitor ---
out_dir="${work_dir}/$(date +%Y%m%d-%H%M%S)-monitor-${frequency}-${bandwidth}-x${tx_vga}${out_suffix}"
mkdir -p "${out_dir}"
if [[ "${bandwidth}" == 10 ]]; then width_argument=10MHz; else width_argument=NOHT; fi

# Pi: Dienste anhalten, its0 ab, frisches mon0 (ein aus OCB umgewandeltes its0 liefert im Monitor nichts),
# mitschneiden, danach OCB wiederherstellen – auch bei Abbruch
pi "bash -s" > "${out_dir}/pi.log" 2>&1 <<PI &
set -u
restore() {
    iw dev mon0 del 2>/dev/null
    ip link set its0 down
    systemctl restart its-ocb
    systemctl start its-rx its-record
    echo "wiederhergestellt: \$(iw dev its0 info | grep channel | xargs), gesendet: \$(cat /sys/class/net/its0/statistics/tx_packets)"
}
trap restore EXIT
[[ -d /sys/class/net/its0/phy80211 ]] || { echo "its0 ist keine Funkkarte"; exit 1; }
systemctl stop its-record its-rx
ip link set its0 down
iw phy phy0 interface add mon0 type monitor flags fcsfail control otherbss
sysctl -qw net.ipv6.conf.mon0.disable_ipv6=1 2>/dev/null
ip link set mon0 up
iw dev mon0 set freq ${frequency} ${width_argument} || { echo "Frequenz abgelehnt"; exit 1; }
iw dev mon0 info | grep channel
# Alte Datei weg: mit fs.protected_regular darf auch root eine fremde Datei in /tmp nicht neu öffnen.
# -Z root, damit tcpdump nicht als eigener Benutzer schreibt und der nächste Lauf wieder daran scheitert.
rm -f /tmp/rf-test.pcap
timeout $(( seconds + 4 )) tcpdump -Z root -i mon0 -s 256 -w /tmp/rf-test.pcap 2>/tmp/rf-test-tcpdump.log &
capture_pid=\$!
sleep 1
if ! kill -0 \$capture_pid 2>/dev/null; then
    echo "tcpdump läuft nicht: \$(cat /tmp/rf-test-tcpdump.log)"
    exit 1
fi
echo bereit
wait
PI
pi_pid=$!
until grep -qE "bereit|abgelehnt|keine Funkkarte|läuft nicht" "${out_dir}/pi.log" || ! kill -0 "${pi_pid}" 2>/dev/null; do
    sleep 0.3
done
if grep -q bereit "${out_dir}/pi.log"; then
    transmit "$(( frequency * 1000000 ))" "${out_dir}/tx.log" "${seconds}"
fi
wait "${pi_pid}" || true
cat "${out_dir}/pi.log"
scp -q "${ssh_options[@]}" "${pi_target}:/tmp/rf-test.pcap" "${out_dir}/rx.pcap"
python3 "${tool_dir}/rf_summary.py" "${out_dir}/rx.pcap" "${iq_file}.json" --expected "${expected}" \
    | tee "${out_dir}/summary.txt"
