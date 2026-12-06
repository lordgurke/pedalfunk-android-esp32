// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.firmware

/*
 * ROM-Bootloader des ESP32-C5 über USB-Serial/JTAG (docs/esp32.md, Abschnitt "Firmware aus der App").
 * Eigene Umsetzung des dokumentierten Protokolls, kein Code von esptool: Der dortige Stub-Loader
 * steht unter GPL-2.0 und passt nicht zu Apache-2.0. Ohne Stub bleibt nur das ROM-Protokoll –
 * langsamer, aber vollständig für das, was wir brauchen.
 *
 * Rahmen auf der Leitung: SLIP(Richtung | Kommando | Länge | Prüfsumme | Daten)
 */

object Slip {
    const val DELIMITER: Byte = 0xC0.toByte()
    private const val ESCAPE: Byte = 0xDB.toByte()
    private const val ESCAPED_DELIMITER: Byte = 0xDC.toByte()
    private const val ESCAPED_ESCAPE: Byte = 0xDD.toByte()

    /**
     * Ein Rahmen mit Begrenzern an beiden Enden
     */
    fun encode(payload: ByteArray): ByteArray {
        val output = ArrayList<Byte>(payload.size + 8)
        output.add(DELIMITER)
        for (byte in payload) {
            when (byte) {
                DELIMITER -> { output.add(ESCAPE); output.add(ESCAPED_DELIMITER) }
                ESCAPE -> { output.add(ESCAPE); output.add(ESCAPED_ESCAPE) }
                else -> output.add(byte)
            }
        }
        output.add(DELIMITER)
        return output.toByteArray()
    }

    /**
     * Löst die Ersetzungen eines Rahmeninhalts (ohne Begrenzer) auf
     */
    fun decode(frame: ByteArray): ByteArray {
        val output = ArrayList<Byte>(frame.size)
        var iFor1 = 0
        while (iFor1 < frame.size) {
            val byte = frame[iFor1]
            if (byte == ESCAPE && iFor1 + 1 < frame.size) {
                ++iFor1
                output.add(if (frame[iFor1] == ESCAPED_DELIMITER) DELIMITER else ESCAPE)
            } else {
                output.add(byte)
            }
            ++iFor1
        }
        return output.toByteArray()
    }
}

/**
 * Sammelt Bytes und gibt vollständige Rahmen heraus. Was vor dem ersten Begrenzer kommt, wird
 * verworfen – auf derselben Buchse erscheinen auch die Textmeldungen des ROM.
 */
class SlipReader {
    private val buffer = ArrayList<Byte>()
    private var inFrame = false

    fun feed(bytes: ByteArray, length: Int): List<ByteArray> {
        val frames = ArrayList<ByteArray>()
        for (iFor1 in 0 until length) {
            val byte = bytes[iFor1]
            if (byte == Slip.DELIMITER) {
                if (inFrame && buffer.isNotEmpty()) {
                    frames.add(Slip.decode(buffer.toByteArray()))
                }
                buffer.clear()
                inFrame = true
                continue
            }
            if (inFrame) {
                buffer.add(byte)
            }
        }
        return frames
    }
}

/**
 * Kommandos des ROM-Bootloaders, soweit gebraucht
 */
object RomCommand {
    const val FLASH_BEGIN = 0x02
    const val FLASH_DATA = 0x03
    const val FLASH_END = 0x04
    const val SYNC = 0x08
    const val READ_REG = 0x0A
    const val SPI_FLASH_MD5 = 0x13
    const val SPI_ATTACH = 0x0D
}

/**
 * Fehlercodes des ROM, soweit sie beim Flashen vorkommen – sonst steht in der Meldung nur eine Zahl
 */
fun romErrorText(status: Int, error: Int): String {
    val meaning = when (error) {
        0x05 -> "Nachricht ungültig"
        0x06 -> "Nachricht nicht ausführbar"
        0x07 -> "Prüfsumme falsch"
        0x08 -> "Schreibfehler im Flash"
        0x09 -> "Lesefehler im Flash"
        0x0A -> "Leselänge falsch"
        0x0B -> "Fehler beim Entpacken"
        else -> "unbekannt"
    }
    return "Status $status, Fehler ${"0x%02X".format(error)} ($meaning)"
}

/*
 * Ohne Stub schreibt der ROM in Blöcken von 1 KiB – der Stub von esptool könnte 16 KiB, ist aber
 * GPL und bleibt deshalb draußen.
 */
const val FLASH_BLOCK_SIZE = 0x400

/**
 * Prüfsumme der Flash-Daten: XOR über alle Bytes, mit dem festen Startwert des ROM
 */
fun flashChecksum(data: ByteArray): Int {
    var checksum = 0xEF
    for (byte in data) {
        checksum = checksum xor (byte.toInt() and 0xFF)
    }
    return checksum
}

private fun words(vararg values: Int): ByteArray {
    val data = ByteArray(4 * values.size)
    for ((index, value) in values.withIndex()) {
        for (iFor1 in 0 until 4) {
            data[4 * index + iFor1] = ((value shr (8 * iFor1)) and 0xFF).toByte()
        }
    }
    return data
}

/**
 * Kündigt an, was an eine Adresse geschrieben wird; der ROM löscht dabei den Bereich.
 *
 * @param encryptionWord true: mit dem fünften Wort, das die ROMs ab ESP32-S2 erwarten (0 =
 *     unverschlüsselt). Ältere ROMs weisen den Aufruf damit ab, deshalb ist beides baubar.
 */
fun flashBeginCommand(
    size: Int,
    offset: Int,
    blockSize: Int = FLASH_BLOCK_SIZE,
    encryptionWord: Boolean = true,
): ByteArray {
    val blocks = (size + blockSize - 1) / blockSize
    val parameters = if (encryptionWord) {
        words(size, blocks, blockSize, offset, 0)
    } else {
        words(size, blocks, blockSize, offset)
    }
    return romCommand(RomCommand.FLASH_BEGIN, parameters)
}

/**
 * Meldet dem ROM den SPI-Flash an; esptool tut das vor jedem Schreiben ohne Stub
 */
fun spiAttachCommand(): ByteArray = romCommand(RomCommand.SPI_ATTACH, words(0, 0))

/**
 * Ein Block Nutzdaten; die Zählung beginnt je Adresse bei 0
 */
fun flashDataCommand(block: ByteArray, sequence: Int): ByteArray =
    romCommand(RomCommand.FLASH_DATA, words(block.size, sequence, 0, 0) + block, flashChecksum(block))

/**
 * Schließt eine Adresse ab
 *
 * @param reboot true: Der ROM startet den Chip neu, statt im Bootloader zu bleiben
 */
fun flashEndCommand(reboot: Boolean): ByteArray =
    romCommand(RomCommand.FLASH_END, words(if (reboot) 0 else 1))

/**
 * Lässt den ROM die MD5 des geschriebenen Bereichs bilden
 */
fun flashMd5Command(offset: Int, size: Int): ByteArray =
    romCommand(RomCommand.SPI_FLASH_MD5, words(offset, size, 0, 0))

/**
 * Antwort des ROM-Bootloaders
 *
 * @param value bei READ_REG der gelesene Wert, sonst 0
 * @param status 0 = in Ordnung; sonst steckt in [error] der Grund
 * @param payload Nutzdaten ohne die Statusbytes am Ende (bei SPI_FLASH_MD5 die Prüfsumme als Text)
 */
class RomResponse(
    val command: Int,
    val value: Int,
    val status: Int,
    val error: Int,
    val payload: ByteArray,
) {
    val isOk: Boolean get() = status == 0

    /**
     * Nutzdaten als Text – der ROM liefert die MD5 als Hex-Zeichen
     */
    val text: String? get() = payload.takeIf { it.isNotEmpty() }?.decodeToString()

    override fun toString(): String = "RomResponse(command=$command, status=$status, error=$error)"

    companion object {
        // Richtung (1) | Kommando | Länge (u16) | Wert (u32), danach die Daten
        private const val HEADER_SIZE = 8
        private const val DIRECTION_RESPONSE = 0x01.toByte()

        /**
         * @param statusLength wie viele Statusbytes am Ende stehen – der ROM hängt je nach Chip
         *     zwei oder vier an; welche es sind, verrät die Länge der SYNC-Antwort. 0 heißt: noch
         *     unbekannt, dann gilt alles als Nutzdaten und der Status bleibt offen.
         * @return null, wenn der Rahmen keine Antwort des ROM ist
         */
        fun parse(frame: ByteArray, statusLength: Int = 2): RomResponse? {
            if (frame.size < HEADER_SIZE || frame[0] != DIRECTION_RESPONSE) {
                return null
            }
            val length = littleEndian(frame, 2, 2)
            val value = littleEndian(frame, 4, 4)
            val data = frame.copyOfRange(HEADER_SIZE, frame.size)
            val status = statusLength.coerceAtLeast(0)
            if (data.size < length || data.size < status) {
                return null
            }
            val payload = data.copyOfRange(0, data.size - status)
            // Der Status steht am Anfang der Statusbytes, die Nutzdaten davor
            return RomResponse(
                command = frame[1].toInt() and 0xFF,
                value = value,
                status = if (status >= 1) data[data.size - status].toInt() and 0xFF else 0,
                error = if (status >= 2) data[data.size - status + 1].toInt() and 0xFF else 0,
                payload = payload,
            )
        }

        private fun littleEndian(bytes: ByteArray, offset: Int, size: Int): Int {
            var value = 0
            for (iFor1 in size - 1 downTo 0) {
                value = (value shl 8) or (bytes[offset + iFor1].toInt() and 0xFF)
            }
            return value
        }
    }
}

/**
 * Baut einen Kommandorahmen, wie der ROM-Bootloader ihn erwartet
 *
 * @param checksum nur für die Flash-Daten von Belang, sonst 0
 */
fun romCommand(command: Int, data: ByteArray, checksum: Int = 0): ByteArray {
    val frame = ByteArray(8 + data.size)
    frame[0] = 0x00
    frame[1] = command.toByte()
    frame[2] = (data.size and 0xFF).toByte()
    frame[3] = ((data.size shr 8) and 0xFF).toByte()
    for (iFor1 in 0 until 4) {
        frame[4 + iFor1] = ((checksum shr (8 * iFor1)) and 0xFF).toByte()
    }
    data.copyInto(frame, 8)
    return Slip.encode(frame)
}

/**
 * SYNC: 0x07 0x07 0x12 0x20 und 32-mal 0x55 – so steht es im ROM
 */
fun syncCommand(): ByteArray =
    romCommand(RomCommand.SYNC, byteArrayOf(0x07, 0x07, 0x12, 0x20) + ByteArray(32) { 0x55 })

/**
 * Leitungszustände der Reset-Folge für USB-Serial/JTAG, als Bitmaske für SET_CONTROL_LINE_STATE
 * (Bit 0 = DTR, zieht GPIO0/Boot; Bit 1 = RTS, zieht EN/Reset).
 *
 * Die Folge von esptool, Zustand für Zustand: erst GPIO0 ziehen, dann bei gezogenem GPIO0
 * zurücksetzen (DTR und RTS zusammen), dann GPIO0 lösen, zuletzt den Reset. Der Zustand mit beiden
 * Leitungen ist der entscheidende – ohne ihn setzt der Chip zwar zurück, startet aber die Firmware.
 * Abkürzen lässt sich das nicht: Die USB-Serial/JTAG-Peripherie wertet die Übergänge aus.
 */
val downloadModeSequence: List<Int> = listOf(0x00, 0x01, 0x03, 0x02, 0x00)
