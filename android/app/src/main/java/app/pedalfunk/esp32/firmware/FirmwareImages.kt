// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.firmware

import android.content.res.AssetManager
import java.io.IOException

/**
 * Ein Stück Firmware, das an eine feste Stelle im Flash gehört
 *
 * @param offset Adresse im Flash, wie sie in flash_args steht
 * @param name Dateiname, zugleich Pfad unter assets/firmware/
 */
data class FirmwareImage(val offset: Int, val name: String, val bytes: ByteArray) {
    // ByteArray in einer data class: Gleichheit muss über den Inhalt gehen
    override fun equals(other: Any?): Boolean =
        this === other || (other is FirmwareImage && offset == other.offset && name == other.name &&
            bytes.contentEquals(other.bytes))

    override fun hashCode(): Int = (offset * 31 + name.hashCode()) * 31 + bytes.contentHashCode()
}

/**
 * Was beim Prüfen eines Images herauskam – geprüft wird der Kopf, nicht der Inhalt. Das fängt eine
 * versehentlich falsche Datei ab (Build für einen anderen Chip, ELF statt Binärbild, halber
 * Download); wer bewusst etwas anderes flashen will, kann das weiterhin tun.
 */
sealed class ImageCheck {
    data object Ok : ImageCheck()
    data class Rejected(val reason: String) : ImageCheck()
}

object FirmwareImages {
    // Verzeichnis der mitgelieferten Firmware in den Assets
    const val ASSET_DIRECTORY = "firmware"

    // ESP-IDF-Image: Magic, danach im erweiterten Kopf die Chip-Kennung
    private const val IMAGE_MAGIC = 0xE9
    private const val CHIP_ID_OFFSET = 12
    private const val ESP32C5_CHIP_ID = 23
    // Partitionstabelle: jeder Eintrag beginnt mit diesem Magic
    private const val PARTITION_MAGIC = 0x50AA
    private const val PARTITION_TABLE_OFFSET = 0x8000
    // Größter Platz, den eine Firmware belegen darf (die App-Partition des 16-MB-Boards)
    private const val MAXIMUM_IMAGE_SIZE = 4 * 1024 * 1024

    /**
     * Liest die mitgelieferte Firmware: flash_args nennt die Adressen, dahinter liegen die Bilder.
     *
     * @throws IOException wenn etwas fehlt oder flash_args unlesbar ist
     */
    fun bundled(assets: AssetManager): List<FirmwareImage> {
        val arguments = assets.open("$ASSET_DIRECTORY/flash_args").use { it.readBytes() }.decodeToString()
        val images = parseFlashArguments(arguments)
        if (images.isEmpty()) {
            throw IOException("flash_args nennt keine Bilder")
        }
        return images.map { (offset, name) ->
            val bytes = assets.open("$ASSET_DIRECTORY/$name").use { it.readBytes() }
            FirmwareImage(offset, name, bytes)
        }
    }

    /**
     * Adressen und Dateinamen aus flash_args; die Zeile mit den Flash-Einstellungen wird übergangen,
     * sie gilt schon aus dem Image-Kopf.
     *
     * @return Paare aus Adresse und Dateiname, in der Reihenfolge der Datei
     */
    fun parseFlashArguments(text: String): List<Pair<Int, String>> =
        text.lineSequence().flatMap { line -> line.trim().split(Regex("\\s+")).chunked(2) }
            .mapNotNull { fields ->
                if (fields.size != 2 || !fields[0].startsWith("0x")) {
                    return@mapNotNull null
                }
                val offset = fields[0].removePrefix("0x").toIntOrNull(16) ?: return@mapNotNull null
                offset to fields[1]
            }
            .toList()

    /**
     * Prüft den Kopf eines Bildes, bevor es ins Flash geht
     *
     * @param offset Zieladresse – an 0x8000 liegt die Partitionstabelle, die anders aussieht
     */
    fun check(offset: Int, bytes: ByteArray): ImageCheck = when {
        bytes.isEmpty() -> ImageCheck.Rejected("Datei ist leer")
        bytes.size > MAXIMUM_IMAGE_SIZE -> ImageCheck.Rejected("Datei ist größer als die App-Partition")
        offset == PARTITION_TABLE_OFFSET -> checkPartitionTable(bytes)
        else -> checkImage(bytes)
    }

    private fun checkPartitionTable(bytes: ByteArray): ImageCheck {
        if (bytes.size < 2 || byteAt(bytes, 0) or (byteAt(bytes, 1) shl 8) != PARTITION_MAGIC) {
            return ImageCheck.Rejected("keine Partitionstabelle")
        }
        return ImageCheck.Ok
    }

    private fun checkImage(bytes: ByteArray): ImageCheck {
        if (byteAt(bytes, 0) != IMAGE_MAGIC) {
            return ImageCheck.Rejected("kein ESP-Image (Magic ${"0x%02X".format(byteAt(bytes, 0))})")
        }
        if (bytes.size <= CHIP_ID_OFFSET + 1) {
            return ImageCheck.Rejected("Image zu kurz für den Kopf")
        }
        val chipId = byteAt(bytes, CHIP_ID_OFFSET) or (byteAt(bytes, CHIP_ID_OFFSET + 1) shl 8)
        if (chipId != ESP32C5_CHIP_ID) {
            return ImageCheck.Rejected("Image für Chip $chipId, gebraucht wird $ESP32C5_CHIP_ID (ESP32-C5)")
        }
        return ImageCheck.Ok
    }

    private fun byteAt(bytes: ByteArray, index: Int): Int = bytes[index].toInt() and 0xFF
}
