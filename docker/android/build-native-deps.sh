#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Baut Boost (Header + date_time), GeographicLib und OpenSSL (libcrypto) statisch für Android
# nach ${ANDROID_DEPS_PREFIX}.
# Die Lizenztexte für die Lizenzseite der App landen in ${ANDROID_DEPS_LICENSES}.
# Läuft nur beim Bau des Images (docker/android/Dockerfile), Quellarchive liegen unter /tmp/deps.
set -euo pipefail

: "${ANDROID_NDK_ROOT:?}" "${ANDROID_ABI:?}" "${ANDROID_API:?}" "${ANDROID_DEPS_PREFIX:?}" "${ANDROID_DEPS_LICENSES:?}"
: "${BOOST_VERSION:?}" "${GEOGRAPHICLIB_VERSION:?}" "${OPENSSL_VERSION:?}"

toolchain_bin="${ANDROID_NDK_ROOT}/toolchains/llvm/prebuilt/linux-x86_64/bin"
source_dir="/tmp/deps"
jobs="$(nproc)"

case "${ANDROID_ABI}" in
    arm64-v8a) clang_target="aarch64-linux-android" b2_architecture="arm" openssl_target="android-arm64" ;;
    *) echo "ABI ${ANDROID_ABI} wird nicht unterstützt" >&2; exit 2 ;;
esac

# --- GeographicLib (CMake mit NDK-Toolchain) ---
geographiclib_source="${source_dir}/geographiclib-${GEOGRAPHICLIB_VERSION}"
tar -xzf "${source_dir}/geographiclib.tar.gz" -C "${source_dir}"
cmake -S "${geographiclib_source}" -B "${geographiclib_source}/build" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="${ANDROID_NDK_ROOT}/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI="${ANDROID_ABI}" \
    -DANDROID_PLATFORM="android-${ANDROID_API}" \
    -DANDROID_STL=c++_static \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="${ANDROID_DEPS_PREFIX}" \
    -DBUILD_SHARED_LIBS=OFF \
    -DBUILD_MANPAGES=OFF \
    -DBUILD_DOCUMENTATION=OFF \
    -DCONVERT_WARNINGS_TO_ERRORS=OFF
cmake --build "${geographiclib_source}/build" --parallel "${jobs}"
cmake --install "${geographiclib_source}/build"

# --- Boost (b2 mit Clang des NDK; date_time ist seit 1.73 nur noch ein Stub, der Rest Header) ---
boost_source="${source_dir}/boost_${BOOST_VERSION//./_}"
tar -xjf "${source_dir}/boost.tar.bz2" -C "${source_dir}"
cd "${boost_source}"
./bootstrap.sh --with-libraries=date_time >/dev/null
cat > user-config.jam <<EOF
using clang : android
    : ${toolchain_bin}/${clang_target}${ANDROID_API}-clang++
    : <archiver>${toolchain_bin}/llvm-ar <ranlib>${toolchain_bin}/llvm-ranlib
    ;
EOF
./b2 --user-config=user-config.jam -j"${jobs}" -d0 \
    toolset=clang-android target-os=android \
    architecture="${b2_architecture}" address-model=64 binary-format=elf abi=aapcs \
    link=static variant=release threading=multi \
    --prefix="${ANDROID_DEPS_PREFIX}" \
    install

# --- OpenSSL ---
# Vanetzas Security-Komponente braucht SHA-256/384, auch wenn Signaturen nicht geprüft werden
openssl_source="${source_dir}/openssl-${OPENSSL_VERSION}"
tar -xzf "${source_dir}/openssl.tar.gz" -C "${source_dir}"
cd "${openssl_source}"
PATH="${toolchain_bin}:${PATH}" ./Configure "${openssl_target}" -D__ANDROID_API__="${ANDROID_API}" \
    no-shared no-module no-tests \
    --prefix="${ANDROID_DEPS_PREFIX}" --libdir=lib >/dev/null
# Nur libcrypto: erst die erzeugten Header, dann die Bibliothek, beides von Hand installiert
PATH="${toolchain_bin}:${PATH}" make -j"${jobs}" build_generated >/dev/null
PATH="${toolchain_bin}:${PATH}" make -j"${jobs}" libcrypto.a >/dev/null
install -D -m 644 libcrypto.a "${ANDROID_DEPS_PREFIX}/lib/libcrypto.a"
install -d "${ANDROID_DEPS_PREFIX}/include/openssl"
install -m 644 include/openssl/*.h "${ANDROID_DEPS_PREFIX}/include/openssl/"

# --- Lizenztexte ---
# OpenSSL fehlt: Es steht unter Apache-2.0 wie die App, deren Text zeigt die Lizenzseite ohnehin.
install -D -m 644 "${boost_source}/LICENSE_1_0.txt" "${ANDROID_DEPS_LICENSES}/boost.txt"
install -D -m 644 "${geographiclib_source}/LICENSE.txt" "${ANDROID_DEPS_LICENSES}/geographiclib.txt"
install -D -m 644 "${source_dir}/asn1c-LICENSE" "${ANDROID_DEPS_LICENSES}/asn1c.txt"

rm -rf "${source_dir}"
