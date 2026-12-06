// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.protocol.EspFirmware
import app.pedalfunk.esp32.service.transmitOrderNeedsResend
import app.pedalfunk.esp32.service.wantedTransmitOrder
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class TransmitOrderTest {
    private fun firmware(switchable: Boolean, capable: Boolean) =
        EspFirmware(0, 6, 0, 1, 1, transmitCapable = capable, modeSwitchable = switchable,
                    txTestMode = false, normalMhz = 5900, testMhz = 5825)

    @Test
    fun `eine Firmware die nur umschalten kann bekommt den Befehl trotzdem`() {
        // Der Fehler, den dieser Test festhält: Die Bedingung hing an transmitCapable, also
        // verwarf der Dienst den Befehl, den die Oberflaeche angeboten hatte
        assertEquals(true, wantedTransmitOrder(true, supportsConfig = true,
                                               firmware = firmware(switchable = true, capable = false)))
    }

    @Test
    fun `eine Sendefirmware ebenso`() {
        assertEquals(true, wantedTransmitOrder(true, supportsConfig = true,
                                               firmware = firmware(switchable = true, capable = true)))
    }

    @Test
    fun `ohne Umschaltfaehigkeit keine Angabe`() {
        assertNull(wantedTransmitOrder(true, supportsConfig = true,
                                       firmware = firmware(switchable = false, capable = true)))
    }

    @Test
    fun `ohne gemeldete Firmware keine Angabe`() {
        assertNull(wantedTransmitOrder(true, supportsConfig = true, firmware = null))
    }

    @Test
    fun `ohne Engine die Einstellungen annimmt keine Angabe`() {
        assertNull(wantedTransmitOrder(true, supportsConfig = false,
                                       firmware = firmware(switchable = true, capable = true)))
    }

    @Test
    fun `nach einem Neustart des ESP wird die Betriebsart neu bestellt`() {
        // Bestellt war ein, der ESP meldet aus: Er hat sie beim Neustart vergessen
        assertEquals(true, transmitOrderNeedsResend(wanted = true, ordered = true, reported = false))
    }

    @Test
    fun `solange der ESP die bestellte Betriebsart faehrt passiert nichts`() {
        assertEquals(false, transmitOrderNeedsResend(wanted = true, ordered = true, reported = true))
        assertEquals(false, transmitOrderNeedsResend(wanted = false, ordered = false, reported = false))
    }

    @Test
    fun `eine geaenderte Einstellung wird in jedem Fall bestellt`() {
        assertEquals(true, transmitOrderNeedsResend(wanted = true, ordered = null, reported = false))
        assertEquals(true, transmitOrderNeedsResend(wanted = false, ordered = true, reported = true))
    }

    @Test
    fun `ohne Angabe wird nichts bestellt`() {
        // Firmware kann nicht umschalten: Dann ist auch eine abweichende Meldung kein Grund
        assertEquals(false, transmitOrderNeedsResend(wanted = null, ordered = true, reported = false))
    }

    @Test
    fun `das Abschalten wird genauso bestellt`() {
        assertEquals(false, wantedTransmitOrder(false, supportsConfig = true,
                                                firmware = firmware(switchable = true, capable = true)))
    }
}
