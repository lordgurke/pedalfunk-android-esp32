// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.ui.BlockedReason
import app.pedalfunk.esp32.ui.blockedReason
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class BlockedReasonTest {
    /**
     * Läuft alles, steht kein Grund im Weg – sonst klebte das Warndreieck im Bild, während daneben
     * Fahrzeuge gezeichnet werden.
     */
    @Test
    fun nothingIsWrongWhenEverythingRuns() {
        assertNull(blockedReason(connected = true, hasStatus = true, radioUp = true, hasPosition = true))
    }

    /**
     * Die fehlende Position wiegt am schwersten: Ohne sie fehlt auch die Karte, dann hilft der Hinweis
     * auf den Empfänger niemandem weiter.
     */
    @Test
    fun theMissingPositionOutweighsTheRest() {
        for (connected in listOf(true, false)) {
            for (radio in listOf(true, false)) {
                assertEquals(BlockedReason.NO_POSITION,
                             blockedReason(connected, hasStatus = true, radioUp = radio, hasPosition = false))
            }
        }
    }

    @Test
    fun theMissingEspComesBeforeItsRadio() {
        assertEquals(BlockedReason.NO_ESP,
                     blockedReason(connected = false, hasStatus = false, radioUp = false, hasPosition = true))
    }

    /**
     * Die beiden Fälle, die in der Statusleiste gleich aussahen und verschiedene Abhilfen haben:
     * Der ESP32 hängt und sagt nichts – oder er sagt, dass sein Funk nicht steht.
     */
    @Test
    fun aSilentEspIsNotTheSameAsASilentRadio() {
        assertEquals(BlockedReason.ESP_SILENT,
                     blockedReason(connected = true, hasStatus = false, radioUp = false, hasPosition = true))
        assertEquals(BlockedReason.RADIO_DOWN,
                     blockedReason(connected = true, hasStatus = true, radioUp = false, hasPosition = true))
    }

    /**
     * Jeder Grund braucht seinen eigenen Text, sonst steht in der Pille etwas Beliebiges
     */
    @Test
    fun everyReasonHasItsOwnText() {
        val texts = BlockedReason.entries.map { it.text }
        assertEquals("Text doppelt vergeben", texts.size, texts.toSet().size)
        assert(texts.all { it != 0 })
    }
}
