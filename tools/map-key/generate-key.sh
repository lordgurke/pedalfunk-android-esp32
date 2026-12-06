#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Erzeugt den Ed25519-Schlüssel, mit dem der Karten-Index signiert wird – einmalig.
#
#   docker compose run --rm publish-maps bash tools/map-key/generate-key.sh
#
# Ergebnis in build/map-key/ (nicht im Git):
#   private.pem   bleibt beim Kartenbau, gehört in kein Image und kein Repository
#   public.b64    öffentlicher Schlüssel (32 Byte, base64) – den bettet der App-Build ein
set -euo pipefail

target_dir="${1:-/workspace/build/map-key}"
private_key="${target_dir}/private.pem"
public_key="${target_dir}/public.b64"

mkdir -p "${target_dir}"
chmod 700 "${target_dir}"
if [[ -e "${private_key}" ]]; then
    echo "Schlüssel existiert bereits: ${private_key} – nicht überschrieben (sonst lehnen ausgelieferte Apps den Index ab)" >&2
    exit 1
fi
( umask 077 && openssl genpkey -algorithm ED25519 -out "${private_key}" )
# Die letzten 32 Byte der DER-Form sind der rohe Schlüssel
openssl pkey -in "${private_key}" -pubout -outform DER | tail -c 32 | base64 > "${public_key}"
echo "Schlüssel erzeugt: ${private_key}"
echo "Öffentlicher Schlüssel: $(cat "${public_key}")"
