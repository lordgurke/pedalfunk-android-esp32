# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Build-Umgebung für die Android-App (JDK 21, Android SDK 36, Gradle)
# samt NDK und den C++-Abhängigkeiten der nativen Bibliothek (docs/plan-esp32.md, Stufe 4)
ARG DEBIAN_VERSION=trixie
# Aus docker-compose.yml, wie für docker/build – App und Pi dekodieren mit demselben Vanetza
ARG VANETZA_TAG
# API-Stufe der vorgebauten Abhängigkeiten; minSdk der App darf nicht darunter liegen (prüft Gradle)
ARG ANDROID_API=34

FROM debian:${DEBIAN_VERSION} AS sdk
ARG DEBIAN_FRONTEND=noninteractive
ARG CMDLINE_TOOLS_ZIP=commandlinetools-linux-9862592_latest.zip
# Gradle liest NDK- und CMake-Version aus ANDROID_NDK_VERSION und ANDROID_CMAKE_VERSION
ARG NDK_VERSION=29.0.14206865
ARG CMAKE_VERSION=3.31.6

RUN apt-get update && apt-get install -y --no-install-recommends \
        ca-certificates \
        curl \
        git \
        openjdk-21-jdk-headless \
        unzip \
    && rm -rf /var/lib/apt/lists/*

ENV ANDROID_HOME=/opt/android-sdk
ENV ANDROID_NDK_ROOT=/opt/android-sdk/ndk/${NDK_VERSION}
ENV ANDROID_NDK_VERSION=${NDK_VERSION}
ENV ANDROID_CMAKE_VERSION=${CMAKE_VERSION}
ENV PATH=${PATH}:/opt/android-sdk/cmdline-tools/latest/bin:/opt/android-sdk/cmake/${CMAKE_VERSION}/bin:/opt/gradle/bin

RUN mkdir -p ${ANDROID_HOME}/cmdline-tools \
    && curl -fsSL -o /tmp/cmdline-tools.zip "https://dl.google.com/android/repository/${CMDLINE_TOOLS_ZIP}" \
    && unzip -q /tmp/cmdline-tools.zip -d /tmp/cmdline-tools \
    && mv /tmp/cmdline-tools/cmdline-tools ${ANDROID_HOME}/cmdline-tools/bootstrap \
    && rm -rf /tmp/cmdline-tools /tmp/cmdline-tools.zip \
    && yes | ${ANDROID_HOME}/cmdline-tools/bootstrap/bin/sdkmanager --licenses >/dev/null \
    && ${ANDROID_HOME}/cmdline-tools/bootstrap/bin/sdkmanager --install \
        "cmdline-tools;latest" "platform-tools" "platforms;android-36" "build-tools;36.0.0" \
        "ndk;${NDK_VERSION}" "cmake;${CMAKE_VERSION}" >/dev/null \
    && rm -rf ${ANDROID_HOME}/cmdline-tools/bootstrap

# --- C++-Abhängigkeiten für Android, statisch gebaut ---
FROM sdk AS native-deps
ARG DEBIAN_FRONTEND=noninteractive
ARG ANDROID_ABI=arm64-v8a
ARG ANDROID_API
# Wie in Debian trixie (docker/build)
ARG BOOST_VERSION=1.83.0
ARG BOOST_SHA256=6478edfe2f3305127cffe8caf73ea0176c53769f4bf1585be237eb30798c3b8e
ARG GEOGRAPHICLIB_VERSION=2.5
ARG GEOGRAPHICLIB_SHA256=347319e3dc5dd2d58116ff1ecb8c0ae11c9f095c655fe289992b3208bc7a32fc
# Aktuelle Version der LTS-Reihe, die Debian trixie mitbringt
ARG OPENSSL_VERSION=3.5.9
ARG OPENSSL_SHA256=603f5602e2eef00d77fbd429d34dcd5822bb301757a1bc9cdb24c670f1eb859a
# Lizenz der asn1c-Laufzeit in Vanetza, aus dem Stand von asn1c,
# mit dem Vanetza seinen Code erzeugt (vanetza/asn1/Dockerfile)
ARG ASN1C_COMMIT=eefc4cfca40e5ee6e0b6506d6d8c93c24d423cec
ARG ASN1C_LICENSE_SHA256=bcc636802a52ace2255212be15fb707084af87061b5cfd37eb84dcf6a02cc48b

SHELL ["/bin/bash", "-o", "pipefail", "-c"]

# g++ nur für den Bauhelfer b2 von Boost, perl und make für OpenSSL
RUN apt-get update && apt-get install -y --no-install-recommends bzip2 g++ make perl \
    && rm -rf /var/lib/apt/lists/*

RUN mkdir -p /tmp/deps \
    && curl -fsSL -o /tmp/deps/boost.tar.bz2 \
        "https://archives.boost.io/release/${BOOST_VERSION}/source/boost_${BOOST_VERSION//./_}.tar.bz2" \
    && curl -fsSL -o /tmp/deps/geographiclib.tar.gz \
        "https://github.com/geographiclib/geographiclib/archive/refs/tags/v${GEOGRAPHICLIB_VERSION}.tar.gz" \
    && curl -fsSL -o /tmp/deps/openssl.tar.gz \
        "https://github.com/openssl/openssl/releases/download/openssl-${OPENSSL_VERSION}/openssl-${OPENSSL_VERSION}.tar.gz" \
    && curl -fsSL -o /tmp/deps/asn1c-LICENSE \
        "https://raw.githubusercontent.com/mouse07410/asn1c/${ASN1C_COMMIT}/LICENSE" \
    && printf '%s  %s\n' "${BOOST_SHA256}" /tmp/deps/boost.tar.bz2 "${GEOGRAPHICLIB_SHA256}" /tmp/deps/geographiclib.tar.gz \
        "${OPENSSL_SHA256}" /tmp/deps/openssl.tar.gz "${ASN1C_LICENSE_SHA256}" /tmp/deps/asn1c-LICENSE \
        | sha256sum -c -

COPY build-native-deps.sh /tmp/build-native-deps.sh
RUN ANDROID_ABI="${ANDROID_ABI}" ANDROID_API="${ANDROID_API}" \
    ANDROID_DEPS_PREFIX="/opt/android-deps/${ANDROID_ABI}" ANDROID_DEPS_LICENSES=/opt/android-deps/licenses \
    BOOST_VERSION="${BOOST_VERSION}" GEOGRAPHICLIB_VERSION="${GEOGRAPHICLIB_VERSION}" OPENSSL_VERSION="${OPENSSL_VERSION}" \
    bash /tmp/build-native-deps.sh

FROM debian:${DEBIAN_VERSION} AS vanetza-src
ARG VANETZA_TAG
RUN apt-get update \
    && apt-get install -y --no-install-recommends ca-certificates git \
    && test -n "${VANETZA_TAG}" \
    && git clone --depth 1 --branch "${VANETZA_TAG}" https://github.com/riebl/vanetza.git /opt/vanetza \
    && rm -rf /opt/vanetza/.git

# --- Build-Umgebung ---
FROM sdk
ARG GRADLE_VERSION=9.8.0
ARG BUILD_UID=1000
ARG BUILD_GID=1000

RUN curl -fsSL -o /tmp/gradle.zip "https://services.gradle.org/distributions/gradle-${GRADLE_VERSION}-bin.zip" \
    && unzip -q /tmp/gradle.zip -d /opt \
    && mv /opt/gradle-${GRADLE_VERSION} /opt/gradle \
    && rm /tmp/gradle.zip

COPY --from=native-deps /opt/android-deps /opt/android-deps
COPY --from=vanetza-src /opt/vanetza /opt/vanetza
ARG ANDROID_API
ENV ANDROID_DEPS_DIR=/opt/android-deps
ENV ANDROID_DEPS_API=${ANDROID_API}
ENV VANETZA_SOURCE_DIR=/opt/vanetza

# Gradle braucht ein Home mit passwd-Eintrag; Cache kommt per Volume (GRADLE_USER_HOME)
RUN groupadd --gid "${BUILD_GID}" builder \
    && useradd --uid "${BUILD_UID}" --gid "${BUILD_GID}" --no-create-home --home-dir /tmp builder
WORKDIR /workspace/android
