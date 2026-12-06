#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

#
# Baut das Image maps-publisher aus dem aktuellen Commit und schiebt es in die Registry,
# einmal mit dem Commit-Hash als Tag und einmal als "latest".
#
#   tools/maps-publisher/push-image.sh
#
# Das Ziel steht als MAPS_REPOSITORY in der .env (ohne Tag). Der Login an der
# Registry muss vorher mit "docker login" erfolgt sein.
set -euo pipefail

cd "$(dirname "${BASH_SOURCE[0]}")/../.."

#
# Liest einen Wert aus der .env, ohne die Datei als Shell-Code auszuführen.
# Eine gleichnamige Umgebungsvariable hat Vorrang.
#
read_setting() {
    local settingName="$1"

    if [[ -n "${!settingName:-}" ]]; then
        printf '%s' "${!settingName}"
        return
    fi

    [[ -f .env ]] || return 0
    sed -n "s/^${settingName}=//p" .env | tail -n 1
}

repository="$(read_setting MAPS_REPOSITORY)"

if [[ "${repository}" != */* ]]; then
    echo "MAPS_REPOSITORY fehlt in der .env oder nennt keine Registry (siehe .env.example)." >&2
    exit 1
fi

# Der Tag soll genau den Stand im Image benennen
if [[ -n "$(git status --porcelain)" ]]; then
    echo "Der Arbeitsbaum hat uncommittete Änderungen. Erst committen, dann pushen." >&2
    exit 1
fi

commitTag="$(git rev-parse --short HEAD)"

MAPS_REPOSITORY="${repository}" MAPS_TAG="${commitTag}" docker compose --profile build build maps-publisher
docker tag "${repository}:${commitTag}" "${repository}:latest"

docker push "${repository}:${commitTag}"
docker push "${repository}:latest"

echo
echo "Fertig: ${repository}:${commitTag} (auch als latest)"
