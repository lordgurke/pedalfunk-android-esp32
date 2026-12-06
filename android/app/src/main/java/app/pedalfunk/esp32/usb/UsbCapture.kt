// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.usb

import android.content.Context
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.withContext
import java.io.BufferedInputStream
import java.io.BufferedOutputStream
import java.io.Closeable
import java.io.EOFException
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.time.LocalDateTime
import java.time.format.DateTimeFormatter
import java.util.zip.CRC32
import kotlin.math.roundToInt

/**
 * Mitschnitt des USB-Stroms (docs/esp32.md): Kennung "PFUSB001", dann Blöcke aus Zeit (u64 LE, µs seit
 * Beginn), Länge (u32 LE) und den Bytes, so wie sie vom USB kamen.
 *
 * Dazwischen streut der Schreiber eigene Datensätze vom Typ 0x11 ein: die Position des Smartphones. Damit ist
 * ein Mitschnitt für sich auswertbar (its-record-report) und beim Abspielen nachfahrbar. Typ 0x10 bleibt
 * einem GNSS am ESP vorbehalten, bleibt also unterscheidbar.
 */
object UsbCaptureFormat {
    val MAGIC = "PFUSB001".toByteArray(Charsets.US_ASCII)
    const val CHUNK_HEADER_SIZE = 12
    // Größer liefert das USB nie am Stück – alles darüber ist eine kaputte Datei
    const val MAX_CHUNK_SIZE = 1 shl 20
    const val FILE_SUFFIX = ".pfusb"
    const val TYPE_POSITION = 0x11
    // Fassung 3: 34 Byte Pflichtteil plus Drehrate (i16), Flags (u8) und Längsbeschleunigung (i16)
    const val POSITION_SIZE = 39
    const val ALTITUDE_UNKNOWN = Int.MIN_VALUE
    const val UINT16_UNKNOWN = 0xFFFF
    const val HEADING_MAXIMUM = 35999
    const val YAW_RATE_UNKNOWN = Short.MIN_VALUE.toInt()
    const val ACCELERATION_UNKNOWN = Short.MIN_VALUE.toInt()
    const val FLAG_HEADING_TRUSTED = 0x01
}

/**
 * Baut den Datensatz 0x11: Typ, Nutzlast und CRC-32, COBS-kodiert und mit 0x00 abgeschlossen.
 * Gegenstück: UsbPositionRecord in src/core/usb_stream.
 *
 * @param writerTimeMicros Gültigkeitszeitpunkt auf der Uhr des Schreibers, gleiche Basis wie die Blockzeiten
 * @param clockTimeMs Uhrzeit zum Gültigkeitszeitpunkt (ms seit 1970), 0 = keine
 */
object UsbPositionRecord {
    fun encode(
        writerTimeMicros: Long,
        latitudeDeg: Double,
        longitudeDeg: Double,
        altitudeMeters: Double? = null,
        speedMps: Double? = null,
        headingDeg: Double? = null,
        accuracyMeters: Double? = null,
        clockTimeMs: Long = 0,
        yawRateDegPerSec: Double? = null,
        headingTrusted: Boolean = false,
        accelerationMps2: Double? = null,
    ): ByteArray {
        val payload = ByteBuffer.allocate(UsbCaptureFormat.POSITION_SIZE).order(ByteOrder.LITTLE_ENDIAN)
            .putLong(writerTimeMicros)
            .putInt((latitudeDeg * 1e7).roundToInt())
            .putInt((longitudeDeg * 1e7).roundToInt())
            .putInt(altitudeMeters?.let { (it * 100).roundToInt() } ?: UsbCaptureFormat.ALTITUDE_UNKNOWN)
            .putShort(scaledUint16(speedMps).toShort())
            .putShort(encodedHeading(headingDeg).toShort())
            .putShort(scaledUint16(accuracyMeters).toShort())
            .putLong(clockTimeMs)
            .putShort(encodedYawRate(yawRateDegPerSec).toShort())
            .put(if (headingTrusted) UsbCaptureFormat.FLAG_HEADING_TRUSTED.toByte() else 0)
            .putShort(encodedAcceleration(accelerationMps2).toShort())
        return UsbRecords.encode(UsbCaptureFormat.TYPE_POSITION, payload.array())
    }

    private fun encodedYawRate(yawRateDegPerSec: Double?): Int {
        if (yawRateDegPerSec == null || !yawRateDegPerSec.isFinite()) return UsbCaptureFormat.YAW_RATE_UNKNOWN
        return (yawRateDegPerSec * 100).roundToInt()
            .coerceIn(UsbCaptureFormat.YAW_RATE_UNKNOWN + 1, Short.MAX_VALUE.toInt())
    }

    private fun encodedAcceleration(accelerationMps2: Double?): Int {
        if (accelerationMps2 == null || !accelerationMps2.isFinite()) return UsbCaptureFormat.ACCELERATION_UNKNOWN
        return (accelerationMps2 * 100).roundToInt()
            .coerceIn(UsbCaptureFormat.ACCELERATION_UNKNOWN + 1, Short.MAX_VALUE.toInt())
    }

    private fun scaledUint16(value: Double?): Int {
        if (value == null || !value.isFinite() || value < 0.0) return UsbCaptureFormat.UINT16_UNKNOWN
        val scaled = (value * 100).roundToInt()
        return if (scaled >= UsbCaptureFormat.UINT16_UNKNOWN) UsbCaptureFormat.UINT16_UNKNOWN - 1 else scaled
    }

    /**
     * Kurs im Kreis halten, damit 359,999 Grad nicht auf die "unbekannt"-Marke läuft
     */
    private fun encodedHeading(headingDeg: Double?): Int {
        if (headingDeg == null || !headingDeg.isFinite()) return UsbCaptureFormat.UINT16_UNKNOWN
        val wrapped = ((headingDeg % 360.0) + 360.0) % 360.0
        return (wrapped * 100).roundToInt() % (UsbCaptureFormat.HEADING_MAXIMUM + 1)
    }
}

/**
 * Datensätze für die Leitung: COBS(Typ | Nutzlast | CRC-32) und 0x00 (docs/esp32.md)
 */
object UsbRecords {
    fun encode(type: Int, payload: ByteArray): ByteArray {
        val content = ByteArray(1 + payload.size + 4)
        content[0] = type.toByte()
        payload.copyInto(content, 1)
        val crc = CRC32().apply { update(content, 0, 1 + payload.size) }.value
        for (iFor1 in 0 until 4) {
            content[1 + payload.size + iFor1] = (crc shr (8 * iFor1)).toByte()
        }
        return cobsEncode(content) + 0
    }

    /**
     * COBS ohne abschließendes 0x00. Endet die Eingabe mit einem vollen Block, folgt kein Codebyte.
     */
    fun cobsEncode(data: ByteArray): ByteArray {
        val encoded = ArrayList<Byte>(data.size + data.size / 254 + 1)
        encoded.add(0)
        var codeIndex = 0
        var code = 1
        for (index in data.indices) {
            val byte = data[index]
            if (byte != 0.toByte()) {
                encoded.add(byte)
                ++code
            }
            if (byte == 0.toByte() || code == 0xFF) {
                encoded[codeIndex] = code.toByte()
                code = 1
                if (byte == 0.toByte() || index + 1 < data.size) {
                    codeIndex = encoded.size
                    encoded.add(0)
                } else {
                    return encoded.toByteArray()
                }
            }
        }
        encoded[codeIndex] = code.toByte()
        return encoded.toByteArray()
    }
}

/**
 * Hier liegen die Mitschnitte der App; über "Teilen" dürfen sie hinaus (res/xml/ride_paths.xml)
 */
object UsbCaptures {
    fun directory(context: Context) = File(context.filesDir, "usb")
}

class CaptureChunk(val timeMicros: Long, val bytes: ByteArray)

class UsbCaptureWriter(output: OutputStream, private val nanoTime: () -> Long = System::nanoTime) : Closeable {
    private val output = BufferedOutputStream(output)
    private val start = nanoTime()
    var bytesWritten = 0L
        private set

    init {
        this.output.write(UsbCaptureFormat.MAGIC)
        bytesWritten = UsbCaptureFormat.MAGIC.size.toLong()
    }

    /**
     * µs seit Beginn des Mitschnitts – die Zeitbasis der Blöcke und der Positionsdatensätze
     */
    fun elapsedMicros(): Long = (nanoTime() - start) / 1_000

    fun write(bytes: ByteArray, length: Int) {
        val header = ByteBuffer.allocate(UsbCaptureFormat.CHUNK_HEADER_SIZE).order(ByteOrder.LITTLE_ENDIAN)
            .putLong(elapsedMicros())
            .putInt(length)
        output.write(header.array())
        output.write(bytes, 0, length)
        bytesWritten += UsbCaptureFormat.CHUNK_HEADER_SIZE + length
    }

    override fun close() = output.close()
}

class UsbCaptureReader(input: InputStream) : Closeable {
    private val input = BufferedInputStream(input)

    init {
        val magic = readExactly(UsbCaptureFormat.MAGIC.size) ?: throw IOException("Leere Datei")
        if (!magic.contentEquals(UsbCaptureFormat.MAGIC)) throw IOException("Kein USB-Mitschnitt")
    }

    /**
     * @return null am Ende der Datei
     * @throws IOException bei kaputter Datei
     */
    fun next(): CaptureChunk? {
        val header = readExactly(UsbCaptureFormat.CHUNK_HEADER_SIZE) ?: return null
        val buffer = ByteBuffer.wrap(header).order(ByteOrder.LITTLE_ENDIAN)
        val timeMicros = buffer.getLong()
        val length = buffer.getInt()
        if (timeMicros < 0 || length !in 0..UsbCaptureFormat.MAX_CHUNK_SIZE) throw IOException("Kaputter Block")
        val bytes = readExactly(length) ?: throw EOFException("Block abgeschnitten")
        return CaptureChunk(timeMicros, bytes)
    }

    private fun readExactly(length: Int): ByteArray? {
        val bytes = ByteArray(length)
        var offset = 0
        while (offset < length) {
            val read = input.read(bytes, offset, length - offset)
            if (read < 0) {
                if (offset == 0) return null
                throw EOFException("Datei abgeschnitten")
            }
            offset += read
        }
        return bytes
    }

    override fun close() = input.close()
}

/**
 * Schneidet mit, solange enabled() gilt – je Einschalten eine neue Datei im Verzeichnis
 */
class UsbCaptureSession(private val directory: File, private val enabled: () -> Boolean) : Closeable {
    private var writer: UsbCaptureWriter? = null

    fun write(bytes: ByteArray, length: Int) {
        if (!enabled()) {
            close()
            return
        }
        val current = writer ?: open()
        try {
            current.write(bytes, length)
        } catch (error: IOException) {
            // Speicher voll o.ä.: der Empfang geht vor
            close()
        }
    }

    /**
     * Schreibt die eigene Position in den laufenden Mitschnitt (Typ 0x11). Beginnt keine neue Datei:
     * Ohne Rahmen vom ESP wäre ein Mitschnitt nur aus Positionen nichts wert.
     *
     * @param ageMs wie alt die Position ist – der Datensatz trägt ihren Gültigkeitszeitpunkt
     */
    fun writePosition(
        latitudeDeg: Double,
        longitudeDeg: Double,
        speedMps: Double?,
        headingDeg: Double?,
        accuracyMeters: Double?,
        ageMs: Long,
        clockTimeMs: Long,
        yawRateDegPerSec: Double? = null,
        headingTrusted: Boolean = false,
        accelerationMps2: Double? = null,
    ) {
        if (!enabled()) {
            close()
            return
        }
        val current = writer ?: return
        val validAtMicros = (current.elapsedMicros() - ageMs * 1_000).coerceAtLeast(0)
        val record = UsbPositionRecord.encode(validAtMicros, latitudeDeg, longitudeDeg, null, speedMps, headingDeg,
                                              accuracyMeters, clockTimeMs, yawRateDegPerSec, headingTrusted,
                                              accelerationMps2)
        try {
            current.write(record, record.size)
        } catch (error: IOException) {
            close()
        }
    }

    private fun open(): UsbCaptureWriter {
        directory.mkdirs()
        val name = "esp-" + LocalDateTime.now().format(DateTimeFormatter.ofPattern("yyyyMMdd-HHmmss")) + UsbCaptureFormat.FILE_SUFFIX
        return UsbCaptureWriter(FileOutputStream(File(directory, name))).also { writer = it }
    }

    override fun close() {
        writer?.let { runCatching { it.close() } }
        writer = null
    }
}

/**
 * Spielt einen Mitschnitt im ursprünglichen Takt ab, je open() einmal von vorn
 */
class CaptureReplay(private val file: File) : UsbByteSource {
    override suspend fun open(onPermissionPending: () -> Unit): UsbStream = object : UsbStream {
        override suspend fun readAll(onBytes: (ByteArray, Int) -> Unit) = withContext(Dispatchers.IO) {
            UsbCaptureReader(FileInputStream(file)).use { reader ->
                val startNanos = System.nanoTime()
                while (currentCoroutineContext().isActive) {
                    val chunk = reader.next() ?: break
                    val waitMs = chunk.timeMicros / 1_000 - (System.nanoTime() - startNanos) / 1_000_000
                    if (waitMs > 0) delay(waitMs)
                    onBytes(chunk.bytes, chunk.bytes.size)
                }
            }
        }

        override fun close() = Unit
    }
}
