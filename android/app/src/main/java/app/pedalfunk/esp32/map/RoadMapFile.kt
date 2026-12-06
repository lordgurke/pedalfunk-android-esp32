// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.map

import java.io.Closeable
import java.io.File
import java.io.IOException
import java.io.RandomAccessFile
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.zip.DataFormatException
import java.util.zip.Inflater

/**
 * Offline-Straßenkarte im Format "CBRM2" (erzeugt von tools/roadmap, Beschreibung dort in roadmap.py).
 * Ältere "CBRM1"-Karten (ohne Tempolimit und Einbahn-Kennzeichen) werden weiter gelesen.
 *
 * Der Index wird beim Öffnen einmal gelesen, Kacheln kommen bei Bedarf von der Platte.
 * Die Datei stammt von außen (Import): Alle Längen und Offsets werden geprüft.
 */
class RoadMapFile private constructor(
    private val file: RandomAccessFile,
    // Formatversion: 1 = nur Geometrie, 2 = mit Tempolimit und Einbahn-Kennzeichen je Linienzug
    val version: Int,
    val zoom: Int,
    private val keys: LongArray,
    private val offsets: LongArray,
    private val lengths: IntArray,
) : Closeable {
    val tileCount: Int get() = keys.size

    /**
     * @return entpackte Kacheldaten oder null, wenn die Kachel fehlt
     * @throws IOException bei beschädigten Daten
     */
    @Synchronized
    fun readTile(x: Int, y: Int): ByteArray? {
        val index = keys.binarySearch(key(x, y))
        if (index < 0) return null
        val compressed = ByteArray(lengths[index])
        file.seek(offsets[index])
        file.readFully(compressed)
        return inflate(compressed)
    }

    @Synchronized
    override fun close() = file.close()

    companion object {
        private val MAGIC_PREFIX = "CBRM".toByteArray(Charsets.US_ASCII)
        private val SUPPORTED_VERSIONS = 1..2
        private const val HEADER_SIZE = 16
        private const val INDEX_ENTRY_SIZE = 20
        // Schutz vor kaputten oder präparierten Dateien
        private const val MAX_TILES = 4_000_000
        private const val MAX_COMPRESSED_TILE = 4 * 1024 * 1024
        private const val MAX_TILE_SIZE = 16 * 1024 * 1024

        private fun key(x: Int, y: Int): Long = (x.toLong() shl 32) or (y.toLong() and 0xFFFFFFFFL)

        /**
         * @throws IOException wenn die Datei keine gültige Karte ist
         */
        fun open(path: File): RoadMapFile {
            val file = RandomAccessFile(path, "r")
            try {
                val header = ByteArray(HEADER_SIZE)
                file.readFully(header)
                // Magic: "CBRM", Versionsziffer, drei Nullbytes
                val version = header[4] - '0'.code.toByte()
                if (!header.copyOfRange(0, 4).contentEquals(MAGIC_PREFIX) || version !in SUPPORTED_VERSIONS
                    || header[5] != 0.toByte() || header[6] != 0.toByte() || header[7] != 0.toByte()
                ) {
                    throw IOException("keine Karte im Format CBRM")
                }
                val headerBuffer = ByteBuffer.wrap(header).order(ByteOrder.LITTLE_ENDIAN)
                val zoom = headerBuffer.get(8).toInt()
                val count = headerBuffer.getInt(12)
                if (zoom !in 1..20 || count < 0 || count > MAX_TILES) throw IOException("ungültiger Kartenkopf")

                val fileLength = file.length()
                val dataStart = HEADER_SIZE + count.toLong() * INDEX_ENTRY_SIZE
                if (dataStart > fileLength) throw IOException("Index abgeschnitten")
                val indexBytes = ByteArray(count * INDEX_ENTRY_SIZE)
                file.readFully(indexBytes)
                val index = ByteBuffer.wrap(indexBytes).order(ByteOrder.LITTLE_ENDIAN)

                val keys = LongArray(count)
                val offsets = LongArray(count)
                val lengths = IntArray(count)
                for (iFor1 in 0 until count) {
                    val x = index.getInt()
                    val y = index.getInt()
                    val offset = index.getLong()
                    val length = index.getInt()
                    if (x < 0 || y < 0 || length <= 0 || length > MAX_COMPRESSED_TILE
                        || offset < dataStart || offset > fileLength - length
                    ) {
                        throw IOException("ungültiger Indexeintrag $iFor1")
                    }
                    keys[iFor1] = key(x, y)
                    offsets[iFor1] = offset
                    lengths[iFor1] = length
                    // Die binäre Suche setzt die Sortierung voraus
                    if (iFor1 > 0 && keys[iFor1] <= keys[iFor1 - 1]) throw IOException("Index nicht sortiert")
                }
                return RoadMapFile(file, version, zoom, keys, offsets, lengths)
            } catch (error: IOException) {
                file.close()
                throw error
            }
        }

        private fun inflate(compressed: ByteArray): ByteArray {
            val inflater = Inflater()
            try {
                inflater.setInput(compressed)
                var output = ByteArray(maxOf(compressed.size * 4, 1024))
                var size = 0
                while (!inflater.finished()) {
                    if (size == output.size) {
                        if (output.size >= MAX_TILE_SIZE) throw IOException("Kachel zu groß")
                        output = output.copyOf(minOf(output.size * 2, MAX_TILE_SIZE))
                    }
                    val read = inflater.inflate(output, size, output.size - size)
                    if (read == 0 && (inflater.needsInput() || inflater.needsDictionary())) throw IOException("Kachel abgeschnitten")
                    size += read
                }
                return output.copyOf(size)
            } catch (error: DataFormatException) {
                throw IOException("Kachel beschädigt", error)
            } finally {
                inflater.end()
            }
        }
    }
}
