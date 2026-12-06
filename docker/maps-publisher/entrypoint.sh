#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Einstieg des Images maps-publisher (deploy/maps-publisher/README.md). Läuft einmal durch und endet.
#
#   publish   Bucket prüfen, Karten bauen, mit dem Bucket abgleichen (Default)
#   sync      nur abgleichen, ohne neu zu bauen
#   check     nur Einstellungen, Schlüssel und Bucket prüfen, nichts ändern
#
# Rückgabe: 0 in Ordnung, 1 Fehler im Lauf (Netz, S3, Kartenbau, paralleler Lauf), 2 falsche Einstellungen
set -euo pipefail

action="${1:-publish}"
tools="/opt/pedalfunk-maps"
key="${MAPS_KEY_FILE:-/run/secrets/map-key}"
cache="${MAPS_CACHE_DIR:-/cache}"
output="${MAPS_OUTPUT_DIR:-/maps}"

s3_sync() {
    python3 "${tools}/roadmap/s3_sync.py" "$1" --output "${output}" --key "${key}"
}

case "${action}" in
    publish|sync|check) ;;
    *)
        echo "Aufruf: publish | sync | check" >&2
        exit 2
        ;;
esac

if [[ ! -r "${key}" ]]; then
    echo "Schlüssel fehlt oder ist für UID $(id -u) nicht lesbar: ${key}" >&2
    exit 2
fi
for directory in "${cache}" "${output}"; do
    if [[ ! -d "${directory}" || ! -w "${directory}" ]]; then
        echo "Verzeichnis fehlt oder ist für UID $(id -u) nicht beschreibbar: ${directory}" >&2
        exit 2
    fi
done

if [[ "${action}" == "check" ]]; then
    s3_sync check
    exit 0
fi

# Bau und Abgleich gehören zusammen: Ein zweiter Lauf dazwischen lüde einen halben Stand hoch.
# (publish-maps.sh sperrt zusätzlich seinen Cache, mit einer eigenen Datei.)
exec 8> "${cache}/.publish.lock"
if ! flock --nonblock 8; then
    echo "Es läuft bereits ein Lauf" >&2
    exit 1
fi

if [[ "${action}" == "publish" ]]; then
    # Erst prüfen, dann 20 Minuten rechnen
    s3_sync check
    s3_sync restore
    bash "${tools}/publish-maps.sh"
fi
s3_sync sync
