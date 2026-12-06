// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.firmware

import android.content.Context
import android.net.Uri
import android.util.Log
import app.pedalfunk.esp32.service.WarnerHub
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.launch
import java.io.IOException

/**
 * Was gerade läuft – oder zuletzt lief
 */
data class FlashState(
    val running: Boolean = false,
    val text: String = "",
    val percent: Int = 0,
)

/**
 * Flashen und Prüfen des ESP, prozessweit (docs/esp32.md, Abschnitt „Firmware aus der App").
 *
 * Läuft bewusst nicht in der Debug-Seite: Der ESP meldet sich dabei neu am USB an, Android legt
 * darauf die Hauptanzeige nach vorn und eine Coroutine der Seite wäre tot. Hier überlebt der
 * Vorgang das, und der Stand steht beim Zurückkommen noch da.
 *
 * Solange etwas läuft, gibt der Warner das USB-Gerät frei; danach kommt der Link von selbst zurück.
 */
object FirmwareFlash {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)

    val state = MutableStateFlow(FlashState())

    /**
     * Schreibt die Firmware, die in der App steckt
     */
    fun flashBundled(context: Context) = start(context) { appContext ->
        val images = FirmwareImages.bundled(appContext.assets)
        val size = images.sumOf { it.bytes.size }
        Log.i(TAG, "Mitgelieferte Firmware: ${images.size} Bilder, $size Byte")
        images
    }

    /**
     * Schreibt eine gewählte Datei an die Adresse der Anwendung. Bootloader und Partitionstabelle
     * bleiben, wie sie sind – für die braucht es einen vollständigen Satz, nicht eine Datei.
     */
    fun flashFile(context: Context, uri: Uri) = start(context) { appContext ->
        val bytes = appContext.contentResolver.openInputStream(uri)?.use { it.readBytes() }
            ?: throw IOException("Datei nicht lesbar")
        listOf(FirmwareImage(APPLICATION_OFFSET, uri.lastPathSegment?.substringAfterLast('/') ?: "Datei", bytes))
    }

    /**
     * Fragt nur den ROM-Bootloader, ohne zu schreiben
     */
    fun probe(context: Context) {
        if (!claim()) {
            return
        }
        val appContext = context.applicationContext
        scope.launch {
            val lines = StringBuilder()
            try {
                delay(HANDOVER_DELAY_MS)
                DownloadModeProbe(appContext).run { line ->
                    lines.appendLine(line)
                    state.value = FlashState(running = true, text = lines.toString())
                }
                state.value = FlashState(running = false, text = lines.toString())
            } catch (error: Exception) {
                state.value = FlashState(running = false,
                                         text = "${lines}Fehlgeschlagen: ${error::class.simpleName}: ${error.message ?: error}")
                Log.w(TAG, "Nachfrage beim ROM gescheitert", error)
            } finally {
                release()
            }
        }
    }

    private fun start(context: Context, images: (Context) -> List<FirmwareImage>) {
        if (!claim()) {
            return
        }
        val appContext = context.applicationContext
        scope.launch {
            var lastStep = "Anfang"
            try {
                delay(HANDOVER_DELAY_MS)
                val result = EspFlasher(appContext).flash(images(appContext)) { progress ->
                    lastStep = progress.step
                    state.value = FlashState(running = true, text = "${progress.step} (${progress.percent} %)",
                                             percent = progress.percent)
                }
                val text = when (result) {
                    is FlashResult.Success -> "Firmware geschrieben und geprüft. Der ESP startet neu."
                    is FlashResult.Failed -> "Abgebrochen: ${result.reason}"
                }
                state.value = FlashState(running = false, text = text,
                                         percent = if (result is FlashResult.Success) 100 else 0)
            } catch (error: Exception) {
                finishWithError("bei „$lastStep“", error)
            } finally {
                release()
            }
        }
    }

    private fun finishWithError(where: String, error: Exception) {
        Log.w(TAG, "Firmware-Vorgang gescheitert", error)
        state.value = FlashState(running = false,
                                 text = "Fehlgeschlagen $where: ${error::class.simpleName}: ${error.message ?: error}")
    }

    private fun claim(): Boolean {
        if (!running.compareAndSet(expect = false, update = true)) {
            return false
        }
        state.value = FlashState(running = true, text = "")
        WarnerHub.usbHandover.value = true
        return true
    }

    private fun release() {
        WarnerHub.usbHandover.value = false
        running.value = false
    }

    private val running = MutableStateFlow(false)

    private const val TAG = "FirmwareFlash"
    // Adresse der Anwendung im Flash, wie in dist/pedalfunk-esp32c5/flash_args
    private const val APPLICATION_OFFSET = 0x10000
    // Dem Link Zeit geben, das Interface wirklich loszulassen
    private const val HANDOVER_DELAY_MS = 500L
}
