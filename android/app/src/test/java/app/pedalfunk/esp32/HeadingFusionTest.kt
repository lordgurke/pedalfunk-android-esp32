// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.location.EgoFeed
import app.pedalfunk.esp32.location.HeadingFusion
import app.pedalfunk.esp32.protocol.EgoMessage
import app.pedalfunk.esp32.settings.SimulationSettings
import app.pedalfunk.esp32.settings.WarnerSettings
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class HeadingFusionTest {
    private val second = 1_000_000_000L
    private val gyroStep = 20_000_000L

    /** Gyroskop mit 50 Hz über die angegebene Dauer */
    private fun HeadingFusion.rotate(yawRateDegPerSec: Double, fromNanos: Long, seconds: Double): Long {
        var time = fromNanos
        val end = fromNanos + (seconds * second).toLong()
        while (time <= end) {
            onGyro(yawRateDegPerSec, time)
            time += gyroStep
        }
        return time
    }

    @Test
    fun noHeadingWithoutGnss() {
        val fusion = HeadingFusion()
        fusion.rotate(10.0, 0, 1.0)
        assertNull(fusion.headingDeg())
        assertFalse(fusion.isTrusted(second))
    }

    @Test
    fun gyroCarriesHeadingThroughStandstill() {
        val fusion = HeadingFusion()
        var time = fusion.rotate(0.0, 0, 0.1)
        fusion.onGnss(90.0, 5.0, time)
        assertEquals(90.0, fusion.headingDeg()!!, 1e-9)
        assertTrue(fusion.isTrusted(time))

        // Im Stand 90 Grad nach links drehen (30 Grad/s über 3 s): Kurs 90 -> 0, GNSS liefert dabei nichts
        time = fusion.rotate(30.0, time, 3.0)
        fusion.onGnss(123.0, 0.3, time)
        assertEquals(0.0, HeadingFusion.difference(fusion.headingDeg()!!, 0.0), 1.5)
        assertTrue(fusion.isTrusted(time))
    }

    @Test
    fun rightTurnIncreasesHeadingAndWrapsAround() {
        val fusion = HeadingFusion()
        var time = fusion.rotate(0.0, 0, 0.1)
        fusion.onGnss(350.0, 5.0, time)
        time = fusion.rotate(-20.0, time, 1.0)
        assertEquals(10.0, fusion.headingDeg()!!, 1.0)
    }

    @Test
    fun gnssCorrectsDriftGradually() {
        val fusion = HeadingFusion()
        var time = fusion.rotate(0.0, 0, 0.1)
        fusion.onGnss(0.0, 5.0, time)
        // Kurs driftet nicht, GNSS meldet aber dauerhaft 20 Grad: schrittweise annähern, nicht springen
        fusion.onGnss(20.0, 5.0, time)
        assertEquals(5.0, fusion.headingDeg()!!, 1e-9)
        repeat(20) {
            time = fusion.rotate(0.0, time, 1.0)
            fusion.onGnss(20.0, 5.0, time)
        }
        assertEquals(20.0, fusion.headingDeg()!!, 0.2)
    }

    @Test
    fun correctionTakesShortestWayAcrossNorth() {
        val fusion = HeadingFusion()
        val time = fusion.rotate(0.0, 0, 0.1)
        fusion.onGnss(350.0, 5.0, time)
        fusion.onGnss(10.0, 5.0, time)
        // 350 -> 355, nicht über Süden
        assertEquals(355.0, fusion.headingDeg()!!, 1e-9)
    }

    @Test
    fun slowGnssBearingIsIgnored() {
        val fusion = HeadingFusion()
        fusion.onGnss(90.0, 0.5, 0)
        assertNull(fusion.headingDeg())
    }

    @Test
    fun trustEndsAfterGyroGapUntilNextGnssFix() {
        val fusion = HeadingFusion()
        var time = fusion.rotate(0.0, 0, 0.1)
        fusion.onGnss(90.0, 5.0, time)
        // Sensor zwei Sekunden weg: Drehungen können fehlen
        time += 2 * second
        fusion.onGyro(0.0, time)
        assertFalse(fusion.isTrusted(time))
        // Der nächste GNSS-Kurs setzt hart neu auf
        fusion.onGnss(200.0, 5.0, time)
        assertEquals(200.0, fusion.headingDeg()!!, 1e-9)
        assertTrue(fusion.isTrusted(time))
    }

    @Test
    fun trustExpiresWithoutCorrection() {
        val fusion = HeadingFusion(maximumUncorrectedSeconds = 10.0)
        var time = fusion.rotate(0.0, 0, 0.1)
        fusion.onGnss(90.0, 5.0, time)
        time = fusion.rotate(0.0, time, 11.0)
        assertFalse(fusion.isTrusted(time))
    }

    @Test
    fun yawRateIsSmoothed() {
        val fusion = HeadingFusion()
        assertNull(fusion.yawRateDegPerSec())
        fusion.rotate(20.0, 0, 3.0)
        assertEquals(20.0, fusion.yawRateDegPerSec()!!, 0.1)
    }

    @Test
    fun fusedHeadingReplacesGnssOnlyWhenTrusted() {
        val gnss = EgoMessage(52.0, 13.0, 0.2, null, 5.0, 100)
        val fusion = HeadingFusion()
        // Ohne verlässlichen Kurs bleibt die Meldung wie sie ist (ohne Kurs, nicht "verlässlich")
        val untouched = EgoFeed.applyFusion(gnss, fusion, 0)
        assertNull(untouched.headingDeg)
        assertFalse(untouched.headingTrusted)

        val time = fusion.rotate(0.0, 0, 0.1)
        fusion.onGnss(45.0, 5.0, time)
        val fused = EgoFeed.applyFusion(gnss, fusion, time)
        assertEquals(45.0, fused.headingDeg!!, 1e-9)
        assertTrue(fused.headingTrusted)
        assertEquals(0.0, fused.yawRateDegPerSec!!, 1e-9)
    }

    @Test
    fun simulatedEgoUsesConfiguredValues() {
        val settings = WarnerSettings(simulation = SimulationSettings(true, 51.25, 7.15, 270.0, 18.0))
        val ego = EgoFeed.simulatedEgo(settings)
        assertEquals(51.25, ego.latitudeDeg, 1e-9)
        assertEquals(7.15, ego.longitudeDeg, 1e-9)
        assertEquals(270.0, ego.headingDeg!!, 1e-9)
        assertEquals(5.0, ego.speedMps!!, 1e-9)
        // Auch bei 0 km/h muss der Kurs gelten
        assertTrue(ego.headingTrusted)
        assertEquals(0L, ego.ageMs)
    }

    @Test
    fun simulationSettingsAreValidated() {
        assertTrue(SimulationSettings(true, 51.25, 7.15, 359.9, 0.0).isValid)
        assertFalse(SimulationSettings(true, 91.0, 7.15, 0.0, 0.0).isValid)
        assertFalse(SimulationSettings(true, 51.0, 181.0, 0.0, 0.0).isValid)
        assertFalse(SimulationSettings(true, 51.0, 7.0, 360.0, 0.0).isValid)
        assertFalse(SimulationSettings(true, 51.0, 7.0, 0.0, -1.0).isValid)
        assertFalse(SimulationSettings(true, Double.NaN, 7.0, 0.0, 0.0).isValid)
    }
}
