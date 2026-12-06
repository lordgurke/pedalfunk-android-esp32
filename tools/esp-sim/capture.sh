#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Schneidet ein Szenario als USB-Mitschnitt mit (docs/esp32.md): its-sim spielt die Zeitleiste,
# esp-sim stellt den ESP32 nach und legt die eigene Fahrt aus derselben Zeitleiste dazu (Typ 0x11).
#
#   tools/esp-sim/capture.sh <zeitleiste.json> <ziel.pfusb> [sekunden]
#
# Die Zeitleiste kommt von tools/scenario (docs/simulator.md). Ohne Positionen wäre der Mitschnitt für
# die Wiedergabe wertlos: Die App hätte keinen Fix und bewertete nichts.
#
# Beides muss im Projektverzeichnis liegen, weil die Werkzeuge im Container laufen. Vorher einmal
# "docker compose run --rm build-native" (baut its-sim) und "docker compose build esp-sim".
set -euo pipefail

if [[ $# -lt 2 || $# -gt 3 ]]; then
    echo "Aufruf: $0 <zeitleiste.json> <ziel.pfusb> [sekunden]" >&2
    exit 2
fi
project="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
timeline="$(realpath --relative-to="$project" "$1")"
target="$2"
seconds="${3:-}"
if [[ "$timeline" == ..* || ! -f "$project/$timeline" ]]; then
    echo "Zeitleiste nicht im Projektverzeichnis gefunden: $timeline" >&2
    exit 2
fi
cd "$project"

# Ohne Längenangabe die Dauer der Zeitleiste plus Luft für den versetzten Start von its-sim
if [[ -z "$seconds" ]]; then
    seconds="$(python3 -c "import json,sys; print(round(json.load(open(sys.argv[1]))['duration'] + 15))" "$timeline")"
fi

# Eigener Container statt "docker compose run esp-sim": Dessen depends_on startet its-sim-esp mit dem
# eingebauten Szenario, nicht mit dieser Zeitleiste – der Mitschnitt enthielte dann die falschen Frames.
sim="pf-capture-$$"
cleanup() { docker rm -f "$sim" >/dev/null 2>&1 || true; }
trap cleanup EXIT

# its-sim wartet, damit esp-sim schon lauscht, wenn der erste Frame kommt: An dem richtet esp-sim die
# eigene Fahrt aus (siehe esp_sim.py). Ohne --loop, sonst träfe esp-sim das Szenario mitten im Durchlauf.
docker run -d --name "$sim" --cap-drop ALL --cap-add NET_RAW \
    -v "$project/build/native:/opt/its/bin:ro" -v "$project:/workspace:ro" \
    cits-bicycle/build-native \
    sh -c "sleep 10; exec /opt/its/bin/its-sim --interface lo --play /workspace/$timeline" >/dev/null

echo "its-sim spielt $timeline, Mitschnitt läuft ${seconds} s ..." >&2
docker run --rm --network "container:$sim" --cap-drop ALL --cap-add NET_RAW \
    -e PYTHONPATH=/opt/mqtt-bridge -w /opt/esp-sim \
    -v "$project/tools/esp-sim:/opt/esp-sim:ro" -v "$project/tools/mqtt-bridge:/opt/mqtt-bridge:ro" \
    -v "$project:/workspace:ro" \
    cits-bicycle/mqtt-bridge \
    python -u esp_sim.py --interface lo --capture - --scenario "/workspace/$timeline" \
        --duration "$seconds" > "$target"

echo "Mitschnitt: $target" >&2
