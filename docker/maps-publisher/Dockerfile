# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Eigenständiges Image für den Betrieb: baut die Regionskarten und gleicht sie mit einem S3-Bucket ab
# (deploy/maps-publisher/README.md). Anders als docker/map braucht es das Repository zur Laufzeit nicht.
#
# Build-Kontext ist die Wurzel des Repositorys:
#   docker build -f docker/maps-publisher/Dockerfile .
#
# Dieselbe Debian-Version wie docker/map: Eine andere zlib kann alle Karten-Hashes ändern,
# ohne dass sich eine Karte ändert (docs/karten-verteilung.md).
ARG DEBIAN_VERSION=trixie
FROM debian:${DEBIAN_VERSION}
ARG DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
        ca-certificates \
        curl \
        osmium-tool \
        python3 \
        python3-boto3 \
        python3-cryptography \
        python3-pyosmium \
        python3-shapely \
        util-linux \
    && rm -rf /var/lib/apt/lists/*

# Feste UID: Der Schlüssel wird von außen eingehängt und muss für genau diesen Benutzer lesbar sein.
# Die Verzeichnisse gehören ihm schon im Image, benannte Volumes übernehmen das beim ersten Anlegen.
RUN groupadd --system --gid 10001 maps \
    && useradd --system --uid 10001 --gid maps --no-create-home --home-dir /tmp --shell /usr/sbin/nologin maps \
    && install -d -o maps -g maps /cache /maps

COPY LICENSE NOTICE /opt/pedalfunk-maps/
COPY tools/roadmap/*.py /opt/pedalfunk-maps/roadmap/
COPY docker/map/publish-maps.sh docker/maps-publisher/entrypoint.sh /opt/pedalfunk-maps/

ENV HOME=/tmp \
    PYTHONDONTWRITEBYTECODE=1 \
    PYTHONUNBUFFERED=1 \
    MAPS_TOOLS_DIR=/opt/pedalfunk-maps/roadmap \
    MAPS_CACHE_DIR=/cache \
    MAPS_OUTPUT_DIR=/maps \
    MAPS_KEY_FILE=/run/secrets/map-key

USER maps
WORKDIR /tmp
ENTRYPOINT ["bash", "/opt/pedalfunk-maps/entrypoint.sh"]
CMD ["publish"]
