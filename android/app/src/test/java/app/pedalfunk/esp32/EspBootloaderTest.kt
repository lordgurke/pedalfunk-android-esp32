// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.firmware.RomCommand
import app.pedalfunk.esp32.firmware.FLASH_BLOCK_SIZE
import app.pedalfunk.esp32.firmware.downloadModeSequence
import app.pedalfunk.esp32.firmware.flashBeginCommand
import app.pedalfunk.esp32.firmware.flashChecksum
import app.pedalfunk.esp32.firmware.flashDataCommand
import app.pedalfunk.esp32.firmware.flashEndCommand
import app.pedalfunk.esp32.firmware.flashMd5Command
import app.pedalfunk.esp32.firmware.RomResponse
import app.pedalfunk.esp32.firmware.Slip
import app.pedalfunk.esp32.firmware.SlipReader
import app.pedalfunk.esp32.firmware.romCommand
import app.pedalfunk.esp32.firmware.syncCommand
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class EspBootloaderTest {
    @Test
    fun `SLIP ersetzt Begrenzer und Fluchtzeichen`() {
        val encoded = Slip.encode(byteArrayOf(0x01, 0xC0.toByte(), 0xDB.toByte(), 0x02))
        assertArrayEquals(
            byteArrayOf(0xC0.toByte(), 0x01, 0xDB.toByte(), 0xDC.toByte(), 0xDB.toByte(), 0xDD.toByte(), 0x02, 0xC0.toByte()),
            encoded,
        )
    }

    @Test
    fun `was kodiert wurde kommt wieder heraus`() {
        val payload = byteArrayOf(0x00, 0x08, 0x24, 0x00, 0xC0.toByte(), 0xDB.toByte(), 0x55, 0x7F)
        val encoded = Slip.encode(payload)
        assertArrayEquals(payload, Slip.decode(encoded.copyOfRange(1, encoded.size - 1)))
    }

    @Test
    fun `der Leser ueberspringt Text vor dem ersten Rahmen`() {
        // So sieht es auf der Leitung aus: Bootmeldung des ROM, dann der Rahmen
        val noise = "waiting for download\r\n".toByteArray()
        val frame = Slip.encode(byteArrayOf(0x01, 0x08, 0x02, 0x00))
        val stream = noise + frame
        val frames = SlipReader().feed(stream, stream.size)
        assertEquals(1, frames.size)
        assertArrayEquals(byteArrayOf(0x01, 0x08, 0x02, 0x00), frames[0])
    }

    @Test
    fun `der Leser setzt Rahmen aus mehreren Stuecken zusammen`() {
        val frame = Slip.encode(byteArrayOf(0x01, 0x08, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00))
        val reader = SlipReader()
        val half = frame.size / 2
        assertTrue(reader.feed(frame.copyOfRange(0, half), half).isEmpty())
        val rest = frame.copyOfRange(half, frame.size)
        assertEquals(1, reader.feed(rest, rest.size).size)
    }

    @Test
    fun `SYNC hat die Form die der ROM erwartet`() {
        val command = syncCommand()
        val payload = Slip.decode(command.copyOfRange(1, command.size - 1))
        // Richtung 0, Kommando 0x08, Länge 36, Prüfsumme 0
        assertEquals(0, payload[0].toInt())
        assertEquals(RomCommand.SYNC, payload[1].toInt())
        assertEquals(36, payload[2].toInt() or (payload[3].toInt() shl 8))
        assertEquals(0, payload.copyOfRange(4, 8).sum())
        assertArrayEquals(byteArrayOf(0x07, 0x07, 0x12, 0x20), payload.copyOfRange(8, 12))
        assertTrue(payload.copyOfRange(12, payload.size).all { it == 0x55.toByte() })
    }

    @Test
    fun `Laenge und Pruefsumme stehen little-endian im Kopf`() {
        val command = romCommand(RomCommand.READ_REG, ByteArray(300) { 0x11 }, checksum = 0x01020304)
        val payload = Slip.decode(command.copyOfRange(1, command.size - 1))
        assertEquals(300, (payload[2].toInt() and 0xFF) or ((payload[3].toInt() and 0xFF) shl 8))
        assertArrayEquals(byteArrayOf(0x04, 0x03, 0x02, 0x01), payload.copyOfRange(4, 8))
    }

    private fun payloadOf(command: ByteArray): ByteArray = Slip.decode(command.copyOfRange(1, command.size - 1))

    private fun word(payload: ByteArray, index: Int): Int =
        (0 until 4).sumOf { (payload[index + it].toInt() and 0xFF) shl (8 * it) }

    @Test
    fun `FLASH_BEGIN nennt Groesse, Blockzahl, Blockgroesse und Adresse`() {
        // 2049 Byte sind drei Blöcke zu 1 KiB, der letzte angebrochen
        val payload = payloadOf(flashBeginCommand(2049, 0x10000))
        assertEquals(RomCommand.FLASH_BEGIN, payload[1].toInt())
        assertEquals(2049, word(payload, 8))
        assertEquals(3, word(payload, 12))
        assertEquals(FLASH_BLOCK_SIZE, word(payload, 16))
        assertEquals(0x10000, word(payload, 20))
    }

    @Test
    fun `FLASH_BEGIN gibt es mit und ohne das Wort fuer die Verschluesselung`() {
        // Die ROMs ab ESP32-S2 erwarten fünf Wörter, ältere vier – beides muss baubar sein
        val withWord = payloadOf(flashBeginCommand(1024, 0x10000, encryptionWord = true))
        assertEquals(20, withWord.size - 8)
        assertEquals(0, word(withWord, 24))
        val without = payloadOf(flashBeginCommand(1024, 0x10000, encryptionWord = false))
        assertEquals(16, without.size - 8)
    }

    @Test
    fun `FLASH_DATA traegt Laenge, Zaehler und Pruefsumme`() {
        val block = ByteArray(FLASH_BLOCK_SIZE) { (it and 0xFF).toByte() }
        val command = flashDataCommand(block, sequence = 7)
        val payload = payloadOf(command)
        assertEquals(RomCommand.FLASH_DATA, payload[1].toInt())
        // Die Prüfsumme steht im Kopf, nicht in den Daten
        assertEquals(flashChecksum(block), word(payload, 4))
        assertEquals(FLASH_BLOCK_SIZE, word(payload, 8))
        assertEquals(7, word(payload, 12))
        assertArrayEquals(block, payload.copyOfRange(24, payload.size))
    }

    @Test
    fun `die Pruefsumme ist ein XOR mit festem Startwert`() {
        assertEquals(0xEF, flashChecksum(ByteArray(0)))
        assertEquals(0xEF, flashChecksum(ByteArray(16)))
        assertEquals(0xEF xor 0x01 xor 0x02, flashChecksum(byteArrayOf(0x01, 0x02)))
        // Jedes Byte zählt einzeln, auch jenseits von 0x7F
        assertEquals(0xEF xor 0xFF, flashChecksum(byteArrayOf(0xFF.toByte())))
    }

    @Test
    fun `FLASH_END entscheidet ueber den Neustart`() {
        assertEquals(0, word(payloadOf(flashEndCommand(reboot = true)), 8))
        assertEquals(1, word(payloadOf(flashEndCommand(reboot = false)), 8))
    }

    @Test
    fun `MD5 fragt einen Bereich ab`() {
        val payload = payloadOf(flashMd5Command(0x10000, 1024))
        assertEquals(RomCommand.SPI_FLASH_MD5, payload[1].toInt())
        assertEquals(0x10000, word(payload, 8))
        assertEquals(1024, word(payload, 12))
    }

    @Test
    fun `vier Statusbytes lassen die Nutzdaten unberuehrt`() {
        // So antwortet der ROM auf MD5: Prüfsumme als Text, dahinter der Status
        val digest = "d41d8cd98f00b204e9800998ecf8427e"
        val frame = byteArrayOf(0x01, RomCommand.SPI_FLASH_MD5.toByte(), 0x24, 0x00, 0x00, 0x00, 0x00, 0x00) +
            digest.toByteArray() + byteArrayOf(0x00, 0x00, 0x00, 0x00)
        val response = RomResponse.parse(frame, statusLength = 4)!!
        assertTrue(response.isOk)
        assertEquals(digest, response.text)
    }

    @Test
    fun `ohne bekannte Statuslaenge zaehlt alles als Nutzdaten`() {
        // So wird die Zahl der Statusbytes ermittelt: Die SYNC-Antwort besteht nur aus ihnen
        val vier = byteArrayOf(0x01, 0x08, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00)
        val response = RomResponse.parse(vier, statusLength = 0)!!
        assertEquals(4, response.payload.size)
        assertTrue(response.isOk)

        val zwei = byteArrayOf(0x01, 0x08, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00)
        assertEquals(2, RomResponse.parse(zwei, statusLength = 0)!!.payload.size)
    }

    @Test
    fun `eine Antwort wird gelesen`() {
        val response = RomResponse.parse(byteArrayOf(0x01, 0x08, 0x02, 0x00, 0x34, 0x12, 0x00, 0x00, 0x00, 0x00))
        assertEquals(RomCommand.SYNC, response!!.command)
        assertEquals(0x1234, response.value)
        assertTrue(response.isOk)
    }

    @Test
    fun `ein Fehlerstatus wird erkannt`() {
        val response = RomResponse.parse(byteArrayOf(0x01, 0x0A, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x05))
        assertEquals(RomCommand.READ_REG, response!!.command)
        assertTrue(!response.isOk)
        assertEquals(5, response.error)
    }

    @Test
    fun `die Reset-Folge setzt bei gezogenem Boot-Pin zurueck`() {
        // Bit 0 = DTR (GPIO0), Bit 1 = RTS (EN). Ohne den Zustand mit beiden Leitungen startet der
        // Chip nach dem Reset die Firmware, statt in den Download-Modus zu gehen.
        assertEquals(listOf(0x00, 0x01, 0x03, 0x02, 0x00), downloadModeSequence)
        assertEquals(0x00, downloadModeSequence.first())
        assertEquals(0x00, downloadModeSequence.last())
    }

    @Test
    fun `eigene Kommandos und Bruchstuecke sind keine Antwort`() {
        // Richtung 0 ist eine Anfrage, keine Antwort – das eigene Echo zählt nicht
        assertNull(RomResponse.parse(byteArrayOf(0x00, 0x08, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00)))
        assertNull(RomResponse.parse(byteArrayOf(0x01, 0x08, 0x02)))
        // Kopf verspricht vier Byte Daten, es kommen zwei
        assertNull(RomResponse.parse(byteArrayOf(0x01, 0x08, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00)))
    }
}
