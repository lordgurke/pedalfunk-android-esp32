// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.firmware.FirmwareState
import app.pedalfunk.esp32.firmware.FirmwareVersion
import app.pedalfunk.esp32.firmware.firmwareState
import app.pedalfunk.esp32.protocol.EspFirmware
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class FirmwareStateTest {
    private val bundled = FirmwareVersion(0, 3, 0)

    private fun state(
        attached: Boolean = true,
        connected: Boolean = true,
        firmware: EspFirmware? = null,
        appVersionCode: Int = 1,
    ) = firmwareState(attached, connected, firmware, bundled, appVersionCode)

    private fun firmware(major: Int, minor: Int, patch: Int, minimumAppVersionCode: Int? = null) =
        EspFirmware(major, minor, patch, protocolVersion = 1, minimumAppVersionCode = minimumAppVersionCode)

    @Test
    fun `ohne ESP gibt es nichts zu flashen`() {
        assertEquals(FirmwareState.NO_DEVICE, state(attached = false))
        assertFalse(FirmwareState.NO_DEVICE.canFlash)
        assertFalse(FirmwareState.NO_DEVICE.needsFlash)
    }

    @Test
    fun `angesteckt aber ungelesen ist noch kein Mangel`() {
        assertEquals(FirmwareState.NOT_CONNECTED, state(connected = false))
        assertFalse(FirmwareState.NOT_CONNECTED.needsFlash)
    }

    @Test
    fun `ein stummer ESP braucht Firmware`() {
        assertEquals(FirmwareState.SILENT, state(firmware = null))
        assertTrue(FirmwareState.SILENT.needsFlash)
    }

    @Test
    fun `aeltere Firmware laesst sich aktualisieren`() {
        assertEquals(FirmwareState.OUTDATED, state(firmware = firmware(0, 2, 0)))
        assertEquals(FirmwareState.OUTDATED, state(firmware = firmware(0, 2, 9)))
        assertTrue(FirmwareState.OUTDATED.needsFlash)
    }

    @Test
    fun `genau der mitgelieferte Stand braucht nichts`() {
        assertEquals(FirmwareState.CURRENT, state(firmware = firmware(0, 3, 0)))
        assertFalse(FirmwareState.CURRENT.needsFlash)
        // Trotzdem flashbar: im Debug-Menü auch eine eigene Datei
        assertTrue(FirmwareState.CURRENT.canFlash)
    }

    @Test
    fun `neuere Firmware stammt aus einem fremden Build`() {
        assertEquals(FirmwareState.NEWER, state(firmware = firmware(0, 4, 0)))
        assertEquals(FirmwareState.NEWER, state(firmware = firmware(1, 0, 0)))
        assertFalse(FirmwareState.NEWER.needsFlash)
    }

    @Test
    fun `eine Firmware mit zu hoher Anforderung schlaegt den Altersvergleich`() {
        // Neuere Firmware, die diese App ausschließt: nicht NEWER, sondern APP_TOO_OLD
        assertEquals(FirmwareState.APP_TOO_OLD, state(firmware = firmware(0, 4, 0, minimumAppVersionCode = 7)))
        // Auch eine ältere kann eine neuere App verlangen
        assertEquals(FirmwareState.APP_TOO_OLD, state(firmware = firmware(0, 2, 0, minimumAppVersionCode = 7)))
        assertTrue(FirmwareState.APP_TOO_OLD.needsFlash)
    }

    @Test
    fun `die eigene Version genuegt der Anforderung`() {
        assertEquals(FirmwareState.CURRENT, state(firmware = firmware(0, 3, 0, minimumAppVersionCode = 1)))
        assertEquals(FirmwareState.CURRENT, state(firmware = firmware(0, 3, 0, minimumAppVersionCode = 1), appVersionCode = 5))
    }

    @Test
    fun `Firmware vor 0_3 sagt nichts ueber die App und gilt nur als veraltet`() {
        assertEquals(FirmwareState.OUTDATED, state(firmware = firmware(0, 2, 0, minimumAppVersionCode = null)))
    }

    @Test
    fun `Versionen werden gelesen und abgewiesen`() {
        assertEquals(FirmwareVersion(0, 3, 0), FirmwareVersion.parse("0.3.0"))
        assertEquals(FirmwareVersion(12, 34, 56), FirmwareVersion.parse("12.34.56"))
        assertNull(FirmwareVersion.parse("0.3"))
        assertNull(FirmwareVersion.parse("0.3.0.1"))
        assertNull(FirmwareVersion.parse("0.3.x"))
        assertNull(FirmwareVersion.parse(""))
    }
}
