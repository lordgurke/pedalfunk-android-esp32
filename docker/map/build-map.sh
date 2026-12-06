#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Straßenkarte im Container bauen: lädt den OSM-Auszug (einmalig), filtert die Straßen, schreibt dist/<name>.cbrm
#
#   MAP_URL   Auszug im PBF-Format (Default: Nordrhein-Westfalen von Geofabrik, ca. 900 MB)
#   MAP_NAME  Name der Ausgabedatei ohne Endung (Default: nrw)
#
# Kartendaten: © OpenStreetMap-Mitwirkende, ODbL
set -euo pipefail

workspace="/workspace"
map_url="${MAP_URL:-https://download.geofabrik.de/europe/germany/nordrhein-westfalen-latest.osm.pbf}"
map_name="${MAP_NAME:-nrw}"
cache="${workspace}/build/map"

if [[ ! "${map_name}" =~ ^[A-Za-z0-9_-]{1,40}$ ]]; then
    echo "MAP_NAME: nur Buchstaben, Ziffern, _ und -" >&2
    exit 2
fi
if [[ ! "${map_url}" =~ ^https:// ]]; then
    echo "MAP_URL muss mit https:// beginnen" >&2
    exit 2
fi

mkdir -p "${cache}" "${workspace}/dist"
extract="${cache}/${map_name}.osm.pbf"
roads="${cache}/${map_name}-roads.osm.pbf"

if [[ ! -s "${extract}" ]]; then
    echo "Lade ${map_url} …"
    curl --fail --location --proto '=https' --output "${extract}.part" "${map_url}"
    mv "${extract}.part" "${extract}"
fi

echo "Filtere Straßen …"
osmium tags-filter --overwrite --output "${roads}" "${extract}" w/highway

echo "Baue Karte …"
python3 "${workspace}/tools/roadmap/build_roadmap.py" "${roads}" "${workspace}/dist/${map_name}.cbrm"
ls -l "${workspace}/dist/${map_name}.cbrm"
