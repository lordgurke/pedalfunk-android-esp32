// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.firmware

import android.content.Context
import android.util.Log
import app.pedalfunk.esp32.usb.EspUsbDevice
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/**
 * Fragt den ROM-Bootloader, ohne etwas zu schreiben – die Diagnose hinter dem Flashen
 * (docs/esp32.md, Abschnitt „Firmware aus der App"). Nützlich, wenn ein Board nicht antwortet:
 * Sie trennt „Android setzt die Leitungen nicht" von „der ROM meldet sich nicht".
 *
 * Am Ende läuft die Firmware wieder. Der Aufrufer muss das Gerät freigeben (WarnerHub.usbHandover).
 */
class DownloadModeProbe(private val context: Context) {
    /**
     * @param log Fortschritt für die Anzeige; jede Zeile geht auch ins Logcat
     * @return true, wenn der ROM-Bootloader geantwortet hat
     */
    suspend fun run(log: (String) -> Unit): Boolean = withContext(Dispatchers.IO) {
        fun report(line: String) {
            Log.i(TAG, line)
            log(line)
        }

        val connection = EspRomConnection.open(context, ::report) ?: return@withContext false
        val beforeName = connection.deviceName
        report("Gerät $beforeName, Firmware läuft")
        try {
            if (!connection.setLineStates(downloadModeSequence)) {
                report("Android setzt DTR/RTS nicht – bleibt die Boot-Taste beim Anstecken")
                return@withContext false
            }
            report("Reset-Folge gesetzt")

            // Beim Eintritt in den Download-Modus hält der ROM dieselbe USB-Anmeldung; nur beim
            // Reset in den Normalbetrieb meldet sich das Gerät neu an
            val current = EspUsbDevice.find(context)
            report(when {
                current == null -> "Gerät gerade nicht in der Liste"
                current.deviceName == beforeName -> "Gerät unter gleichem Namen da (keine Re-Enumeration)"
                else -> "Gerät neu angemeldet als ${current.deviceName}"
            })
            if (current != null) {
                report(if (EspUsbDevice.hasPermission(context, current)) "Freigabe gilt weiter" else "Freigabe weg")
            }

            connection.drain()
            val answered = connection.synchronize()
            report(if (answered) "ROM-Bootloader antwortet – der Weg ist frei" else "Keine Antwort vom ROM-Bootloader")
            answered
        } finally {
            // Egal wie es ausging: Der Chip soll nicht im Download-Modus stehen bleiben
            connection.resetToFirmware()
            connection.drain()
            connection.close()
        }
    }

    private companion object {
        const val TAG = "DownloadModeProbe"
    }
}
