// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.service.ForegroundKind
import app.pedalfunk.esp32.service.foregroundKinds
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * Ein falscher Typ beendet die App beim Start des Dienstes – seit Android 14 nimmt das System
 * "connectedDevice" nur an, solange wirklich ein Gerät hängt.
 */
class ForegroundKindTest {
    @Test
    fun withoutADeviceTheTypeMustNotClaimOne() {
        for (location in listOf(true, false)) {
            assertFalse("ohne ESP darf connectedDevice nicht dabei sein",
                        foregroundKinds(deviceAttached = false, locationGranted = location)
                            .contains(ForegroundKind.CONNECTED_DEVICE))
        }
    }

    @Test
    fun withADeviceItIsClaimed() {
        assertTrue(foregroundKinds(deviceAttached = true, locationGranted = false)
                       .contains(ForegroundKind.CONNECTED_DEVICE))
    }

    /**
     * Ohne irgendeinen Typ ließe sich der Dienst nicht anmelden – dann muss specialUse herhalten
     */
    @Test
    fun thereIsAlwaysSomeType() {
        assertEquals(setOf(ForegroundKind.SPECIAL_USE),
                     foregroundKinds(deviceAttached = false, locationGranted = false))
        for (device in listOf(true, false)) {
            for (location in listOf(true, false)) {
                assertTrue(foregroundKinds(device, location).isNotEmpty())
            }
        }
    }

    /**
     * specialUse ist nur der Rückfall: Sobald es einen echten Grund gibt, steht der dort
     */
    @Test
    fun specialUseOnlyWhenNothingElseFits() {
        assertFalse(foregroundKinds(deviceAttached = true, locationGranted = false)
                        .contains(ForegroundKind.SPECIAL_USE))
        assertFalse(foregroundKinds(deviceAttached = false, locationGranted = true)
                        .contains(ForegroundKind.SPECIAL_USE))
        assertEquals(setOf(ForegroundKind.CONNECTED_DEVICE, ForegroundKind.LOCATION),
                     foregroundKinds(deviceAttached = true, locationGranted = true))
    }
}
