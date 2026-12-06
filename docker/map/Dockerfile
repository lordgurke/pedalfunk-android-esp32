# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Baut die Offline-Straßenkarte für die App (tools/roadmap) aus einem OpenStreetMap-Auszug,
# einzeln (build-map.sh) oder als signierte Regionskarten für die Karten-Verteilung (publish-maps.sh)
ARG DEBIAN_VERSION=trixie
FROM debian:${DEBIAN_VERSION}
ARG DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
        ca-certificates \
        curl \
        osmium-tool \
        python3 \
        python3-cryptography \
        python3-pyosmium \
        python3-shapely \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /workspace
