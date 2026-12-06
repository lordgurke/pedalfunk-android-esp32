// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.map

import java.io.Closeable
import java.io.IOException

/**
 * Mehrere Kartendateien als eine Karte: die von Hand geladene und die heruntergeladenen Regionen.
 *
 * Die Reihenfolge ist der Vorrang: Eine Kachel kommt aus der ersten Datei, die sie lesbar liefert.
 * Kacheln am Rand zweier Regionen stehen in beiden Dateien und sind gleich.
 *
 * Alle Dateien haben Zoomstufe und Formatversion der ersten – die Anzeige kennt für die ganze Karte nur
 * einen Wert. Was nicht passt, bleibt beim Zusammenstellen draußen (siehe of()).
 */
class MapSet private constructor(private val files: List<RoadMapFile>) : Closeable {
    val zoom: Int get() = files.first().zoom
    val version: Int get() = files.first().version
    val fileCount: Int get() = files.size
    // Summe über die Dateien; Randkacheln zählen je Datei
    val tileCount: Int get() = files.sumOf { it.tileCount }

    /**
     * @return entpackte Kacheldaten oder null, wenn keine Datei die Kachel lesbar hat
     */
    fun readTile(x: Int, y: Int): ByteArray? {
        for (file in files) {
            try {
                file.readTile(x, y)?.let { return it }
            } catch (error: IOException) {
                // Beschädigt oder gerade geschlossen: die nächste Datei versuchen
            }
        }
        return null
    }

    override fun close() = files.forEach(RoadMapFile::close)

    companion object {
        /**
         * @param candidates geöffnete Karten in der Reihenfolge ihres Vorrangs. Dateien mit anderer Zoomstufe
         *        oder Formatversion als die erste werden geschlossen und nicht aufgenommen.
         * @return null ohne Karte
         */
        fun of(candidates: List<RoadMapFile>): MapSet? {
            val first = candidates.firstOrNull() ?: return null
            val (matching, others) = candidates.partition { it.zoom == first.zoom && it.version == first.version }
            others.forEach(RoadMapFile::close)
            return MapSet(matching)
        }
    }
}
