// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.location.Turn
import app.pedalfunk.esp32.location.TurnDetector
import org.junit.Assert.assertEquals
import org.junit.Test

class TurnDetectorTest {
    private fun nanos(seconds: Double) = (seconds * 1e9).toLong()

    /** Speist eine gleichbleibende Drehrate mit 50 Hz ein und liefert den Zustand am Ende */
    private fun feed(detector: TurnDetector, yawRate: Double, from: Double, to: Double, speed: Double? = 5.0): Turn {
        var time = from
        var turn = detector.turn
        while (time <= to + 1e-9) {
            turn = detector.update(yawRate, speed, nanos(time))
            time += 0.02
        }
        return turn
    }

    @Test
    fun turnNeedsSustainedYawRate() {
        val detector = TurnDetector()
        // Lenkerwackeln und sanfte Bögen sind keine Kurve
        assertEquals(Turn.NONE, feed(detector, 20.0, 0.0, 0.3))
        assertEquals(Turn.NONE, feed(detector, 6.0, 0.32, 3.0))
        // Positive Drehrate = nach links
        assertEquals(Turn.NONE, feed(detector, 12.0, 3.02, 3.4))
        assertEquals(Turn.LEFT, feed(detector, 12.0, 3.42, 3.6))
        // Bleibt, solange die Drehrate über der unteren Schwelle liegt
        assertEquals(Turn.LEFT, feed(detector, 5.0, 3.62, 6.0))
        // Endet erst nach der Haltezeit
        assertEquals(Turn.LEFT, feed(detector, 1.0, 6.02, 6.4))
        assertEquals(Turn.NONE, feed(detector, 1.0, 6.42, 6.6))
        assertEquals(Turn.RIGHT, feed(detector, -15.0, 6.62, 7.3))
    }

    @Test
    fun changingSidesNeedsTheFullThreshold() {
        val detector = TurnDetector()
        assertEquals(Turn.LEFT, feed(detector, 12.0, 0.0, 1.0))
        // Leichtes Gegenlenken beendet die Kurve, macht aber keine neue
        assertEquals(Turn.NONE, feed(detector, -5.0, 1.02, 2.0))
        assertEquals(Turn.RIGHT, feed(detector, -12.0, 2.02, 3.0))
    }

    @Test
    fun noTurnWhenStandingOrSpeedUnknown() {
        val detector = TurnDetector()
        // Rad im Stand herumgedreht
        assertEquals(Turn.NONE, feed(detector, 40.0, 0.0, 2.0, speed = 0.5))
        assertEquals(Turn.NONE, feed(detector, 40.0, 2.02, 4.0, speed = null))
        // Anhalten in der Kurve beendet sie sofort
        assertEquals(Turn.LEFT, feed(detector, 12.0, 4.02, 5.0))
        assertEquals(Turn.NONE, detector.update(12.0, 0.5, nanos(5.02)))
        detector.update(12.0, 5.0, nanos(5.04))
        detector.reset()
        assertEquals(Turn.NONE, detector.turn)
    }
}
