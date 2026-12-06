# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Ansible-Laufzeit für die Pi-Einrichtung (ansible/)
FROM python:3.13-slim
ARG ANSIBLE_CORE_VERSION=2.21.4
ARG ANSIBLE_LINT_VERSION=26.9.0
ARG BUILD_UID=1000
ARG BUILD_GID=1000
RUN apt-get update && apt-get install -y --no-install-recommends openssh-client git \
    && rm -rf /var/lib/apt/lists/* \
    && pip install --no-cache-dir "ansible-core==${ANSIBLE_CORE_VERSION}" "ansible-lint==${ANSIBLE_LINT_VERSION}"
# SSH braucht einen passwd-Eintrag für die Host-UID (Zugriff auf den SSH-Agent-Socket)
RUN groupadd --gid "${BUILD_GID}" deployer \
    && useradd --uid "${BUILD_UID}" --gid "${BUILD_GID}" --home-dir /tmp --no-create-home deployer
USER deployer
ENV HOME=/tmp
WORKDIR /workspace/ansible
