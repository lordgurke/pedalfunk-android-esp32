# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Cross-Build des Raspberry-Pi-5-Kernels mit ITS-G5-Patches (arm64)
ARG DEBIAN_VERSION=trixie
FROM debian:${DEBIAN_VERSION}
ARG DEBIAN_FRONTEND=noninteractive
# build-essential: nativer Compiler für die Host-Tools des Kernels (fixdep, kconfig, ...)
RUN apt-get update && apt-get install -y --no-install-recommends \
        bc \
        bison \
        build-essential \
        ca-certificates \
        cpio \
        crossbuild-essential-arm64 \
        dpkg-dev \
        dwarves \
        file \
        flex \
        git \
        kmod \
        libelf-dev \
        libssl-dev \
        make \
        openssl \
        python3 \
        rsync \
        xz-utils \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /workspace
