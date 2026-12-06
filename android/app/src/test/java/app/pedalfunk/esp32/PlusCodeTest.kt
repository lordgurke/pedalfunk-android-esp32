// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.location.PlusCode
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Test

class PlusCodeTest {
    private fun assertPosition(latitude: Double, longitude: Double, actual: PlusCode.Position?, tolerance: Double = 0.00001) {
        assertNotNull(actual)
        assertEquals(latitude, actual!!.latitudeDeg, tolerance)
        assertEquals(longitude, actual.longitudeDeg, tolerance)
    }

    @Test
    fun fullCodes() {
        // Mitte des Kästchens (etwa 14 m Kantenlänge)
        assertPosition(51.2585625, 7.1520625, PlusCode.decode("9F397552+CR"))
        // Kleinschreibung, Leerzeichen und eine angehängte Ortsangabe stören nicht
        assertPosition(51.2585625, 7.1520625, PlusCode.decode("  9f397552+cr Wuppertal, Deutschland "))
        // Elfte Stelle verfeinert das Kästchen
        assertPosition(51.2586125, 7.152109375, PlusCode.decode("9F397552+CRX"))
        // Bekannte Beispiele aus der Beschreibung des Formats
        assertPosition(47.3655625, 8.5249375, PlusCode.decode("8FVC9G8F+6X"))
        assertPosition(-41.273125, 174.785875, PlusCode.decode("4VCPPQGP+Q9"), 0.0001)
        // Aufgefüllt: ein Gebiet von einem Grad Kantenlänge
        assertPosition(51.5, 7.5, PlusCode.decode("9F390000+"))
    }

    @Test
    fun shortCodesNeedAReference() {
        assertNull(PlusCode.decode("7552+CR"))
        assertPosition(51.2585625, 7.1520625, PlusCode.decode("7552+CR Wuppertal", 51.26, 7.15))
        // Gemeint ist das nächstgelegene Kästchen, auch über die Grenze des Gitters hinweg
        assertPosition(51.2585625, 7.1520625, PlusCode.decode("7552+CR", 50.99, 6.99))
        assertPosition(51.2585625, 7.1520625, PlusCode.decode("52+CR", 51.2581, 7.1529))
        // Weit weg: dasselbe Kürzel bezeichnet dort einen anderen Ort
        assertPosition(52.2585625, 13.1520625, PlusCode.decode("7552+CR", 52.5163, 13.3777))
    }

    @Test
    fun rejectsEverythingElse() {
        for (text in listOf("", "51.25858, 7.152021", "9F397552", "9F397552+C", "9F39A552+CR", "9F3975520+CR", "9F39+7552+CR",
                            "9F3900+", "9F390000+CR", "0F397552+CR", "+", "9F397552+CRXXXXXXX", "XX397552+CR", "9F3+CR")) {
            assertNull(text, PlusCode.decode(text, 51.0, 7.0))
        }
    }
}
