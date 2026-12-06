// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.location.ForwardAcceleration
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlin.math.cos
import kotlin.math.sin

class ForwardAccelerationTest {
    // Hochkant am Lenker, um 35° nach hinten gekippt (wie in den aufgezeichneten Fahrten)
    private val tilt = Math.toRadians(35.0)
    private val gravity = floatArrayOf(0f, (9.81 * sin(tilt)).toFloat(), (9.81 * cos(tilt)).toFloat())

    /** Accelerometer bei waagerechter Beschleunigung in Fahrtrichtung bzw. quer dazu (nach rechts) */
    private fun reading(forward: Double, right: Double = 0.0): FloatArray {
        // Waagerecht vorwärts in Geräteachsen: Oberkante (Y) und Rückseite (-Z) anteilig
        val forwardY = cos(tilt)
        val forwardZ = -sin(tilt)
        return floatArrayOf(
            (gravity[0] + right).toFloat(),
            (gravity[1] + forward * forwardY).toFloat(),
            (gravity[2] + forward * forwardZ).toFloat(),
        )
    }

    @Test
    fun forwardComponentIgnoresTiltAndSideways() {
        val g = DoubleArray(3) { gravity[it].toDouble() }
        assertEquals(2.0, ForwardAcceleration.forwardComponent(reading(2.0), g)!!, 1e-4)
        assertEquals(-3.0, ForwardAcceleration.forwardComponent(reading(-3.0), g)!!, 1e-4)
        assertEquals(0.0, ForwardAcceleration.forwardComponent(reading(0.0, right = 2.0), g)!!, 1e-4)
        // Flach liegend und senkrecht stehend gibt es weiter eine Richtung
        assertNotNull(ForwardAcceleration.forwardComponent(floatArrayOf(0f, 1f, 9.81f), doubleArrayOf(0.0, 0.0, 9.81)))
        assertNotNull(ForwardAcceleration.forwardComponent(floatArrayOf(0f, 9.81f, -1f), doubleArrayOf(0.0, 9.81, 0.0)))
        // Ohne Schwerkraft keine Richtung
        assertNull(ForwardAcceleration.forwardComponent(floatArrayOf(0f, 0f, 0f), doubleArrayOf(0.0, 0.0, 0.0)))
    }

    /**
     * Fahrt mit wechselndem Tempo: Sensor und GNSS passen zusammen (bzw. bei quer montiertem Smartphone nicht)
     *
     * @param crosswise Beschleunigung kommt beim Sensor quer statt längs an
     */
    private fun ride(estimator: ForwardAcceleration, seconds: Int, crosswise: Boolean = false): Long {
        estimator.onGravity(gravity)
        var speed = 5.0
        var nanos = 1_000_000_000L
        for (second in 0 until seconds) {
            // Abwechselnd beschleunigen und bremsen, mit etwas Pause dazwischen
            val acceleration = when (second % 8) { 0, 1 -> 0.8; 4, 5 -> -0.8; else -> 0.0 }
            for (sample in 0 until 50) {
                nanos += 20_000_000L
                estimator.onAccelerometer(if (crosswise) reading(0.0, acceleration) else reading(acceleration), nanos)
            }
            speed += acceleration
            estimator.onGnssSpeed(speed, nanos)
        }
        return nanos
    }

    @Test
    fun valueOnlyAfterTheAxisIsConfirmedByGnss() {
        val estimator = ForwardAcceleration()
        val early = ride(estimator, 10)
        assertFalse(estimator.trusted)
        assertNull(estimator.value(early))

        val later = ride(estimator, 40)
        assertTrue(estimator.trusted)
        assertNotNull(estimator.value(later))
        // Zu alt: kein Wert
        assertNull(estimator.value(later + 1_000_000_000L))
    }

    @Test
    fun crosswiseMountIsNeverTrusted() {
        val estimator = ForwardAcceleration()
        val end = ride(estimator, 120, crosswise = true)
        assertFalse(estimator.trusted)
        assertNull(estimator.value(end))
    }

    @Test
    fun filteredValueFollowsBrakingWithinASecond() {
        val estimator = ForwardAcceleration()
        var nanos = ride(estimator, 40)
        assertTrue(estimator.trusted)
        repeat(50) {
            nanos += 20_000_000L
            estimator.onAccelerometer(reading(-3.0), nanos)
        }
        val value = estimator.value(nanos)!!
        assertTrue("nach 1 s Bremsen: $value", value < -2.0)
    }
}
