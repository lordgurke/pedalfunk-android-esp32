// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import org.junit.Assert.assertEquals
import org.junit.Test

/**
 * Spiegelt speedLimitState() aus src/public/app.js. Die Anzeige liegt in JavaScript und wird hier
 * nicht ausgeführt – dieser Test hält die Schwellen fest, damit sie beim Ändern auffallen.
 */
class SpeedLimitStateTest {
    private val unknown = 0
    private val unlimited = 255
    private val redMargin = 5

    private fun state(speedKmh: Double, limit: Int): String = when {
        limit == unknown || limit == unlimited -> "none"
        speedKmh > limit + redMargin -> "over"
        speedKmh > limit -> "above"
        else -> "none"
    }

    @Test
    fun belowAndAtTheLimitStaysNeutral() {
        assertEquals("none", state(45.0, 50))
        assertEquals("none", state(50.0, 50))
    }

    @Test
    fun aboveTheLimitTurnsYellowUntilFiveOver() {
        assertEquals("above", state(50.4, 50))
        assertEquals("above", state(55.0, 50))
    }

    @Test
    fun moreThanFiveOverTurnsRed() {
        assertEquals("over", state(55.1, 50))
        assertEquals("over", state(70.0, 50))
    }

    /**
     * Ohne bekanntes Limit und auf Wegen ohne Limit gibt es nichts zu überschreiten
     */
    @Test
    fun withoutALimitNothingIsFlagged() {
        assertEquals("none", state(120.0, unknown))
        assertEquals("none", state(200.0, unlimited))
    }
}
