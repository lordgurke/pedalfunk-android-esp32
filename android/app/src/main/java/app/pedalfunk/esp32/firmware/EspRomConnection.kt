// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.firmware

import android.content.Context
import android.hardware.usb.UsbConstants
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbDeviceConnection
import android.hardware.usb.UsbEndpoint
import android.hardware.usb.UsbInterface
import android.util.Log
import app.pedalfunk.esp32.usb.EspUsbDevice
import kotlinx.coroutines.delay
import java.io.Closeable

/**
 * Offene Verbindung zum ESP32-C5 am USB für den ROM-Bootloader: Leitungen setzen, Kommandos
 * schicken, Antworten lesen (docs/esp32.md, Abschnitt „Firmware aus der App").
 *
 * Der Aufrufer muss das Gerät vorher freibekommen haben (WarnerHub.usbHandover) – das CDC-Interface
 * ist exklusiv.
 */
class EspRomConnection private constructor(
    private val device: UsbDevice,
    private val connection: UsbDeviceConnection,
    private val dataInterface: UsbInterface,
    private val controlInterface: UsbInterface?,
    private val input: UsbEndpoint,
    private val output: UsbEndpoint,
) : Closeable {
    val deviceName: String get() = device.deviceName

    /*
     * Wie viele Statusbytes der ROM an seine Antworten hängt – je nach Chip zwei oder vier. Welche
     * es sind, verrät die SYNC-Antwort: Sie besteht aus nichts anderem.
     */
    private var statusLength = 2

    /**
     * Setzt DTR und RTS der Reihe nach (CDC SET_CONTROL_LINE_STATE)
     *
     * @return false, wenn Android die Leitungen gar nicht setzt. Ein Fehlschlag in einem späteren
     *     Schritt gilt als Erfolg: Dann hat der Chip bereits zurückgesetzt.
     */
    suspend fun setLineStates(states: List<Int>): Boolean {
        val index = controlInterface?.id ?: 0
        for ((step, state) in states.withIndex()) {
            val transferred = connection.controlTransfer(REQUEST_TYPE_CLASS_INTERFACE, SET_CONTROL_LINE_STATE,
                                                         state, index, null, 0, CONTROL_TIMEOUT_MS)
            if (transferred < 0) {
                if (step == 0) {
                    Log.w(TAG, "Android setzt DTR/RTS nicht")
                    return false
                }
                Log.i(TAG, "Zustand ${step + 1} von ${states.size} nicht mehr setzbar – Chip schon zurückgesetzt?")
                return true
            }
            delay(LINE_STATE_PAUSE_MS)
        }
        return true
    }

    /**
     * Reset mit gezogenem Boot-Pin und Sync mit dem ROM
     *
     * @return false, wenn der ROM nicht antwortet
     */
    suspend fun enterDownloadMode(): Boolean {
        if (!setLineStates(downloadModeSequence)) {
            return false
        }
        delay(ROM_STARTUP_MS)
        drain()
        return synchronize()
    }

    /**
     * Zurück in den Normalbetrieb, damit die Firmware wieder läuft
     */
    suspend fun resetToFirmware() {
        setLineStates(resetSequence)
    }

    /**
     * Schickt SYNC, bis der ROM antwortet
     */
    fun synchronize(): Boolean {
        val sync = syncCommand()
        for (iFor1 in 1..SYNC_ATTEMPTS) {
            // Die Antwort besteht nur aus Statusbytes: beim ersten Mal ohne Annahme über ihre Zahl lesen
            val response = command(sync, RomCommand.SYNC, SYNC_TIMEOUT_MS, statusLength = 0) ?: continue
            statusLength = if (response.payload.size >= 4) 4 else 2
            Log.i(TAG, "ROM antwortet mit $statusLength Statusbytes")
            // Auf ein SYNC antwortet der ROM mehrfach; der Rest stört die nächste Antwort
            drain()
            return true
        }
        return false
    }

    /**
     * Schickt einen Rahmen und wartet auf die Antwort zum selben Kommando
     *
     * @return null bei Zeitablauf oder wenn sich der Rahmen nicht schreiben ließ
     */
    fun command(frame: ByteArray, command: Int, timeoutMs: Long, statusLength: Int = this.statusLength): RomResponse? {
        if (connection.bulkTransfer(output, frame, frame.size, WRITE_TIMEOUT_MS) != frame.size) {
            return null
        }
        val reader = SlipReader()
        val buffer = ByteArray(READ_BUFFER_SIZE)
        val deadline = System.nanoTime() + timeoutMs * 1_000_000
        while (System.nanoTime() < deadline) {
            val length = connection.bulkTransfer(input, buffer, buffer.size, READ_TIMEOUT_MS)
            if (length <= 0) {
                continue
            }
            for (response in reader.feed(buffer, length).mapNotNull { RomResponse.parse(it, statusLength) }) {
                if (response.command == command) {
                    return response
                }
            }
        }
        return null
    }

    /**
     * Wirft weg, was noch im Eingang liegt – Bootmeldungen des ROM und Reste früherer Antworten
     */
    fun drain() {
        val buffer = ByteArray(READ_BUFFER_SIZE)
        while (connection.bulkTransfer(input, buffer, buffer.size, DRAIN_TIMEOUT_MS) > 0) {
            // nur leeren
        }
    }

    override fun close() {
        connection.releaseInterface(dataInterface)
        controlInterface?.let { connection.releaseInterface(it) }
        connection.close()
    }

    companion object {
        private const val TAG = "EspRomConnection"
        // Host -> Gerät, Klassenanfrage an eine Schnittstelle
        private const val REQUEST_TYPE_CLASS_INTERFACE = 0x21
        private const val SET_CONTROL_LINE_STATE = 0x22
        private const val CONTROL_TIMEOUT_MS = 500
        private const val LINE_STATE_PAUSE_MS = 100L
        private const val ROM_STARTUP_MS = 300L
        private const val SYNC_ATTEMPTS = 7
        private const val SYNC_TIMEOUT_MS = 500L
        private const val READ_BUFFER_SIZE = 1024
        private const val WRITE_TIMEOUT_MS = 1_000
        private const val READ_TIMEOUT_MS = 100
        private const val DRAIN_TIMEOUT_MS = 50

        /**
         * Sucht den ESP, holt bei Bedarf die USB-Freigabe und öffnet ihn
         *
         * @param report Grund, wenn nichts daraus wird
         */
        suspend fun open(context: Context, report: (String) -> Unit): EspRomConnection? {
            val device = EspUsbDevice.find(context)
            if (device == null) {
                report("Kein ESP am USB")
                return null
            }
            if (!EspUsbDevice.hasPermission(context, device) && !EspUsbDevice.awaitPermission(context, device)) {
                report("USB-Freigabe abgelehnt")
                return null
            }
            val dataInterface = findInterface(device, UsbConstants.USB_CLASS_CDC_DATA)
            if (dataInterface == null) {
                report("Kein CDC-Daten-Interface")
                return null
            }
            val endpoints = (0 until dataInterface.endpointCount).map(dataInterface::getEndpoint)
                .filter { it.type == UsbConstants.USB_ENDPOINT_XFER_BULK }
            val output = endpoints.firstOrNull { it.direction == UsbConstants.USB_DIR_OUT }
            val input = endpoints.firstOrNull { it.direction == UsbConstants.USB_DIR_IN }
            if (output == null || input == null) {
                report("Bulk-Endpoints fehlen (OUT ${output != null}, IN ${input != null})")
                return null
            }
            val connection = EspUsbDevice.openDevice(context, device)
            if (connection == null) {
                report("Gerät lässt sich nicht öffnen")
                return null
            }
            if (!connection.claimInterface(dataInterface, true)) {
                connection.close()
                report("CDC-Daten-Interface belegt – läuft der Warner noch?")
                return null
            }
            // Für die Steuerleitungen; ohne das Interface bleibt Schnittstelle 0
            val controlInterface = findInterface(device, UsbConstants.USB_CLASS_COMM)
            controlInterface?.let { connection.claimInterface(it, true) }
            return EspRomConnection(device, connection, dataInterface, controlInterface, input, output)
        }

        private fun findInterface(device: UsbDevice, interfaceClass: Int): UsbInterface? =
            (0 until device.interfaceCount).map(device::getInterface).firstOrNull { it.interfaceClass == interfaceClass }
    }
}

/**
 * Zurück in den Normalbetrieb: RTS zieht EN, danach bootet der Chip mit losem GPIO0
 */
internal val resetSequence = listOf(0x02, 0x00)
