# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Build-Umgebung für its-rx
#
#   native      – amd64-Build für Unit-Tests und Simulator auf dem Entwicklungsrechner
#   cross-arm64 – Cross-Build für Raspberry Pi 5 (Raspberry Pi OS / Debian trixie, arm64)
#
# Vanetza wird mit festem Tag (VANETZA_TAG in docker-compose.yml) nach /opt/vanetza geklont und per
# add_subdirectory() eingebunden.

ARG DEBIAN_VERSION=trixie
ARG VANETZA_TAG

FROM debian:${DEBIAN_VERSION} AS vanetza-src
ARG VANETZA_TAG
RUN apt-get update \
    && apt-get install -y --no-install-recommends ca-certificates git \
    && test -n "${VANETZA_TAG}" \
    && git clone --depth 1 --branch "${VANETZA_TAG}" https://github.com/riebl/vanetza.git /opt/vanetza \
    && rm -rf /opt/vanetza/.git

FROM debian:${DEBIAN_VERSION} AS native
ARG DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential \
        ca-certificates \
        cmake \
        ninja-build \
        pkg-config \
        libboost-dev \
        libboost-date-time-dev \
        libboost-json-dev \
        libboost-program-options-dev \
        libcrypto++-dev \
        libgeographiclib-dev \
        libgps-dev \
        libgtest-dev \
        libsdbus-c++-dev \
        libssl-dev \
        zlib1g-dev \
        dbus \
    && rm -rf /var/lib/apt/lists/*
COPY --from=vanetza-src /opt/vanetza /opt/vanetza
ENV VANETZA_SOURCE_DIR=/opt/vanetza
# dbus-daemon (GATT-D-Bus-Test) braucht einen passwd-Eintrag für die Build-UID
ARG BUILD_UID=1000
ARG BUILD_GID=1000
RUN groupadd --gid "${BUILD_GID}" builder \
    && useradd --uid "${BUILD_UID}" --gid "${BUILD_GID}" --no-create-home --home-dir /tmp builder
WORKDIR /workspace

FROM debian:${DEBIAN_VERSION} AS cross-arm64
ARG DEBIAN_FRONTEND=noninteractive
RUN dpkg --add-architecture arm64 \
    && apt-get update && apt-get install -y --no-install-recommends \
        ca-certificates \
        cmake \
        crossbuild-essential-arm64 \
        dpkg-dev \
        file \
        ninja-build \
        pkg-config \
        libboost-dev:arm64 \
        libboost-date-time-dev:arm64 \
        libboost-json-dev:arm64 \
        libboost-program-options-dev:arm64 \
        libcrypto++-dev:arm64 \
        libgeographiclib-dev:arm64 \
        libgps-dev:arm64 \
        libsdbus-c++-dev:arm64 \
        libssl-dev:arm64 \
        zlib1g-dev:arm64 \
    && rm -rf /var/lib/apt/lists/*
COPY --from=vanetza-src /opt/vanetza /opt/vanetza
COPY toolchain-aarch64.cmake /opt/toolchain-aarch64.cmake
ENV VANETZA_SOURCE_DIR=/opt/vanetza
WORKDIR /workspace
