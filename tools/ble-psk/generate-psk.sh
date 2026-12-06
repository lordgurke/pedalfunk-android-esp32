#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Erzeugt den BLE-PSK (32 Byte, hex) für its-rx und die Android-App – einmalig.
#
#   docker compose run --rm build-native bash tools/ble-psk/generate-psk.sh
#
# Ergebnis: build/ble/psk.hex (nicht im Git). Auf den Pi nach /etc/credstore/ble-psk (root, 0600);
# der App-Build bettet dieselbe Datei ein.
set -euo pipefail

target_dir="${1:-/workspace/build/ble}"
target="${target_dir}/psk.hex"

mkdir -p "${target_dir}"
chmod 700 "${target_dir}"
if [[ -e "${target}" ]]; then
    echo "PSK existiert bereits: ${target} – nicht überschrieben (sonst passt die App nicht mehr)" >&2
    exit 1
fi
( umask 077 && openssl rand -hex 32 > "${target}" )
echo "PSK erzeugt: ${target}"
