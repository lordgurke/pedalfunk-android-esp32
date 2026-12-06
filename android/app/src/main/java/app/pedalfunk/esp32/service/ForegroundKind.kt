// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.service

/**
 * Art des Vordergrunddienstes.
 *
 * Seit Android 14 muss sie zur Lage passen: "connectedDevice" nimmt das System nur an, solange
 * wirklich ein Gerät angeschlossen ist – sonst beendet es die App beim Start des Dienstes. Der Dienst
 * wartet aber auch ohne ESP32 auf ihn und läuft bei der Wiedergabe eines Mitschnitts.
 *
 * Getrennt von WarnerService, damit sich die Regel ohne Android-Framework prüfen lässt.
 */
enum class ForegroundKind { CONNECTED_DEVICE, LOCATION, SPECIAL_USE }

/**
 * Welche Arten gerade zulässig sind. Nie leer: Ohne Gerät und ohne Standort bleibt specialUse, sonst
 * ließe sich der Dienst gar nicht anmelden.
 */
fun foregroundKinds(deviceAttached: Boolean, locationGranted: Boolean): Set<ForegroundKind> {
    val kinds = buildSet {
        if (deviceAttached) add(ForegroundKind.CONNECTED_DEVICE)
        if (locationGranted) add(ForegroundKind.LOCATION)
    }
    return kinds.ifEmpty { setOf(ForegroundKind.SPECIAL_USE) }
}
