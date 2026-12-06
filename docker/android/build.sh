#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Android-Build im Container: Unit-Tests + signierte Release-APK -> dist/pedalfunk-esp32.apk
set -euo pipefail

workspace="/workspace"
key_dir="${workspace}/build/android"

if [[ ! -f "${workspace}/build/ble/psk.hex" ]]; then
    echo "PSK fehlt: erst 'docker compose run --rm build-native bash tools/ble-psk/generate-psk.sh'" >&2
    exit 1
fi

# Eigener Signierschlüssel – einmalig, nie im Git; ohne ihn lassen sich Updates nicht installieren
mkdir -p "${key_dir}"
chmod 700 "${key_dir}"
if [[ ! -f "${key_dir}/release.keystore" ]]; then
    password="$(head -c 48 /dev/urandom | base64 | tr -dc 'A-Za-z0-9' | head -c 32)"
    keytool -genkeypair -storetype PKCS12 -keystore "${key_dir}/release.keystore" \
        -storepass "${password}" -keypass "${password}" -alias its-warner \
        -keyalg RSA -keysize 3072 -validity 10000 -dname "CN=ITS-Warner" >/dev/null
    ( umask 077 && printf 'storeFile=%s\nstorePassword=%s\nkeyAlias=its-warner\nkeyPassword=%s\n' \
        "${key_dir}/release.keystore" "${password}" "${password}" > "${key_dir}/keystore.properties" )
    echo "Signierschlüssel erzeugt: ${key_dir}/release.keystore"
fi

cd "${workspace}/android"
gradle --no-daemon --console=plain testDebugUnitTest assembleRelease

# JNI-Symbole gegen das Kotlin-Paket prüfen: Sie tragen den Paketnamen im Symbolnamen. Passt er nicht,
# baut alles grün und die App stürzt erst beim ersten Aufruf ab (UnsatisfiedLinkError).
# Verglichen werden ganze Symbolnamen – ein Teilstring-Vergleich würde "foo" in "fooXX" durchgehen lassen.
namespace="$(sed -n 's/^ *namespace = "\(.*\)"/\1/p' app/build.gradle.kts)"
if [[ -z "${namespace}" ]]; then
    echo "JNI-Prüfung: namespace nicht aus app/build.gradle.kts lesbar" >&2
    exit 1
fi
prefix="Java_$(printf '%s' "${namespace}" | tr '.' '_')_engine_NativeEngine_"
library="$(find app/build/intermediates/cxx -name libitsengine.so -path '*arm64-v8a*' | head -1)"
nm_tool="$(ls /opt/android-sdk/ndk/*/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-nm 2>/dev/null | head -1)"
if [[ -z "${library}" || -z "${nm_tool}" ]]; then
    echo "JNI-Prüfung nicht möglich: libitsengine.so oder llvm-nm fehlt" >&2
    exit 1
fi
exported="$("${nm_tool}" --defined-only --extern-only --format=just-symbols "${library}")"
native_source="app/src/main/java/${namespace//.//}/engine/NativeEngine.kt"
methods="$(sed -n 's/^ *external fun \([A-Za-z0-9_]*\).*/\1/p' "${native_source}")"
# Ohne Methodenliste prüft die Schleife nichts und meldete stillschweigend Erfolg
if [[ -z "${methods}" ]]; then
    echo "JNI-Prüfung: keine 'external fun' in ${native_source} gefunden" >&2
    exit 1
fi
missing=0
while read -r method; do
    [[ -z "${method}" ]] && continue
    if ! printf '%s\n' "${exported}" | grep -qx "${prefix}${method}"; then
        echo "JNI-Symbol fehlt in libitsengine.so: ${prefix}${method}" >&2
        missing=1
    fi
done < <(printf '%s\n' "${methods}")
if [[ "${missing}" -ne 0 ]]; then
    echo "Paket und jni_bridge.cpp passen nicht zusammen." >&2
    exit 1
fi
echo "JNI-Symbole stimmen mit ${namespace} überein"

mkdir -p "${workspace}/dist"
cp app/build/outputs/apk/release/app-release.apk "${workspace}/dist/pedalfunk-esp32.apk"
ls -l "${workspace}/dist/pedalfunk-esp32.apk"
