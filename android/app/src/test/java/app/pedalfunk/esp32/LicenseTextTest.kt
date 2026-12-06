// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.ui.reflowLicense
import org.junit.Assert.assertEquals
import org.junit.Test

class LicenseTextTest {
    @Test
    fun `fuegt die harten Umbrueche eines Absatzes zusammen`() {
        val text = """
            "License" shall mean the terms and conditions for use, reproduction,
            and distribution as defined by Sections 1 through 9 of this document.
        """.trimIndent()
        assertEquals(
            "\"License\" shall mean the terms and conditions for use, reproduction, " +
                "and distribution as defined by Sections 1 through 9 of this document.",
            reflowLicense(text))
    }

    @Test
    fun `haelt Absaetze auseinander`() {
        val text = "Erster Absatz, der lang genug ist um als umbrochen zu gelten und so.\n" +
            "Die zweite Zeile desselben Absatzes.\n" +
            "\n" +
            "Zweiter Absatz, ebenfalls lang genug um als umbrochener Fliesstext zu zaehlen.\n" +
            "Mit zweiter Zeile."
        val result = reflowLicense(text)
        assertEquals(2, result.split("\n\n").size)
        assertEquals(false, result.split("\n\n")[0].contains("Zweiter Absatz"))
    }

    @Test
    fun `laesst einen gesetzten Kopf in Ruhe`() {
        // Alle Zeilen deutlich kuerzer als ein umbrochener Satz: das ist Absicht
        val text = "                 Apache License\n" +
            "           Version 2.0, January 2004\n" +
            "        http://www.apache.org/licenses/"
        assertEquals(
            "Apache License\nVersion 2.0, January 2004\nhttp://www.apache.org/licenses/",
            reflowLicense(text))
    }

    @Test
    fun `entfernt die Einrueckung`() {
        val text = "      1. Definitions."
        assertEquals("1. Definitions.", reflowLicense(text))
    }

    @Test
    fun `vertraegt Windows-Zeilenenden und Leerzeilen mit Leerzeichen`() {
        val text = "Erster Absatz mit ausreichender Laenge fuer die Erkennung als Fliesstext.\r\n" +
            "Zweite Zeile.\r\n" +
            "   \r\n" +
            "Zweiter."
        assertEquals(
            "Erster Absatz mit ausreichender Laenge fuer die Erkennung als Fliesstext. Zweite Zeile." +
                "\n\nZweiter.",
            reflowLicense(text))
    }

    @Test
    fun `leerer Text bleibt leer`() {
        assertEquals("", reflowLicense(""))
        assertEquals("", reflowLicense("\n\n   \n"))
    }
}
