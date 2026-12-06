// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.location

import kotlin.math.abs
import kotlin.math.exp
import kotlin.math.sqrt

/**
 * Längsbeschleunigung des Rads aus Accelerometer und Schwerkraftsensor.
 *
 * Vorwärts ist die waagerechte Richtung von Geräte-Y minus Geräte-Z: Hochkant am Lenker zeigt die Oberkante nach
 * vorn, die Rückseite nach vorn unten – liegt das Smartphone flach, bleibt Y, steht es senkrecht, bleibt -Z. An zwei
 * echten Fahrten lag die so bestimmte Achse 5° neben der tatsächlichen.
 *
 * Ob die Annahme für die Halterung stimmt, prüft die Klasse selbst: Der Mittelwert zwischen zwei GNSS-Fixes muss
 * mit deren Tempoänderung zusammenpassen (Korrelation über die letzten Fixes). Erst dann gibt [value] etwas her –
 * ein quer montiertes Smartphone liefert so nie eine Beschleunigung.
 *
 * Nicht threadsicher; alle Aufrufe aus demselben Thread.
 */
class ForwardAcceleration {
    private val gravity = DoubleArray(3)
    private var hasGravity = false

    // Zwei hintereinander geschaltete Tiefpässe (kritisch gedämpft, zusammen etwa 0,5 Hz)
    private var stage1 = 0.0
    private var stage2 = 0.0
    private var lastSampleNanos: Long? = null

    // Summe der ungefilterten Werte seit dem letzten Fix: ihr Mittel ist mit Δv/Δt direkt vergleichbar
    private var intervalSum = 0.0
    private var intervalCount = 0
    private var lastFixNanos: Long? = null
    private var lastFixSpeedMps: Double? = null

    private var sumXx = 0.0
    private var sumYy = 0.0
    private var sumXy = 0.0
    private var weight = 0.0

    /** Passt die Achse zur Halterung? (mit Hysterese, siehe [TRUST_CORRELATION]/[DISTRUST_CORRELATION]) */
    var trusted = false
        private set

    /** Letzte Korrelation zwischen Sensor und GNSS, für die Diagnose; null vor dem ersten verwertbaren Fix */
    var correlation: Double? = null
        private set

    fun onGravity(values: FloatArray) {
        for (iFor1 in 0..2) gravity[iFor1] = values[iFor1].toDouble()
        hasGravity = true
    }

    /**
     * @param values Accelerometer in m/s², Geräteachsen, mit Schwerkraft
     * @param sensorNanos Zeitstempel des Messwerts (elapsedRealtimeNanos)
     */
    fun onAccelerometer(values: FloatArray, sensorNanos: Long) {
        if (!hasGravity) return
        val forward = forwardComponent(values, gravity) ?: return
        val previous = lastSampleNanos
        lastSampleNanos = sensorNanos
        if (previous == null || sensorNanos <= previous || sensorNanos - previous > MAX_SAMPLE_GAP_NANOS) {
            stage1 = forward
            stage2 = forward
        } else {
            val factor = 1.0 - exp(-(sensorNanos - previous) / 1e9 / FILTER_TIME_CONSTANT_SECONDS)
            stage1 += (forward - stage1) * factor
            stage2 += (stage1 - stage2) * factor
        }
        intervalSum += forward
        intervalCount++
    }

    /**
     * Neuer GNSS-Fix: Tempoänderung seit dem letzten gegen den Sensor-Mittelwert halten
     *
     * @param fixNanos Zeitpunkt des Fixes (elapsedRealtimeNanos)
     */
    fun onGnssSpeed(speedMps: Double?, fixNanos: Long) {
        val previousNanos = lastFixNanos
        val previousSpeed = lastFixSpeedMps
        val sensorMean = if (intervalCount >= MIN_SAMPLES_PER_FIX) intervalSum / intervalCount else null
        lastFixNanos = fixNanos
        lastFixSpeedMps = speedMps
        intervalSum = 0.0
        intervalCount = 0
        if (speedMps == null || previousNanos == null || previousSpeed == null || sensorMean == null) return
        val seconds = (fixNanos - previousNanos) / 1e9
        // Im Stand und bei Lücken sagt das GNSS-Tempo nichts über die Beschleunigung
        if (seconds !in MIN_FIX_INTERVAL_SECONDS..MAX_FIX_INTERVAL_SECONDS || speedMps < MIN_SPEED_FOR_CHECK_MPS) return
        val gnssAcceleration = (speedMps - previousSpeed) / seconds

        sumXx = sumXx * FORGET + sensorMean * sensorMean
        sumYy = sumYy * FORGET + gnssAcceleration * gnssAcceleration
        sumXy = sumXy * FORGET + sensorMean * gnssAcceleration
        weight = weight * FORGET + 1.0
        if (sumXx <= 0.0 || sumYy <= 0.0) return
        val current = sumXy / sqrt(sumXx * sumYy)
        correlation = current
        trusted = when {
            weight < MIN_CHECKED_FIXES -> false
            trusted -> current >= DISTRUST_CORRELATION
            else -> current >= TRUST_CORRELATION
        }
    }

    /**
     * Geglättete Längsbeschleunigung in m/s² (negativ = bremst); null, solange die Achse nicht bestätigt
     * ist oder der letzte Messwert zu alt ist
     */
    fun value(nowNanos: Long): Double? {
        val last = lastSampleNanos ?: return null
        if (!trusted || nowNanos - last > MAX_VALUE_AGE_NANOS) return null
        return stage2
    }

    fun reset() {
        hasGravity = false
        lastSampleNanos = null
        stage1 = 0.0
        stage2 = 0.0
        intervalSum = 0.0
        intervalCount = 0
        lastFixNanos = null
        lastFixSpeedMps = null
        sumXx = 0.0
        sumYy = 0.0
        sumXy = 0.0
        weight = 0.0
        trusted = false
        correlation = null
    }

    companion object {
        // Zwei Stufen mit je 0,32 s: zusammen gut 0,5 Hz, damit Kopfsteinpflaster nicht durchschlägt
        private const val FILTER_TIME_CONSTANT_SECONDS = 0.32
        private const val MAX_SAMPLE_GAP_NANOS = 500_000_000L
        private const val MAX_VALUE_AGE_NANOS = 500_000_000L
        private const val MIN_SAMPLES_PER_FIX = 5
        private const val MIN_FIX_INTERVAL_SECONDS = 0.5
        private const val MAX_FIX_INTERVAL_SECONDS = 2.0
        private const val MIN_SPEED_FOR_CHECK_MPS = 2.0
        /*
         * An zwei echten Fahrten (19 und 67 min) abgestimmt: Mit ~600 Fixes Gedächtnis und Vertrauen ab 0,3 war
         * die richtige Achse nach 0,5 bis 2,5 min bestätigt, eine quer liegende Achse nie (höchstens 1 % der Zeit).
         */
        private const val FORGET = 1.0 - 1.0 / 600.0
        private const val MIN_CHECKED_FIXES = 20.0
        const val TRUST_CORRELATION = 0.3
        const val DISTRUST_CORRELATION = 0.15
        // Darunter ist die Waagerechte von Y-Z zu kurz für eine Richtung (Smartphone seitlich gekippt)
        private const val MIN_AXIS_LENGTH = 0.3
        private const val MIN_GRAVITY = 1.0

        /**
         * Waagerechter Anteil der Beschleunigung in Fahrtrichtung, m/s²; null, wenn die Lage keine Richtung hergibt
         *
         * @param accelerometer mit Schwerkraft, Geräteachsen
         * @param gravity Schwerkraftsensor, Geräteachsen (zeigt nach oben)
         */
        fun forwardComponent(accelerometer: FloatArray, gravity: DoubleArray): Double? {
            val gravityLength = sqrt(gravity[0] * gravity[0] + gravity[1] * gravity[1] + gravity[2] * gravity[2])
            if (gravityLength < MIN_GRAVITY) return null
            val up = DoubleArray(3) { gravity[it] / gravityLength }
            // Achse Y - Z, in die Waagerechte projiziert
            val axis = doubleArrayOf(0.0, 1.0, -1.0)
            val axisUp = axis[0] * up[0] + axis[1] * up[1] + axis[2] * up[2]
            val forward = DoubleArray(3) { axis[it] - axisUp * up[it] }
            val forwardLength = sqrt(forward[0] * forward[0] + forward[1] * forward[1] + forward[2] * forward[2])
            if (forwardLength < MIN_AXIS_LENGTH) return null
            var component = 0.0
            for (iFor1 in 0..2) {
                // Ohne Schwerkraft; deren Anteil liegt ohnehin senkrecht zur Waagerechten
                val linear = accelerometer[iFor1] - gravity[iFor1]
                component += linear * forward[iFor1] / forwardLength
            }
            return component.takeIf { abs(it) < MAX_PLAUSIBLE_MPS2 }
        }

        // Stöße (Bordstein, Schlagloch) jenseits davon sind keine Fahrdynamik
        private const val MAX_PLAUSIBLE_MPS2 = 30.0
    }
}
