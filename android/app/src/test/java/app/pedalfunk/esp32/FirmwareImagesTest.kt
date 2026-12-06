// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.firmware.FirmwareImages
import app.pedalfunk.esp32.firmware.ImageCheck
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class FirmwareImagesTest {
    /**
     * Kopf eines ESP-IDF-Images; die Chip-Kennung steht an Byte 12
     */
    private fun image(chipId: Int = 23, magic: Int = 0xE9): ByteArray {
        val bytes = ByteArray(32)
        bytes[0] = magic.toByte()
        bytes[12] = (chipId and 0xFF).toByte()
        bytes[13] = ((chipId shr 8) and 0xFF).toByte()
        return bytes
    }

    @Test
    fun `flash_args nennt Adressen und Dateien`() {
        val text = """
            --flash-mode dio --flash-freq 80m --flash-size 16MB
            0x2000 bootloader/bootloader.bin
            0x8000 partition_table/partition-table.bin
            0x10000 pedalfunk-esp32c5.bin
        """.trimIndent()
        assertEquals(
            listOf(0x2000 to "bootloader/bootloader.bin",
                   0x8000 to "partition_table/partition-table.bin",
                   0x10000 to "pedalfunk-esp32c5.bin"),
            FirmwareImages.parseFlashArguments(text),
        )
    }

    @Test
    fun `alles in einer Zeile geht auch`() {
        // So schreibt esptool die Argumente, wenn sie als eine Zeile kommen
        val text = "--flash-mode dio 0x2000 bootloader.bin 0x10000 app.bin"
        assertEquals(listOf(0x2000 to "bootloader.bin", 0x10000 to "app.bin"),
                     FirmwareImages.parseFlashArguments(text))
    }

    @Test
    fun `ein Image fuer den ESP32-C5 geht durch`() {
        assertEquals(ImageCheck.Ok, FirmwareImages.check(0x10000, image()))
    }

    @Test
    fun `ein Image fuer einen anderen Chip wird abgewiesen`() {
        val check = FirmwareImages.check(0x10000, image(chipId = 5))
        assertTrue(check is ImageCheck.Rejected)
        assertTrue((check as ImageCheck.Rejected).reason.contains("Chip 5"))
    }

    @Test
    fun `was kein Image ist faellt auf`() {
        // ELF statt Binärbild
        val elf = byteArrayOf(0x7F, 'E'.code.toByte(), 'L'.code.toByte(), 'F'.code.toByte()) + ByteArray(28)
        assertTrue(FirmwareImages.check(0x10000, elf) is ImageCheck.Rejected)
        assertTrue(FirmwareImages.check(0x10000, ByteArray(0)) is ImageCheck.Rejected)
        // Halber Download: Magic stimmt, der Kopf ist aber unvollständig
        assertTrue(FirmwareImages.check(0x10000, byteArrayOf(0xE9.toByte(), 0x05)) is ImageCheck.Rejected)
    }

    @Test
    fun `die Partitionstabelle hat ihr eigenes Magic`() {
        val table = byteArrayOf(0xAA.toByte(), 0x50, 0x01, 0x02) + ByteArray(28)
        assertEquals(ImageCheck.Ok, FirmwareImages.check(0x8000, table))
        // An der Stelle der Partitionstabelle ist ein App-Image falsch
        assertTrue(FirmwareImages.check(0x8000, image()) is ImageCheck.Rejected)
        // Und umgekehrt
        assertTrue(FirmwareImages.check(0x10000, table) is ImageCheck.Rejected)
    }

    @Test
    fun `zu grosse Dateien kommen nicht ins Flash`() {
        val huge = ByteArray(5 * 1024 * 1024).also { it[0] = 0xE9.toByte(); it[12] = 23 }
        assertTrue(FirmwareImages.check(0x10000, huge) is ImageCheck.Rejected)
    }
}
