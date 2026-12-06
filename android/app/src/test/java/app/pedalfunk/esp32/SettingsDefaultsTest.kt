// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.settings.WarnerSettings
import app.pedalfunk.esp32.settings.WarningSpeech
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * Die Vorgaben sind eine bewusste Entscheidung, keine Nebensache: Unterwegs soll das Smartphone nicht
 * dauernd reden. Dieser Test hält sie fest, damit sie nicht beiläufig zurückkippen.
 */
class SettingsDefaultsTest {
    private val defaults = WarnerSettings()

    @Test
    fun speechIsRestrained() {
        // Gelb kommt oft – da bleibt es beim Ton
        assertEquals(WarningSpeech.OFF, defaults.cautionSpeech)
        // Rot meldet sich, aber knapp
        assertEquals(WarningSpeech.SHORT, defaults.dangerSpeech)
    }

    @Test
    fun chatterIsOffByDefault() {
        assertFalse("Zustand ansagen", defaults.announceInfo)
        assertFalse("Blinker-Klicken", defaults.turnClick)
        assertFalse("Warnungen als Benachrichtigung", defaults.showNotifications)
    }

    /**
     * Was an bleibt: Gefahrenstellen melden sich, und eine Warnung weckt den Bildschirm – das ist
     * unabhängig vom Benachrichtigungs-Banner.
     */
    @Test
    fun theImportantThingsStayOn() {
        assertTrue("Gefahrenstellen", defaults.announceHazards)
        assertTrue("Bildschirm aufwecken", defaults.wakeScreen)
    }
}
