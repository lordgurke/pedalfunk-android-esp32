// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.ui

/**
 * Bricht einen Lizenztext für die Anzeige neu um.
 *
 * Lizenzdateien sind auf rund 70 Zeichen harte Zeilen gesetzt. Auf einem Telefon bricht die
 * Anzeige zusätzlich um, und aus jeder Zeile werden zwei – eine lange und ein Rest von drei
 * Wörtern. Deshalb werden die harten Umbrüche innerhalb eines Absatzes aufgelöst und die Anzeige
 * umbricht selbst.
 *
 * Leerzeilen trennen Absätze und bleiben. Die Einrückung fällt weg: Auf schmalen Schirmen kostet
 * sie Platz, und die Gliederung trägt ohnehin die Nummerierung.
 *
 * **Absichtlich gesetzte Blöcke bleiben unangetastet** – der Kopf mit Titel, Version und URL
 * etwa. Erkannt werden sie daran, dass alle ihre Zeilen deutlich kürzer sind als der Satzspiegel:
 * So kurz schreibt niemand, der auf 70 Zeichen umbricht.
 */
fun reflowLicense(text: String): String {
    val blocks = text.replace("\r\n", "\n").split(Regex("\n[ \t]*\n"))
    return blocks.joinToString("\n\n") { block ->
        val lines = block.split('\n').map { it.trim() }.filter { it.isNotEmpty() }
        when {
            lines.isEmpty() -> ""
            // Eine einzelne Zeile hat keinen Umbruch, der aufzulösen wäre
            lines.size == 1 -> lines.first()
            // Durchweg kurze Zeilen sind gesetzt, nicht umbrochen
            lines.all { it.length <= DELIBERATE_LINE_LENGTH } -> lines.joinToString("\n")
            else -> lines.joinToString(" ")
        }
    }.trim()
}

/**
 * Bis hierher gilt eine Zeile als absichtlich kurz. Umbrochene Lizenztexte liegen bei 70 bis 80
 * Zeichen, gesetzte Köpfe und Adressen deutlich darunter.
 */
private const val DELIBERATE_LINE_LENGTH = 45
