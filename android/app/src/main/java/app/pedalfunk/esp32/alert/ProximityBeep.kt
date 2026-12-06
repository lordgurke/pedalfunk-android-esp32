// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.alert

import app.pedalfunk.esp32.protocol.Level
import app.pedalfunk.esp32.protocol.ObjectInfo

/**
 * Wiederkehrender Ton, solange eine Warnung besteht
 *
 * @param alarm          true: lang gezogener Warnton (rote Warnung), false: kurzer Piepser
 * @param intervalMillis Abstand von Tonbeginn zu Tonbeginn
 */
data class BeepPattern(val alarm: Boolean, val intervalMillis: Long)

/**
 * Wie die Einparkhilfe im Auto: Je näher das Fahrzeug, vor dem gewarnt wird, desto schneller piepst es.
 * Ab der roten Warnung kommt stattdessen der lang gezogene Warnton.
 */
object ProximityBeep {
    // Ab hier piepst es im langsamsten Takt, bis hier herunter wird der Takt schneller
    const val FAR_METERS = 40.0
    const val NEAR_METERS = 5.0
    const val SLOWEST_INTERVAL_MILLIS = 1000L
    const val FASTEST_INTERVAL_MILLIS = 150L
    const val ALARM_INTERVAL_MILLIS = 800L

    /**
     * @return null, wenn vor keinem Fahrzeug gewarnt wird. Fahrzeuge, die für das Rad bremsen ("Aufmerksamkeit"),
     *         zählen nicht: Für sie gibt es nur den einmaligen pulsierenden Hinweiston.
     */
    fun patternFor(objects: List<ObjectInfo>): BeepPattern? {
        val threats = objects.filter { it.level != Level.NONE && !it.yielding }
        if (threats.isEmpty()) {
            return null
        }
        if (threats.any { it.level == Level.DANGER }) {
            return BeepPattern(alarm = true, intervalMillis = ALARM_INTERVAL_MILLIS)
        }
        // Ohne bekannte Entfernung bleibt es beim langsamsten Takt
        val nearest = threats.mapNotNull { it.distanceMeters }.minOrNull() ?: FAR_METERS
        val closeness = ((FAR_METERS - nearest) / (FAR_METERS - NEAR_METERS)).coerceIn(0.0, 1.0)
        val interval = SLOWEST_INTERVAL_MILLIS - closeness * (SLOWEST_INTERVAL_MILLIS - FASTEST_INTERVAL_MILLIS)
        return BeepPattern(alarm = false, intervalMillis = Math.round(interval))
    }
}
