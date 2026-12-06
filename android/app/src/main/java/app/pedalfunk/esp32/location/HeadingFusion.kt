// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.location

/**
 * Kurs aus GNSS und Gyroskop.
 *
 * GNSS liefert die absolute Richtung, aber nur in Bewegung und nur etwa einmal pro Sekunde.
 * Das Gyroskop liefert die Drehung dazwischen und im Stand, driftet aber langsam. Deshalb:
 * Gyroskop integrieren, bei jedem brauchbaren GNSS-Kurs ein Stück dorthin korrigieren.
 *
 * Reine Rechnung ohne Android-Klassen. Winkel in Grad, Kurs im Uhrzeigersinn ab Nord,
 * Drehrate positiv = nach links (wie ETSI YawRate).
 */
class HeadingFusion(
    // Anteil der Abweichung, der je GNSS-Kurs korrigiert wird
    private val gnssGain: Double = 0.25,
    // Darunter ist der GNSS-Kurs Rauschen
    private val minimumSpeedForGnssMps: Double = 2.0,
    private val yawSmoothingSeconds: Double = 0.4,
    // So lange gilt der Kurs ohne neue GNSS-Korrektur als verlässlich (Gyro-Drift)
    private val maximumUncorrectedSeconds: Double = 600.0,
    // Längere Lücke im Gyroskop-Strom: Drehungen können fehlen
    private val maximumGyroGapSeconds: Double = 0.5,
) {
    private var heading: Double? = null
    private var smoothedYawRate = 0.0
    private var lastGyroNanos: Long? = null
    private var lastCorrectionNanos: Long? = null
    private var needsResync = true

    /**
     * @param yawRateDegPerSec Drehrate um die Hochachse, positiv = nach links
     * @param sensorNanos Zeitstempel des Sensorereignisses
     */
    fun onGyro(yawRateDegPerSec: Double, sensorNanos: Long) {
        if (!yawRateDegPerSec.isFinite()) return
        val previous = lastGyroNanos
        lastGyroNanos = sensorNanos
        if (previous == null) return
        val seconds = (sensorNanos - previous) / 1e9
        if (seconds <= 0.0) return
        if (seconds > maximumGyroGapSeconds) {
            // Sensor war aus: der integrierte Kurs ist nicht mehr belastbar
            needsResync = true
            smoothedYawRate = 0.0
            return
        }
        // Nach links drehen verkleinert den Kurs
        heading = heading?.let { normalize(it - yawRateDegPerSec * seconds) }
        val weight = seconds / (yawSmoothingSeconds + seconds)
        smoothedYawRate += weight * (yawRateDegPerSec - smoothedYawRate)
    }

    /**
     * @param clockNanos monotone Uhr (elapsedRealtime), dieselbe wie bei isTrusted()
     */
    fun onGnss(bearingDeg: Double?, speedMps: Double?, clockNanos: Long) {
        if (bearingDeg == null || speedMps == null || !bearingDeg.isFinite() || speedMps < minimumSpeedForGnssMps) return
        val current = heading
        heading = if (current == null || needsResync) {
            normalize(bearingDeg)
        } else {
            normalize(current + gnssGain * difference(bearingDeg, current))
        }
        needsResync = false
        lastCorrectionNanos = clockNanos
    }

    fun headingDeg(): Double? = heading

    /**
     * Geglättete Drehrate; null, solange das Gyroskop nichts liefert
     */
    fun yawRateDegPerSec(): Double? = if (lastGyroNanos == null) null else smoothedYawRate

    /**
     * true: Kurs kann auch im Stand verwendet werden
     */
    fun isTrusted(clockNanos: Long): Boolean {
        val corrected = lastCorrectionNanos ?: return false
        return heading != null && !needsResync && lastGyroNanos != null
            && (clockNanos - corrected) / 1e9 <= maximumUncorrectedSeconds
    }

    fun reset() {
        heading = null
        smoothedYawRate = 0.0
        lastGyroNanos = null
        lastCorrectionNanos = null
        needsResync = true
    }

    companion object {
        fun normalize(angleDeg: Double): Double = ((angleDeg % 360.0) + 360.0) % 360.0

        /**
         * Kürzeste Drehung von `from` nach `to`, in [-180, 180)
         */
        fun difference(to: Double, from: Double): Double = ((to - from + 540.0) % 360.0 + 360.0) % 360.0 - 180.0
    }
}
