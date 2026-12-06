// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.protocol.hexToBytes
import app.pedalfunk.esp32.protocol.toHex
import app.pedalfunk.esp32.usb.UsbCaptureFormat
import app.pedalfunk.esp32.usb.UsbCaptureReader
import app.pedalfunk.esp32.usb.UsbCaptureSession
import app.pedalfunk.esp32.usb.UsbCaptureWriter
import app.pedalfunk.esp32.usb.UsbPositionRecord
import org.json.JSONObject
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.File
import java.io.IOException
import java.nio.ByteBuffer
import java.nio.ByteOrder

class UsbCaptureTest {
    @Test
    fun chunksSurviveRoundTripWithTheirTimes() {
        var now = 1_000_000_000L
        val output = ByteArrayOutputStream()
        UsbCaptureWriter(output) { now }.use { writer ->
            writer.write(byteArrayOf(0, 1, 2, 3), 3)
            now += 250_000_000L
            writer.write(ByteArray(5000) { it.toByte() }, 5000)
        }
        val file = output.toByteArray()
        assertArrayEquals(UsbCaptureFormat.MAGIC, file.copyOf(UsbCaptureFormat.MAGIC.size))

        UsbCaptureReader(ByteArrayInputStream(file)).use { reader ->
            val first = reader.next()!!
            assertEquals(0L, first.timeMicros)
            assertArrayEquals(byteArrayOf(0, 1, 2), first.bytes)
            val second = reader.next()!!
            assertEquals(250_000L, second.timeMicros)
            assertEquals(5000, second.bytes.size)
            assertNull(reader.next())
        }
    }

    @Test
    fun readsCaptureOfEspSim() {
        // Mit tools/esp-sim/usb_stream.py (CaptureWriter) erzeugt: zwei Blöcke, 1,5 s auseinander
        val file = "504655534230303100000000000000000300000000010260e316000000000004000000ffffffff".hexToBytes()
        UsbCaptureReader(ByteArrayInputStream(file)).use { reader ->
            assertEquals(0L, reader.next()!!.timeMicros)
            val second = reader.next()!!
            assertEquals(1_500_000L, second.timeMicros)
            assertArrayEquals(ByteArray(4) { 0xFF.toByte() }, second.bytes)
            assertNull(reader.next())
        }
    }

    @Test(expected = IOException::class)
    fun rejectsOtherFiles() {
        UsbCaptureReader(ByteArrayInputStream("PK\u0003\u0004 kein Mitschnitt".toByteArray()))
    }

    @Test(expected = IOException::class)
    fun rejectsTruncatedChunk() {
        val output = ByteArrayOutputStream()
        UsbCaptureWriter(output).use { it.write(ByteArray(100), 100) }
        val truncated = output.toByteArray().copyOf(UsbCaptureFormat.MAGIC.size + UsbCaptureFormat.CHUNK_HEADER_SIZE + 50)
        UsbCaptureReader(ByteArrayInputStream(truncated)).use { it.next() }
    }

    /**
     * Derselbe Datensatz, dieselben Bytes wie in C++ und esp-sim: src/tests/fixtures/usb-stream-vectors.json
     */
    @Test
    fun positionRecordsMatchSharedVectors() {
        val stream = javaClass.classLoader!!.getResourceAsStream("usb-stream-vectors.json")
        assertNotNull("Fixture usb-stream-vectors.json fehlt im Test-Classpath", stream)
        val positions = JSONObject(stream!!.bufferedReader().readText()).getJSONArray("positions")
        assertTrue("Keine Positionsvektoren", positions.length() > 0)
        for (index in 0 until positions.length()) {
            val vector = positions.getJSONObject(index)
            val encoded = UsbPositionRecord.encode(
                writerTimeMicros = vector.getLong("writerTimeMicros"),
                latitudeDeg = vector.getDouble("latitudeDeg"),
                longitudeDeg = vector.getDouble("longitudeDeg"),
                altitudeMeters = if (vector.has("altitudeMeters")) vector.getDouble("altitudeMeters") else null,
                speedMps = if (vector.has("speedMps")) vector.getDouble("speedMps") else null,
                // Der Vektor trägt den gerundeten Kurs, wie er beim Lesen herauskommt
                headingDeg = if (vector.has("headingDeg")) vector.getDouble("headingDeg") else null,
                accuracyMeters = if (vector.has("accuracyMeters")) vector.getDouble("accuracyMeters") else null,
                clockTimeMs = if (vector.has("clockTimeMs")) vector.getLong("clockTimeMs") else 0,
                yawRateDegPerSec = if (vector.has("yawRateDegPerSec")) vector.getDouble("yawRateDegPerSec") else null,
                headingTrusted = vector.optBoolean("headingTrusted", false),
                accelerationMps2 = if (vector.has("accelerationMps2")) vector.getDouble("accelerationMps2") else null,
            )
            assertEquals("Vektor $index", vector.getString("encoded"), encoded.toHex())
        }
    }

    /**
     * Die Position landet als eigener Block im Mitschnitt, mit ihrem Gültigkeitszeitpunkt
     */
    @Test
    fun sessionWritesPositionWithValidityTime() {
        val directory = File(System.getProperty("java.io.tmpdir"), "pfusb-test-${System.nanoTime()}")
        try {
            val session = UsbCaptureSession(directory) { true }
            // Ohne Rahmen vom ESP gibt es keine Datei – eine Position allein beginnt keinen Mitschnitt
            session.writePosition(51.0, 7.0, 5.0, 90.0, 4.0, 0, 1_700_000_000_000)
            assertNull(directory.listFiles()?.firstOrNull())

            session.write(byteArrayOf(0x00), 1)
            session.writePosition(51.2720970, 7.1943830, 4.25, 183.47, 6.5, 500, 1_792_858_266_345, -12.75, true)
            session.close()

            val file = directory.listFiles()!!.single()
            UsbCaptureReader(file.inputStream()).use { reader ->
                assertArrayEquals(byteArrayOf(0x00), reader.next()!!.bytes)
                val position = reader.next()!!
                assertEquals(UsbCaptureFormat.TYPE_POSITION, position.bytes[1].toInt())
                // COBS(Typ | 34 Byte Nutzlast | CRC) plus Trennzeichen
                assertTrue("Länge ${position.bytes.size}", position.bytes.size >= UsbCaptureFormat.POSITION_SIZE + 6)
                assertEquals(0, position.bytes.last().toInt())
                assertNull(reader.next())
            }
        } finally {
            directory.deleteRecursively()
        }
    }

    /**
     * Die Drehrate geht in die Vorausberechnung der eigenen Bahn ein und muss beide Vorzeichen tragen
     */
    @Test
    fun yawRateSurvivesBothSignsAndUnknown() {
        val left = decodePayload(UsbPositionRecord.encode(0, 51.0, 7.0, yawRateDegPerSec = 38.4))
        assertEquals(3840, ByteBuffer.wrap(left).order(ByteOrder.LITTLE_ENDIAN).getShort(34).toInt())
        val right = decodePayload(UsbPositionRecord.encode(0, 51.0, 7.0, yawRateDegPerSec = -12.75))
        assertEquals(-1275, ByteBuffer.wrap(right).order(ByteOrder.LITTLE_ENDIAN).getShort(34).toInt())
        val unknown = decodePayload(UsbPositionRecord.encode(0, 51.0, 7.0))
        assertEquals(UsbCaptureFormat.YAW_RATE_UNKNOWN,
                     ByteBuffer.wrap(unknown).order(ByteOrder.LITTLE_ENDIAN).getShort(34).toInt())
        // Flags: headingTrusted im letzten Byte
        assertEquals(0, unknown[36].toInt())
        val trusted = decodePayload(UsbPositionRecord.encode(0, 51.0, 7.0, headingTrusted = true))
        assertEquals(UsbCaptureFormat.FLAG_HEADING_TRUSTED, trusted[36].toInt())
    }

    /**
     * Bremsen und Anfahren gehören in den Mitschnitt; ohne Wert die "unbekannt"-Marke, Ausreißer begrenzt
     */
    @Test
    fun accelerationSurvivesBothSignsUnknownAndClamping() {
        fun accelerationOf(record: ByteArray) =
            ByteBuffer.wrap(decodePayload(record)).order(ByteOrder.LITTLE_ENDIAN).getShort(37).toInt()
        assertEquals(-237, accelerationOf(UsbPositionRecord.encode(0, 51.0, 7.0, accelerationMps2 = -2.37)))
        assertEquals(85, accelerationOf(UsbPositionRecord.encode(0, 51.0, 7.0, accelerationMps2 = 0.85)))
        assertEquals(UsbCaptureFormat.ACCELERATION_UNKNOWN, accelerationOf(UsbPositionRecord.encode(0, 51.0, 7.0)))
        assertEquals(UsbCaptureFormat.ACCELERATION_UNKNOWN + 1,
                     accelerationOf(UsbPositionRecord.encode(0, 51.0, 7.0, accelerationMps2 = -1000.0)))
    }

    /**
     * Der Kurs läuft im Kreis: 359,999 Grad darf nicht auf die "unbekannt"-Marke fallen
     */
    @Test
    fun headingWrapsInsteadOfBecomingUnknown() {
        val record = UsbPositionRecord.encode(0, 51.0, 7.0, headingDeg = 359.999)
        val payload = decodePayload(record)
        val heading = ByteBuffer.wrap(payload).order(ByteOrder.LITTLE_ENDIAN).getShort(22).toInt() and 0xFFFF
        assertEquals(0, heading)

        val unknown = decodePayload(UsbPositionRecord.encode(0, 51.0, 7.0, headingDeg = null))
        val unknownHeading = ByteBuffer.wrap(unknown).order(ByteOrder.LITTLE_ENDIAN).getShort(22).toInt() and 0xFFFF
        assertEquals(UsbCaptureFormat.UINT16_UNKNOWN, unknownHeading)
    }

    /**
     * COBS herausrechnen und die Nutzlast zurückgeben (ohne Typ und CRC)
     */
    private fun decodePayload(record: ByteArray): ByteArray {
        val decoded = ArrayList<Byte>()
        var index = 0
        val encoded = record.copyOf(record.size - 1)
        while (index < encoded.size) {
            val code = encoded[index].toInt() and 0xFF
            ++index
            for (offset in 1 until code) {
                decoded.add(encoded[index])
                ++index
            }
            if (code != 0xFF && index < encoded.size) decoded.add(0)
        }
        val bytes = decoded.toByteArray()
        return bytes.copyOfRange(1, bytes.size - 4)
    }
}
