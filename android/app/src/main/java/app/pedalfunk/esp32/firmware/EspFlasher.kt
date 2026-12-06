// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.firmware

import android.content.Context
import android.util.Log
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext
import java.security.MessageDigest

/**
 * Wie weit der Flash ist
 *
 * @param written geschriebene Bytes über alle Bilder
 */
data class FlashProgress(val step: String, val written: Int, val total: Int) {
    val percent: Int get() = if (total <= 0) 0 else (100L * written / total).toInt()
}

sealed class FlashResult {
    data object Success : FlashResult()
    data class Failed(val reason: String) : FlashResult()
}

/**
 * Schreibt Firmware über den ROM-Bootloader ins Flash des ESP32-C5 (docs/esp32.md, Abschnitt
 * „Firmware aus der App"). Ohne Stub, also im dokumentierten ROM-Protokoll und in Blöcken von 1 KiB.
 *
 * Der Aufrufer gibt das USB-Gerät vorher frei (WarnerHub.usbHandover) und bekommt es danach zurück:
 * Am Ende setzt der Flasher den Chip in den Normalbetrieb, egal wie es ausging.
 */
class EspFlasher(private val context: Context) {
    suspend fun flash(images: List<FirmwareImage>, onProgress: (FlashProgress) -> Unit): FlashResult =
        withContext(Dispatchers.IO) {
            if (images.isEmpty()) {
                return@withContext FlashResult.Failed("Keine Firmware zum Schreiben")
            }
            for (image in images) {
                val check = FirmwareImages.check(image.offset, image.bytes)
                if (check is ImageCheck.Rejected) {
                    return@withContext FlashResult.Failed("${image.name}: ${check.reason}")
                }
            }
            var failure: String? = null
            val connection = EspRomConnection.open(context) { failure = it }
                ?: return@withContext FlashResult.Failed(failure ?: "ESP nicht erreichbar")
            try {
                write(connection, images, onProgress)
            } finally {
                // Der ESP soll nicht im Download-Modus stehen bleiben, auch nach einem Abbruch nicht
                connection.resetToFirmware()
                // Was der ROM noch gesagt hat, gehört nicht in den Strom des wieder anlaufenden Links
                delay(RESET_SETTLE_MS)
                connection.drain()
                connection.close()
            }
        }

    private suspend fun write(
        connection: EspRomConnection,
        images: List<FirmwareImage>,
        onProgress: (FlashProgress) -> Unit,
    ): FlashResult {
        val total = images.sumOf { it.bytes.size }
        var written = 0
        onProgress(FlashProgress("Download-Modus", 0, total))
        if (!connection.enterDownloadMode()) {
            return FlashResult.Failed("ROM-Bootloader meldet sich nicht")
        }
        // Wie esptool ohne Stub: den SPI-Flash anmelden. Antwortet der ROM nicht, ist das kein Grund
        // aufzuhören – manche Stände brauchen es nicht.
        if (connection.command(spiAttachCommand(), RomCommand.SPI_ATTACH, WRITE_TIMEOUT_MS)?.isOk != true) {
            Log.i(TAG, "SPI_ATTACH nicht beantwortet")
        }

        for (image in images) {
            val name = image.name.substringAfterLast('/')
            onProgress(FlashProgress("$name: löschen", written, total))
            val begun = beginWrite(connection, image)
            if (begun != null) {
                return FlashResult.Failed(begun)
            }
            var sequence = 0
            var position = 0
            while (position < image.bytes.size) {
                val end = minOf(position + FLASH_BLOCK_SIZE, image.bytes.size)
                // Der letzte Block wird mit 0xFF aufgefüllt – so steht es auch im Flash
                val block = ByteArray(FLASH_BLOCK_SIZE) { 0xFF.toByte() }
                image.bytes.copyInto(block, 0, position, end)
                val response = connection.command(flashDataCommand(block, sequence), RomCommand.FLASH_DATA,
                                                  WRITE_TIMEOUT_MS)
                if (response == null) {
                    return FlashResult.Failed("${image.name}: Block $sequence unbeantwortet")
                }
                if (!response.isOk) {
                    return FlashResult.Failed(
                        "${image.name}: Block $sequence abgelehnt (${romErrorText(response.status, response.error)})")
                }
                written += end - position
                position = end
                ++sequence
                if (sequence % PROGRESS_EVERY_BLOCKS == 0 || position >= image.bytes.size) {
                    onProgress(FlashProgress("$name: schreiben", written, total))
                }
            }
            onProgress(FlashProgress("$name: prüfen", written, total))
            val mismatch = verify(connection, image)
            if (mismatch != null) {
                return FlashResult.Failed(mismatch)
            }
        }
        /*
         * Erst ganz zum Schluss: FLASH_END beendet den Flash-Modus. Nach ihm beantwortet der ROM
         * weder eine Prüfsumme noch ein weiteres FLASH_BEGIN – es gehört also hinter alle Bilder,
         * nicht hinter jedes.
         */
        if (connection.command(flashEndCommand(reboot = false), RomCommand.FLASH_END, WRITE_TIMEOUT_MS) == null) {
            Log.i(TAG, "Keine Antwort auf FLASH_END")
        }
        onProgress(FlashProgress("fertig", written, total))
        return FlashResult.Success
    }

    /**
     * Kündigt ein Bild an; der ROM löscht dabei den Bereich.
     *
     * Die ROMs ab ESP32-S2 erwarten ein fünftes Parameterwort, ältere weisen den Aufruf damit ab.
     * Welcher Stand hier antwortet, ist nicht vorher bekannt – also erst die neue Form, dann die alte.
     *
     * @return null, wenn es geklappt hat, sonst der Grund
     */
    private fun beginWrite(connection: EspRomConnection, image: FirmwareImage): String? {
        val timeout = ERASE_BASE_TIMEOUT_MS + image.bytes.size / 1024 * ERASE_PER_KIB_MS
        var last: RomResponse? = null
        for (encryptionWord in listOf(true, false)) {
            val response = connection.command(
                flashBeginCommand(image.bytes.size, image.offset, encryptionWord = encryptionWord),
                RomCommand.FLASH_BEGIN, timeout)
            if (response?.isOk == true) {
                return null
            }
            Log.i(TAG, "FLASH_BEGIN mit ${if (encryptionWord) "fünf" else "vier"} Wörtern: ${response ?: "keine Antwort"}")
            last = response ?: last
            connection.drain()
        }
        val reason = last?.let { romErrorText(it.status, it.error) } ?: "keine Antwort"
        return "${image.name}: Flash lässt sich nicht vorbereiten ($reason)"
    }

    /**
     * Lässt den ROM die MD5 des geschriebenen Bereichs bilden und vergleicht sie
     *
     * @return null, wenn sie stimmt, sonst der Grund
     */
    private fun verify(connection: EspRomConnection, image: FirmwareImage): String? {
        val response = connection.command(flashMd5Command(image.offset, image.bytes.size),
                                          RomCommand.SPI_FLASH_MD5, MD5_TIMEOUT_MS)
            ?: return "${image.name}: keine Prüfsumme vom ESP"
        val expected = MessageDigest.getInstance("MD5").digest(image.bytes)
            .joinToString("") { "%02x".format(it) }
        val reported = response.text
        if (reported == null || !reported.equals(expected, ignoreCase = true)) {
            return "${image.name}: Prüfsumme weicht ab (${reported ?: "unlesbar"})"
        }
        return null
    }

    private companion object {
        const val TAG = "EspFlasher"
        const val WRITE_TIMEOUT_MS = 3_000L
        const val MD5_TIMEOUT_MS = 10_000L
        // Löschen dauert mit der Größe; großzügig, sonst bricht es mitten im Erase ab
        const val ERASE_BASE_TIMEOUT_MS = 10_000L
        const val ERASE_PER_KIB_MS = 40L
        const val RESET_SETTLE_MS = 300L
        const val PROGRESS_EVERY_BLOCKS = 16
    }
}
