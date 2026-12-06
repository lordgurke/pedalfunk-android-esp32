// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.map.RoadMapFile
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertThrows
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File
import java.io.IOException
import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * Liest die Karte src/tests/fixtures/roadmap-test.cbrm, erzeugt mit tools/roadmap (drei Wege in zwei Kacheln).
 */
class RoadMapFileTest {
    @get:Rule
    val folder = TemporaryFolder()

    private fun fixtureBytes(): ByteArray {
        val stream = javaClass.classLoader!!.getResourceAsStream("roadmap-test.cbrm")
        assertNotNull("Fixture roadmap-test.cbrm fehlt im Test-Classpath", stream)
        return stream!!.readBytes()
    }

    private fun fileWith(bytes: ByteArray): File = folder.newFile().apply { writeBytes(bytes) }

    private data class Line(val kind: Int, val flags: Int, val speed: Int, val points: List<Pair<Int, Int>>)

    /** Linienzüge einer entpackten Kachel (Format 2) */
    private fun decode(tile: ByteArray): List<Line> {
        val buffer = ByteBuffer.wrap(tile).order(ByteOrder.LITTLE_ENDIAN)
        return List(buffer.short.toInt() and 0xFFFF) {
            val kind = buffer.get().toInt()
            val flags = buffer.get().toInt()
            val speed = buffer.get().toInt() and 0xFF
            val count = buffer.short.toInt() and 0xFFFF
            var x = buffer.short.toInt() and 0xFFFF
            var y = buffer.short.toInt() and 0xFFFF
            val points = mutableListOf(x to y)
            repeat(count - 1) {
                x += buffer.short
                y += buffer.short
                points += x to y
            }
            Line(kind, flags, speed, points)
        }
    }

    @Test
    fun readsTilesWrittenByThePythonTool() {
        RoadMapFile.open(fileWith(fixtureBytes())).use { map ->
            assertEquals(2, map.version)
            assertEquals(14, map.zoom)
            assertEquals(2, map.tileCount)

            val lines = decode(map.readTile(8800, 5373)!!)
            assertEquals(listOf(1, 3), lines.map { it.kind })
            // Hauptstraße: Einbahnstraße in Linienrichtung, Tempo 50; Radweg: nichts bekannt
            assertEquals(listOf(1 to 50, 0 to 0), lines.map { it.flags to it.speed })
            // Die Nord-Süd-Straße: x bleibt gleich, y nimmt nach Norden ab
            val northSouth = lines[1].points
            assertEquals(northSouth.first().first, northSouth.last().first)
            assertEquals(true, northSouth.first().second > northSouth.last().second)
            lines.forEach { line -> line.points.forEach { (x, y) -> assertEquals(true, x in 0..4096 && y in 0..4096) } }

            // Wohnstraße: Einbahnstraße, für Räder frei (Bits 0 und 2), Tempo 30
            val residential = decode(map.readTile(8801, 5373)!!).single()
            assertEquals(Triple(2, 5, 30), Triple(residential.kind, residential.flags, residential.speed))
            assertNull(map.readTile(1, 1))
            assertNull(map.readTile(8800, 5374))
        }
    }

    @Test
    fun rejectsFilesThatAreNotMaps() {
        assertThrows(IOException::class.java) { RoadMapFile.open(fileWith(ByteArray(0))) }
        assertThrows(IOException::class.java) { RoadMapFile.open(fileWith("Das ist keine Karte, nur Text.".toByteArray())) }
        val wrongMagic = fixtureBytes().also { it[0] = 'X'.code.toByte() }
        assertThrows(IOException::class.java) { RoadMapFile.open(fileWith(wrongMagic)) }
        // Unbekannte Formatversion
        val futureVersion = fixtureBytes().also { it[4] = '9'.code.toByte() }
        assertThrows(IOException::class.java) { RoadMapFile.open(fileWith(futureVersion)) }
    }

    @Test
    fun stillOpensOlderMapFormat() {
        // Kopf und Index sind in Format 1 gleich aufgebaut – nur die Kacheldaten unterscheiden sich
        val versionOne = fixtureBytes().also { it[4] = '1'.code.toByte() }
        RoadMapFile.open(fileWith(versionOne)).use { map ->
            assertEquals(1, map.version)
            assertEquals(2, map.tileCount)
        }
    }

    @Test
    fun rejectsManipulatedIndex() {
        val original = fixtureBytes()
        // Abgeschnitten: der Index zeigt hinter das Dateiende
        assertThrows(IOException::class.java) { RoadMapFile.open(fileWith(original.copyOf(original.size - 10))) }
        // Kachelzahl riesig
        val hugeCount = original.clone().also { ByteBuffer.wrap(it).order(ByteOrder.LITTLE_ENDIAN).putInt(12, Int.MAX_VALUE) }
        assertThrows(IOException::class.java) { RoadMapFile.open(fileWith(hugeCount)) }
        // Offset der ersten Kachel zeigt in den Kopf
        val badOffset = original.clone().also { ByteBuffer.wrap(it).order(ByteOrder.LITTLE_ENDIAN).putLong(16 + 8, 0L) }
        assertThrows(IOException::class.java) { RoadMapFile.open(fileWith(badOffset)) }
        // Index nicht sortiert: beide Einträge mit derselben Kachel
        val unsorted = original.clone().also { ByteBuffer.wrap(it).order(ByteOrder.LITTLE_ENDIAN).putInt(16 + 20, 8800) }
        assertThrows(IOException::class.java) { RoadMapFile.open(fileWith(unsorted)) }
    }

    @Test
    fun reportsDamagedTileData() {
        val damaged = fixtureBytes()
        // Mitten in die komprimierten Daten der ersten Kachel schreiben
        for (iFor1 in 60 until 70) damaged[iFor1] = 0x55
        RoadMapFile.open(fileWith(damaged)).use { map ->
            assertThrows(IOException::class.java) { map.readTile(8800, 5373) }
        }
    }
}
