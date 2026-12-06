#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Regionskarten für die Karten-Verteilung bauen und ablegen (docs/karten-verteilung.md).
# Läuft einmal durch; den Takt gibt der Host vor (systemd-Timer oder Cron).
#
#   MAPS_SOURCE_URL   Auszug im PBF-Format (Default: DACH von Geofabrik, ca. 6 GB)
#   MAPS_REGIONS      nur diese Regionen bauen, durch Komma getrennt (Default: alle; zum Testen mit kleinem Auszug)
#   MAPS_KEEP_DAYS    so lange bleiben abgelöste Kartendateien liegen (Default: 14)
#   MAPS_REFRESH_DAYS ein Auszug, der jünger ist, wird nicht neu geladen (Default: 7; 0 = immer nachfragen)
#
# Ablage: /maps (im Compose-Dienst das Verzeichnis MAPS_DIR). Schlüssel: build/map-key/private.pem,
# siehe tools/map-key/generate-key.sh. Der Auszug und die gefilterten Dateien bleiben in build/maps/.
#
# Im eigenständigen Image (docker/maps-publisher) liegen Werkzeuge, Schlüssel und Cache woanders:
#   MAPS_TOOLS_DIR    Verzeichnis mit build_regions.py (Default: /workspace/tools/roadmap)
#   MAPS_KEY_FILE     privater Schlüssel (Default: /workspace/build/map-key/private.pem)
#   MAPS_CACHE_DIR    Auszug und gefilterte Dateien (Default: /workspace/build/maps)
#   MAPS_OUTPUT_DIR   Ablage (Default: /maps)
#
# Kartendaten: © OpenStreetMap-Mitwirkende, ODbL
set -euo pipefail

workspace="/workspace"
source_url="${MAPS_SOURCE_URL:-https://download.geofabrik.de/europe/dach-latest.osm.pbf}"
regions="${MAPS_REGIONS:-}"
keep_days="${MAPS_KEEP_DAYS:-14}"
refresh_days="${MAPS_REFRESH_DAYS:-7}"
tools="${MAPS_TOOLS_DIR:-${workspace}/tools/roadmap}"
output="${MAPS_OUTPUT_DIR:-/maps}"
key="${MAPS_KEY_FILE:-${workspace}/build/map-key/private.pem}"
cache="${MAPS_CACHE_DIR:-${workspace}/build/maps}"

if [[ ! "${source_url}" =~ ^https:// ]]; then
    echo "MAPS_SOURCE_URL muss mit https:// beginnen" >&2
    exit 2
fi
if [[ ! "${regions}" =~ ^([A-Z]{2}(-[A-Z0-9]{1,3})?(,[A-Z]{2}(-[A-Z0-9]{1,3})?)*)?$ ]]; then
    echo "MAPS_REGIONS: Regions-IDs durch Komma getrennt, z.B. DE-NW,DE-HE" >&2
    exit 2
fi
if [[ ! "${keep_days}" =~ ^[0-9]{1,4}$ ]]; then
    echo "MAPS_KEEP_DAYS: ganze Zahl" >&2
    exit 2
fi
if [[ ! "${refresh_days}" =~ ^[0-9]{1,4}$ ]]; then
    echo "MAPS_REFRESH_DAYS: ganze Zahl" >&2
    exit 2
fi
if [[ ! -s "${key}" ]]; then
    echo "Schlüssel fehlt: ${key} – einmalig erzeugen mit tools/map-key/generate-key.sh" >&2
    exit 2
fi
if [[ ! -d "${output}" || ! -w "${output}" ]]; then
    echo "Ablage ${output} fehlt oder ist nicht beschreibbar (MAPS_DIR)" >&2
    exit 2
fi

mkdir -p "${cache}"
# Zwei Läufe gleichzeitig würden sich Auszug und Ablage gegenseitig zerschießen
exec 9> "${cache}/.lock"
if ! flock --nonblock 9; then
    echo "Es läuft bereits ein Kartenbau" >&2
    exit 1
fi

# Je Quelle ein eigener Auszug im Cache
name="$(basename "${source_url}" | sed -E 's/[^A-Za-z0-9_.-]/_/g')"
extract="${cache}/${name}"
roads="${cache}/${name%.osm.pbf}-roads.osm.pbf"
boundaries="${cache}/${name%.osm.pbf}-boundaries.osm.pbf"

# Die Änderungszeit des Auszugs ist die des Servers (--remote-time), also sein Alter
if [[ -s "${extract}" && -z "$(find "${extract}" -mmin "+$((refresh_days * 1440))")" && "${refresh_days}" != 0 ]]; then
    echo "Auszug ist jünger als ${refresh_days} Tage – kein Download"
else
    echo "Lade ${source_url} (nur wenn neuer) …"
    rm -f "${extract}.part"
    time_condition=()
    if [[ -s "${extract}" ]]; then
        time_condition=(--time-cond "${extract}")
    fi
    curl --fail --location --proto '=https' --remote-time "${time_condition[@]}" --output "${extract}.part" "${source_url}"
    if [[ -s "${extract}.part" ]]; then
        mv "${extract}.part" "${extract}"
    else
        rm -f "${extract}.part"
        echo "Auszug unverändert"
    fi
fi

osm_timestamp="$(osmium fileinfo --get header.option.osmosis_replication_timestamp "${extract}" 2>/dev/null || true)"
if [[ -z "${osm_timestamp}" ]]; then
    osm_timestamp="$(osmium fileinfo --get header.option.timestamp "${extract}" 2>/dev/null || true)"
fi
if [[ -z "${osm_timestamp}" ]]; then
    echo "Der Auszug nennt seinen Datenstand nicht (Kopf ohne Zeitstempel)" >&2
    exit 1
fi
echo "Datenstand: ${osm_timestamp}"

if [[ ! -s "${roads}" || "${roads}" -ot "${extract}" ]]; then
    echo "Filtere Straßen …"
    osmium tags-filter --overwrite --output "${roads}.part.osm.pbf" "${extract}" w/highway
    mv "${roads}.part.osm.pbf" "${roads}"
fi
if [[ ! -s "${boundaries}" || "${boundaries}" -ot "${extract}" ]]; then
    echo "Filtere Grenzen …"
    osmium tags-filter --overwrite --output "${boundaries}.part.osm.pbf" "${extract}" \
        r/admin_level=4 r/ISO3166-1=LI
    mv "${boundaries}.part.osm.pbf" "${boundaries}"
fi

python3 "${tools}/build_regions.py" \
    --roads "${roads}" \
    --boundaries "${boundaries}" \
    --output "${output}" \
    --key "${key}" \
    --osm-timestamp "${osm_timestamp}" \
    --regions "${regions}" \
    --keep-days "${keep_days}"
