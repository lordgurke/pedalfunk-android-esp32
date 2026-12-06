#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Build im Container: ./build.sh native|arm64
set -euo pipefail

target="${1:-}"
workspace="/workspace"

case "${target}" in
    native)
        cmake -S "${workspace}/src" -B "${workspace}/build/native" -G Ninja \
            -DCMAKE_BUILD_TYPE=RelWithDebInfo \
            -DCITSBIKE_BUILD_TESTS=ON
        cmake --build "${workspace}/build/native" --parallel
        ctest --test-dir "${workspace}/build/native" --output-on-failure
        ;;
    arm64)
        cmake -S "${workspace}/src" -B "${workspace}/build/arm64" -G Ninja \
            -DCMAKE_TOOLCHAIN_FILE=/opt/toolchain-aarch64.cmake \
            -DCMAKE_BUILD_TYPE=Release \
            -DCMAKE_INSTALL_PREFIX=/usr \
            -DCITSBIKE_BUILD_SIM=ON
        cmake --build "${workspace}/build/arm64" --parallel
        mkdir -p "${workspace}/dist"
        (cd "${workspace}/build/arm64" && cpack -G DEB -B "${workspace}/dist")
        rm -rf "${workspace}/dist/_CPack_Packages"
        file "${workspace}/build/arm64/its-rx"
        ls -l "${workspace}/dist"/*.deb
        ;;
    *)
        echo "Aufruf: $0 native|arm64" >&2
        exit 2
        ;;
esac
