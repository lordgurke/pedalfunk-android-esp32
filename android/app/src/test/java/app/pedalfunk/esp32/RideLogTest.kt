// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.location.MotionSensors
import app.pedalfunk.esp32.recording.RideLog
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class RideLogTest {
    @Test
    fun linesUseFixedNumberFormat() {
        assertEquals("H,1700000000000,123,ACME Phone-1,0.1.0", RideLog.start(1_700_000_000_000, 123, "ACME, Phone-1\n", "0.1.0"))
        assertEquals("G,5,51.2587840,7.1529380,4.25,311.5,3.9,0.40,12.0,160.2",
            RideLog.gnss(5, 51.258784, 7.152938, 4.25, 311.5, 3.9, 0.4, 12.0, 160.2))
        // Unbekanntes bleibt leer
        assertEquals("G,5,51.2587840,7.1529380,,,,,,", RideLog.gnss(5, 51.258784, 7.152938, null, null, null, null, null, Double.NaN))
        assertEquals("R,7,0.0123,-1.5000,0.0000", RideLog.vector('R', 7, 0.01234f, -1.5f, 0f))
        assertEquals("F,9,311.5,1,-12.3,right", RideLog.derived(9, 311.5, true, -12.34, "right"))
        assertEquals("F,9,,0,,none", RideLog.derived(9, null, false, null, "none"))
        assertEquals("T,11,left", RideLog.turn(11, "left"))
        assertEquals("M,13,cycle-track", RideLog.marker(13, RideLog.MARK_CYCLE_TRACK))
        assertEquals("M,13,cycle-lane", RideLog.marker(13, RideLog.MARK_CYCLE_LANE))
        // Ein Feld kann die Zeile nicht zerlegen
        assertEquals("M,13,ab", RideLog.marker(13, "a,b\n"))
    }

    @Test
    fun yawRateIsTheRotationAroundUp() {
        // Smartphone liegt flach (Schwerkraftsensor zeigt entlang +z): Drehung um z ist die Drehung um die Hochachse
        assertEquals(57.2958, MotionSensors.yawRateDegPerSec(floatArrayOf(0f, 0f, 1f), floatArrayOf(0f, 0f, 9.81f))!!, 0.001)
        // Hochkant am Lenker: jetzt zählt die Drehung um y
        assertEquals(-57.2958, MotionSensors.yawRateDegPerSec(floatArrayOf(0.3f, -1f, 0.2f), floatArrayOf(0f, 9.81f, 0f))!!, 0.001)
        // Im freien Fall gibt es kein "oben"
        assertNull(MotionSensors.yawRateDegPerSec(floatArrayOf(0f, 0f, 1f), floatArrayOf(0f, 0.1f, 0f)))
    }
}
