#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Wertet eine Sitzung von its-record.service oder einen USB-Mitschnitt des ESP32 aus
# (siehe docs/mitschnitt.md).
#
#   tools/record/report.sh <sitzung|mitschnitt.pfusb> [cyclist|car|pedestrian] [karte.cbrm]
#
# Ohne Karte fehlen Brücken-, Kreisverkehr- und Radweg-Regel, dann können die ausgewiesenen Warnungen
# von denen der Fahrt abweichen. Vorgabe ist dist/nrw.cbrm, falls vorhanden.
#
# Ergebnisse landen in der Sitzung bzw. neben der Datei: report.txt, report.gpx, timeline.csv. Beides muss im
# Projektverzeichnis liegen (z.B. build/records/), weil das Werkzeug im Container läuft. Vorher einmal
# "docker compose run --rm build-native" (baut its-record-report).
set -euo pipefail

if [[ $# -lt 1 || $# -gt 3 ]]; then
    echo "Aufruf: $0 <sitzung|mitschnitt.pfusb> [cyclist|car|pedestrian] [karte.cbrm]" >&2
    exit 2
fi
project="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
session="$(realpath --relative-to="$project" "$1")"
role="${2:-cyclist}"
map="${3:-dist/nrw.cbrm}"
if [[ "$session" == ..* || ! -e "$project/$session" ]]; then
    echo "Nicht im Projektverzeichnis gefunden: $session" >&2
    exit 2
fi
if [[ ! "$role" =~ ^(cyclist|car|pedestrian)$ ]]; then
    echo "Rolle muss cyclist, car oder pedestrian sein: $role" >&2
    exit 2
fi
cd "$project"

# Uhrzeiten im Bericht in der Zeitzone dieses Rechners
map_option=()
if [[ -f "$project/$map" ]]; then
    map_option=(--map "$map")
else
    echo "Hinweis: keine Karte unter $map – ohne sie fehlen Brücken-, Kreisverkehr- und Radweg-Regel." >&2
fi
docker compose run --rm -T build-native build/native/its-record-report "$session" --role "$role" \
    --utc-offset "$(date +%z)" "${map_option[@]}"
