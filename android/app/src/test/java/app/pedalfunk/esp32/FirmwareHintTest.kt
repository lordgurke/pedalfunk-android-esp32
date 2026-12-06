// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.ui.espSilent
import app.pedalfunk.esp32.ui.settled
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.flow
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.flow.toList
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class FirmwareHintTest {
    @Test
    fun `stumm ist nur ein offener ESP ohne Status`() {
        assertTrue(espSilent(connected = true, hasStatus = false))
        // Meldet er sich, ist alles in Ordnung
        assertFalse(espSilent(connected = true, hasStatus = true))
        // Ohne Verbindung fehlt das Gerät oder die Freigabe – dann hilft keine Firmware
        assertFalse(espSilent(connected = false, hasStatus = false))
        assertFalse(espSilent(connected = false, hasStatus = true))
    }

    @Test
    fun `ein kurzes Schweigen beim Verbinden zaehlt nicht`() = runBlocking {
        val states = flow {
            emit(true)
            delay(20)
            // Der erste Status kommt, bevor die Wartezeit um ist
            emit(false)
            delay(50)
        }
        assertEquals(listOf(false), states.settled(graceMs = 100).toList())
    }

    @Test
    fun `anhaltendes Schweigen fuehrt zum Hinweis`() = runBlocking {
        assertEquals(listOf(true), flowOf(true).settled(graceMs = 20).toList())
    }

    @Test
    fun `meldet sich der ESP, geht der Hinweis sofort weg`() = runBlocking {
        val states = flow {
            emit(true)
            delay(50)
            emit(false)
            delay(50)
        }
        // Erst der Hinweis, dann ohne weitere Wartezeit zurück
        assertEquals(listOf(true, false), states.settled(graceMs = 20).toList())
    }
}
