#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Wertet eine aufgezeichnete Fahrt gegen die Straßenkarte aus (siehe docs/aufzeichnung.md).
#
#   tools/ride/evaluate.sh <aufzeichnung.csv.gz> [karte.cbrm]
#
# Ergebnisse landen neben der Aufzeichnung: <name>.report.txt, <name>.table.csv, <name>.timeline.json.
# Aufzeichnung und Karte müssen im Projektverzeichnis liegen (z.B. build/rides/), weil die Werkzeuge
# in Containern laufen. Vorher einmal "docker compose run --rm build-native" (baut its-map-query).
set -euo pipefail

if [[ $# -lt 1 || $# -gt 2 ]]; then
    echo "Aufruf: $0 <aufzeichnung.csv.gz> [karte.cbrm]" >&2
    exit 2
fi
project="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
recording="$(realpath --relative-to="$project" "$1")"
map="$(realpath --relative-to="$project" "${2:-$project/dist/nrw.cbrm}")"
for path in "$recording" "$map"; do
    if [[ "$path" == ..* || ! -f "$project/$path" ]]; then
        echo "Nicht im Projektverzeichnis gefunden: $path" >&2
        exit 2
    fi
done
base="${recording%.csv.gz}"
cd "$project"

docker compose run --rm -T scenario python tools/ride/ride_report.py positions "$recording" > "$base.positions.csv"
docker compose run --rm -T build-native build/native/its-map-query --map "$map" < "$base.positions.csv" > "$base.map.csv"
docker compose run --rm -T scenario python tools/ride/ride_report.py report "$recording" "$base.map.csv" \
    --csv "$base.table.csv" --timeline "$base.timeline.json" | tee "$base.report.txt"
rm -f "$base.positions.csv"
