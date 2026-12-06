#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

# Baut Raspberry-Pi-5-Kernel + signierte Regdb mit ITS-G5-Patches und packt alles in ein .deb
#
#   KERNEL_BRANCH  Pi-Kernel-Branch   (Default: rpi-6.18.y)
#   REGDB_TAG      wireless-regdb-Tag (Default: master-2026-09-03)
#   BUILD_NUMBER   Paket-Revision     (Default: 3)
set -euo pipefail

workspace="/workspace"
kernel_branch="${KERNEL_BRANCH:-rpi-6.18.y}"
regdb_tag="${REGDB_TAG:-master-2026-09-03}"
build_number="${BUILD_NUMBER:-3}"

work_dir="${workspace}/build/kernel"
kernel_src="${work_dir}/linux"
kernel_out="${work_dir}/out"
regdb_src="${work_dir}/wireless-regdb"
key_dir="${work_dir}/keys"
stage_dir="${work_dir}/stage"
dist_dir="${workspace}/dist"
package_name="linux-image-its-rpi5"

make_kernel=(make -C "${kernel_src}" O="${kernel_out}" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- -j"$(nproc)")
git_safe=(git -c safe.directory='*')

log() {
    printf '\n==> %s\n' "$*"
}

# Klonen bzw. auf sauberen Stand bringen, dann Patches anwenden
prepare_repository() {
    local repository_url="$1" reference="$2" target="$3" patch_dir="$4"

    if [[ ! -d "${target}/.git" ]]; then
        "${git_safe[@]}" clone --depth 1 --branch "${reference}" "${repository_url}" "${target}"
    fi
    "${git_safe[@]}" -C "${target}" checkout -q -- .
    "${git_safe[@]}" -C "${target}" clean -fdq

    for patch in "${patch_dir}"/*.patch; do
        echo "Patch: $(basename "${patch}")"
        "${git_safe[@]}" -C "${target}" apply --check "${patch}"
        "${git_safe[@]}" -C "${target}" apply "${patch}"
    done
}

# Eigener Regdb-Schlüssel – bleibt über Builds erhalten, liegt nie im Git
ensure_regdb_key() {
    mkdir -p "${key_dir}/kernel"
    chmod 700 "${key_dir}"
    if [[ ! -f "${key_dir}/its-regdb.key.pem" ]]; then
        log "Erzeuge Regdb-Schlüssel"
        openssl genrsa -out "${key_dir}/its-regdb.key.pem" 2048
        chmod 600 "${key_dir}/its-regdb.key.pem"
        openssl req -new -x509 -key "${key_dir}/its-regdb.key.pem" -days 36500 -utf8 -nodes -batch \
            -subj "/CN=cits-bicycle regdb/" -outform PEM -out "${key_dir}/its-regdb.x509.pem"
    fi
    # Kernel erwartet DER-kodierte *.x509 im Key-Verzeichnis
    openssl x509 -in "${key_dir}/its-regdb.x509.pem" -outform DER -out "${key_dir}/kernel/its-regdb.x509"
}

build_regdb() {
    log "Baue und signiere regulatory.db"
    (cd "${regdb_src}" && python3 ./db2fw.py regulatory.db db.txt)
    openssl smime -sign \
        -signer "${key_dir}/its-regdb.x509.pem" \
        -inkey "${key_dir}/its-regdb.key.pem" \
        -in "${regdb_src}/regulatory.db" -nosmimecap -binary -noattr \
        -outform DER -out "${regdb_src}/regulatory.db.p7s"
    # Gegenprobe mit dem eigenen Zertifikat
    openssl smime -verify -binary -inform DER -noverify \
        -in "${regdb_src}/regulatory.db.p7s" -content "${regdb_src}/regulatory.db" \
        -certfile "${key_dir}/its-regdb.x509.pem" -out /dev/null
}

require_config() {
    local config_file="$1"
    shift
    for expected in "$@"; do
        if ! grep -qx "${expected}" "${config_file}"; then
            echo "Kernel-Konfiguration fehlerhaft, erwartet: ${expected}" >&2
            exit 1
        fi
    done
}

configure_kernel() {
    log "Konfiguriere Kernel"
    mkdir -p "${kernel_out}"
    "${make_kernel[@]}" bcm2712_defconfig
    "${kernel_src}/scripts/kconfig/merge_config.sh" -m -O "${kernel_out}" \
        "${kernel_out}/.config" "${workspace}/kernel/config/its.config"
    "${kernel_src}/scripts/config" --file "${kernel_out}/.config" \
        --set-str CFG80211_EXTRA_REGDB_KEYDIR "${key_dir}/kernel"
    "${make_kernel[@]}" olddefconfig

    require_config "${kernel_out}/.config" \
        'CONFIG_ATH9K=m' \
        'CONFIG_ATH9K_PCI=y' \
        'CONFIG_ATH9K_ITS_G5_CHANNELS=y' \
        'CONFIG_ATH_USER_REGD=y' \
        'CONFIG_ATH9K_DEBUGFS=y' \
        'CONFIG_CFG80211_REQUIRE_SIGNED_REGDB=y' \
        "CONFIG_CFG80211_EXTRA_REGDB_KEYDIR=\"${key_dir}/kernel\"" \
        'CONFIG_MMC_BLOCK=y' \
        'CONFIG_EXT4_FS=y'
    if grep -qx 'CONFIG_ATH9K_TX99=y' "${kernel_out}/.config"; then
        echo "CONFIG_ATH9K_TX99 darf nicht aktiv sein (kein OCB)" >&2
        exit 1
    fi
}

build_kernel() {
    log "Baue Kernel, Module und Device Trees"
    "${make_kernel[@]}" Image modules dtbs
}

stage_package() {
    local kernel_release="$1" package_version="$2"
    # Boot-Dateien nicht direkt nach /boot/firmware packen: das ist FAT, und dpkg kann dort
    # nicht aktualisieren (Hardlink-Backups). postinst kopiert sie nach /boot/firmware/its/.
    local boot_dir="${stage_dir}/usr/lib/${package_name}/boot"
    local doc_dir="${stage_dir}/usr/share/doc/${package_name}"

    log "Stelle Paket zusammen (${kernel_release})"
    rm -rf "${stage_dir}"
    mkdir -p "${boot_dir}/overlays" "${doc_dir}" "${stage_dir}/DEBIAN" \
        "${stage_dir}/usr/lib/firmware/updates/${kernel_release}"

    install -m 0644 "${kernel_out}/arch/arm64/boot/Image" "${boot_dir}/kernel_2712.img"
    install -m 0644 "${kernel_out}"/arch/arm64/boot/dts/broadcom/bcm2712*.dtb "${boot_dir}/"
    install -m 0644 "${kernel_out}"/arch/arm64/boot/dts/overlays/*.dtb* "${boot_dir}/overlays/"
    install -m 0644 "${kernel_src}/arch/arm/boot/dts/overlays/README" "${boot_dir}/overlays/README"

    "${make_kernel[@]}" modules_install INSTALL_MOD_PATH="${stage_dir}/usr" INSTALL_MOD_STRIP=1
    rm -f "${stage_dir}/usr/lib/modules/${kernel_release}/build" "${stage_dir}/usr/lib/modules/${kernel_release}/source"

    # Nur dieser Kernel lädt die eigene Regdb (Suchpfad /lib/firmware/updates/<uname -r>)
    install -m 0644 "${regdb_src}/regulatory.db" "${regdb_src}/regulatory.db.p7s" \
        "${stage_dir}/usr/lib/firmware/updates/${kernel_release}/"

    install -m 0644 "${workspace}/kernel/debian/README.its" "${doc_dir}/README.its"
    # Lizenzangaben und alles, was über die unveränderten Quellen hinausgeht (GPL: zugehöriger Quelltext)
    install -m 0644 "${workspace}/kernel/debian/copyright" "${doc_dir}/copyright"
    mkdir -p "${doc_dir}/source/patches" "${doc_dir}/source/regdb" "${doc_dir}/source/config"
    install -m 0644 "${workspace}"/kernel/patches/*.patch "${doc_dir}/source/patches/"
    install -m 0644 "${workspace}"/kernel/regdb/*.patch "${doc_dir}/source/regdb/"
    install -m 0644 "${workspace}/kernel/config/its.config" "${doc_dir}/source/config/its.config"
    {
        echo "kernel_branch=${kernel_branch}"
        echo "kernel_commit=$("${git_safe[@]}" -C "${kernel_src}" rev-parse HEAD)"
        echo "regdb_tag=${regdb_tag}"
        echo "regdb_commit=$("${git_safe[@]}" -C "${regdb_src}" rev-parse HEAD)"
        echo "kernel_release=${kernel_release}"
        (cd "${workspace}/kernel" && sha256sum patches/*.patch regdb/*.patch config/its.config)
    } > "${doc_dir}/build-info"

    for script in postinst prerm postrm; do
        sed "s|@KERNEL_RELEASE@|${kernel_release}|g" "${workspace}/kernel/debian/${script}" > "${stage_dir}/DEBIAN/${script}"
        chmod 0755 "${stage_dir}/DEBIAN/${script}"
    done

    local installed_size
    installed_size="$(du -sk --exclude=DEBIAN "${stage_dir}" | cut -f1)"
    sed -e "s|@VERSION@|${package_version}|g" -e "s|@INSTALLED_SIZE@|${installed_size}|g" \
        -e "s|@KERNEL_RELEASE@|${kernel_release}|g" \
        "${workspace}/kernel/debian/control" > "${stage_dir}/DEBIAN/control"
}

main() {
    log "Hole Quellen"
    prepare_repository https://github.com/raspberrypi/linux.git "${kernel_branch}" "${kernel_src}" "${workspace}/kernel/patches"
    prepare_repository https://git.kernel.org/pub/scm/linux/kernel/git/wens/wireless-regdb.git "${regdb_tag}" "${regdb_src}" "${workspace}/kernel/regdb"

    ensure_regdb_key
    build_regdb
    configure_kernel
    build_kernel

    local kernel_release kernel_version package_version
    kernel_release="$("${make_kernel[@]}" -s kernelrelease)"
    kernel_version="$("${make_kernel[@]}" -s kernelversion)"
    package_version="${kernel_version}-its${build_number}"

    stage_package "${kernel_release}" "${package_version}"

    mkdir -p "${dist_dir}"
    local package_file="${dist_dir}/${package_name}_${package_version}_arm64.deb"
    dpkg-deb --root-owner-group -Zxz --build "${stage_dir}" "${package_file}"

    log "Fertig"
    file "${kernel_out}/arch/arm64/boot/Image"
    ls -l "${package_file}"
}

main "$@"
