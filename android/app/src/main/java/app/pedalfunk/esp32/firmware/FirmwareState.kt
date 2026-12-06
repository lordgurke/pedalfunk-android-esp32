// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.firmware

import app.pedalfunk.esp32.protocol.EspFirmware

/**
 * Firmware-Stand als Dreiklang, wie ihn firmware/esp32c5/main/version.h vorgibt
 */
data class FirmwareVersion(val major: Int, val minor: Int, val patch: Int) : Comparable<FirmwareVersion> {
    override fun toString(): String = "$major.$minor.$patch"

    override fun compareTo(other: FirmwareVersion): Int =
        compareValuesBy(this, other, FirmwareVersion::major, FirmwareVersion::minor, FirmwareVersion::patch)

    companion object {
        /**
         * @param text "0.3.0"
         * @return null, wenn das keine drei Zahlen sind
         */
        fun parse(text: String): FirmwareVersion? {
            val parts = text.split('.')
            if (parts.size != 3) return null
            val numbers = parts.map { it.toIntOrNull() ?: return null }
            return FirmwareVersion(numbers[0], numbers[1], numbers[2])
        }
    }
}

private fun EspFirmware.toVersion() = FirmwareVersion(major, minor, patch)

/**
 * Was mit der Firmware des angesteckten ESP ist – Grundlage dafür, ob die Debug-Seite einen Flash
 * anbietet. Nicht jeder Zustand ist ein Mangel: Ein ESP mit genau der mitgelieferten Firmware
 * braucht nichts, und ein neuerer Stand als der eigene ist das Werk eines anderen Builds.
 */
enum class FirmwareState {
    // Kein ESP angesteckt
    NO_DEVICE,

    // Steckt, aber die App kommt nicht an ihn heran (Freigabe fehlt, Schnittstelle belegt)
    NOT_CONNECTED,

    // Offen, aber kein Status: leeres oder kaputtes Flash
    SILENT,

    // Die Firmware verlangt eine neuere App, als diese ist
    APP_TOO_OLD,

    // Älter als die mitgelieferte Firmware
    OUTDATED,

    // Genau der mitgelieferte Stand
    CURRENT,

    // Neuer als der mitgelieferte Stand – fremd geflasht
    NEWER,
    ;

    /**
     * Der Flash behebt etwas: Es läuft keine oder eine unpassende Firmware
     */
    val needsFlash: Boolean get() = this == SILENT || this == OUTDATED || this == APP_TOO_OLD

    /**
     * Ein Flash ist überhaupt möglich – ohne angesteckten ESP gibt es nichts zu schreiben
     */
    val canFlash: Boolean get() = this != NO_DEVICE
}

/**
 * @param attached Steckt ein ESP am USB?
 * @param connected Liest die App seinen Strom?
 * @param firmware Was der ESP im Status gemeldet hat, null = noch nichts
 * @param bundled Firmware, die diese App mitbringt
 * @param appVersionCode versionCode dieser App (BuildConfig.VERSION_CODE)
 */
fun firmwareState(
    attached: Boolean,
    connected: Boolean,
    firmware: EspFirmware?,
    bundled: FirmwareVersion,
    appVersionCode: Int,
): FirmwareState = when {
    !attached -> FirmwareState.NO_DEVICE
    !connected -> FirmwareState.NOT_CONNECTED
    firmware == null -> FirmwareState.SILENT
    // Vor dem Altersvergleich: Eine Firmware, die diese App ausschließt, ist der dringendere Fall
    firmware.minimumAppVersionCode?.let { it > appVersionCode } == true -> FirmwareState.APP_TOO_OLD
    firmware.toVersion() < bundled -> FirmwareState.OUTDATED
    firmware.toVersion() > bundled -> FirmwareState.NEWER
    else -> FirmwareState.CURRENT
}
