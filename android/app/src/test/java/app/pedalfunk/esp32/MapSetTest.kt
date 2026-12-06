// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.map.MapSet
import app.pedalfunk.esp32.map.RoadMapFile
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File

/**
 * Mehrere Karten als eine, mit Kopien der Fixture roadmap-test.cbrm (zwei Kacheln: 8800/5373 und 8801/5373)
 */
class MapSetTest {
    @get:Rule
    val folder = TemporaryFolder()

    private fun fixtureBytes(): ByteArray = javaClass.classLoader!!.getResourceAsStream("roadmap-test.cbrm")!!.readBytes()

    /** Kacheln um einige Spalten nach Osten verschoben – als wäre es die Nachbarregion */
    private fun shifted(columns: Int): ByteArray = fixtureBytes().also { bytes ->
        // Kopf 16 Byte, je Kachel 20 Byte Index, darin zuerst die Spalte (Little Endian)
        for (iFor1 in 16 until 16 + 2 * 20 step 20) {
            bytes[iFor1] = (bytes[iFor1] + columns).toByte()
        }
    }

    private fun open(bytes: ByteArray): RoadMapFile {
        val file: File = folder.newFile().apply { writeBytes(bytes) }
        return RoadMapFile.open(file)
    }

    @Test
    fun noMapsNoSet() {
        assertNull(MapSet.of(emptyList()))
    }

    @Test
    fun combinesRegions() {
        val maps = MapSet.of(listOf(open(fixtureBytes()), open(shifted(2))))!!
        assertEquals(2, maps.fileCount)
        assertEquals(4, maps.tileCount)
        assertEquals(14, maps.zoom)
        assertEquals(2, maps.version)
        assertNotNull(maps.readTile(8800, 5373))
        assertNotNull(maps.readTile(8802, 5373))
        assertNull(maps.readTile(8799, 5373))
        maps.close()
    }

    @Test
    fun firstFileHasPriority() {
        // Dieselbe Kachel in beiden Dateien, in der zweiten mit zerstörten Daten: Es antwortet die erste
        val damaged = fixtureBytes().also { bytes -> (16 + 2 * 20 until bytes.size).forEach { bytes[it] = 0x55 } }
        val intactFirst = MapSet.of(listOf(open(fixtureBytes()), open(damaged)))!!
        assertNotNull(intactFirst.readTile(8800, 5373))
        // Umgekehrt fällt die Anfrage auf die zweite Datei durch
        val damagedFirst = MapSet.of(listOf(open(damaged), open(fixtureBytes())))!!
        assertNotNull(damagedFirst.readTile(8800, 5373))
    }

    @Test
    fun leavesOutFilesWithOtherZoomOrVersion() {
        // Byte 8 des Kopfs ist die Zoomstufe, Byte 4 die Versionsziffer
        val otherZoom = shifted(2).also { it[8] = 15 }
        val olderFormat = shifted(4).also { it[4] = '1'.code.toByte() }
        val maps = MapSet.of(listOf(open(fixtureBytes()), open(otherZoom), open(olderFormat)))!!
        assertEquals(1, maps.fileCount)
        assertNull(maps.readTile(8802, 5373))
        assertNull(maps.readTile(8804, 5373))
    }
}
