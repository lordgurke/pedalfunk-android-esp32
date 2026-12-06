// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.usb

import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.hardware.usb.UsbConstants
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbDeviceConnection
import android.hardware.usb.UsbEndpoint
import android.hardware.usb.UsbInterface
import android.hardware.usb.UsbManager
import android.util.Log
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.channels.awaitClose
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.callbackFlow
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.isActive
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.withContext
import kotlin.coroutines.resume

/**
 * Der ESP32-C5 am USB (docs/esp32.md): USB-Serial/JTAG mit CDC-Daten-Interface, gelesen über den
 * Bulk-IN-Endpoint. Die Steuerleitungen (DTR/RTS) bleiben unberührt.
 *
 * Der Bulk-OUT-Endpoint wird mitgeöffnet, falls das Gerät einen hat; darüber gehen die fertigen
 * Datensätze der Engine an den ESP (docs/senden.md). Die Betriebsfirmware liest sie nicht – sie
 * zu schreiben ist unschädlich, aber wirkungslos.
 */
class EspUsbDevice(private val context: Context) : UsbByteSource {
    private val usbManager = context.getSystemService(UsbManager::class.java)

    override suspend fun open(onPermissionPending: () -> Unit): UsbStream {
        while (true) {
            attached(context).first { it }
            val device = find(usbManager)
            if (device == null) {
                delay(RETRY_MS)
                continue
            }
            if (!usbManager.hasPermission(device)) {
                onPermissionPending()
                if (!awaitPermission(context, device)) {
                    // Abgelehnt: erst nach neuem Anstecken wieder fragen
                    Log.i(TAG, "USB-Freigabe abgelehnt")
                    attached(context).first { !it }
                    continue
                }
            }
            openStream(device)?.let { return it }
            delay(RETRY_MS)
        }
    }

    private fun openStream(device: UsbDevice): UsbStream? {
        val dataInterface = (0 until device.interfaceCount).map(device::getInterface)
            .firstOrNull { it.interfaceClass == UsbConstants.USB_CLASS_CDC_DATA }
        val endpoints = dataInterface?.let { candidate ->
            (0 until candidate.endpointCount).map(candidate::getEndpoint)
                .filter { it.type == UsbConstants.USB_ENDPOINT_XFER_BULK }
        }.orEmpty()
        val endpoint = endpoints.firstOrNull { it.direction == UsbConstants.USB_DIR_IN }
        val outEndpoint = endpoints.firstOrNull { it.direction == UsbConstants.USB_DIR_OUT }
        if (dataInterface == null || endpoint == null) {
            Log.w(TAG, "ESP ohne CDC-Daten-Interface")
            return null
        }
        if (outEndpoint == null) {
            // Kein Rückweg: Empfang läuft weiter, Senden ist dann nicht möglich
            Log.i(TAG, "ESP ohne Bulk-OUT – es kann nichts an ihn geschrieben werden")
        }
        val connection = usbManager.openDevice(device) ?: return null
        if (!connection.claimInterface(dataInterface, true)) {
            connection.close()
            Log.w(TAG, "CDC-Daten-Interface belegt")
            return null
        }
        return BulkStream(device, connection, dataInterface, endpoint, outEndpoint)
    }

    private inner class BulkStream(
        private val device: UsbDevice,
        private val connection: UsbDeviceConnection,
        private val dataInterface: UsbInterface,
        private val endpoint: UsbEndpoint,
        private val outEndpoint: UsbEndpoint?,
    ) : UsbStream {
        override fun write(bytes: ByteArray): Boolean {
            val target = outEndpoint ?: return false
            // Kurzer Timeout: Nimmt der ESP nicht ab, ist der Auftrag verfallen – der Empfang zählt mehr
            val written = connection.bulkTransfer(target, bytes, bytes.size, WRITE_TIMEOUT_MS)
            return written == bytes.size
        }

        override suspend fun readAll(onBytes: (ByteArray, Int) -> Unit) = withContext(Dispatchers.IO) {
            val buffer = ByteArray(READ_BUFFER_SIZE)
            while (currentCoroutineContext().isActive) {
                val length = connection.bulkTransfer(endpoint, buffer, buffer.size, READ_TIMEOUT_MS)
                if (length > 0) {
                    onBytes(buffer, length)
                } else if (length < 0 && !usbManager.deviceList.containsKey(device.deviceName)) {
                    // -1 heißt auch "nichts gekommen"; abgezogen ist der ESP erst, wenn er fehlt
                    break
                }
            }
        }

        override fun close() {
            connection.releaseInterface(dataInterface)
            connection.close()
        }
    }

    companion object {
        private const val TAG = "EspUsbDevice"
        // USB-Serial/JTAG des ESP32-C5 (Buchse "USB" am Board), wie in res/xml/usb_device_filter.xml
        const val VENDOR_ID = 0x303A
        const val PRODUCT_ID = 0x1001
        private const val ACTION_PERMISSION = "app.pedalfunk.esp32.USB_PERMISSION"
        private const val READ_BUFFER_SIZE = 16 * 1024
        private const val READ_TIMEOUT_MS = 500
        private const val WRITE_TIMEOUT_MS = 50
        private const val RETRY_MS = 2_000L

        fun matches(device: UsbDevice) = device.vendorId == VENDOR_ID && device.productId == PRODUCT_ID

        /**
         * Steckt gerade ein ESP? Einmalige Abfrage für die Einrichtung; laufend liefert attached().
         */
        fun isAttached(context: Context): Boolean =
            context.getSystemService(UsbManager::class.java).deviceList.values.any(::matches)

        /**
         * Fragt den USB-Zugriff für einen steckenden ESP an. Android vergibt ihn nur für ein
         * angestecktes Gerät – ohne ESP passiert hier nichts.
         */
        fun requestPermissionIfAttached(context: Context) {
            val usbManager = context.getSystemService(UsbManager::class.java)
            val device = find(usbManager) ?: return
            if (usbManager.hasPermission(device)) {
                return
            }
            val intent = Intent(ACTION_PERMISSION).setPackage(context.packageName)
            usbManager.requestPermission(device, PendingIntent.getBroadcast(context, 0, intent, PendingIntent.FLAG_MUTABLE))
        }

        fun find(context: Context): UsbDevice? = find(context.getSystemService(UsbManager::class.java))

        private fun find(usbManager: UsbManager): UsbDevice? = usbManager.deviceList.values.firstOrNull(::matches)

        fun hasPermission(context: Context, device: UsbDevice): Boolean =
            context.getSystemService(UsbManager::class.java).hasPermission(device)

        fun openDevice(context: Context, device: UsbDevice): UsbDeviceConnection? =
            context.getSystemService(UsbManager::class.java).openDevice(device)

        /**
         * Fragt den USB-Zugriff an und wartet auf die Antwort des Nutzers
         *
         * @return false bei Ablehnung
         */
        suspend fun awaitPermission(context: Context, device: UsbDevice): Boolean =
            suspendCancellableCoroutine { continuation ->
                val receiver = object : BroadcastReceiver() {
                    override fun onReceive(context: Context, intent: Intent) {
                        context.unregisterReceiver(this)
                        if (continuation.isActive) {
                            continuation.resume(intent.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false))
                        }
                    }
                }
                context.registerReceiver(receiver, IntentFilter(ACTION_PERMISSION), Context.RECEIVER_NOT_EXPORTED)
                continuation.invokeOnCancellation { runCatching { context.unregisterReceiver(receiver) } }
                // Ausdrücklich an die eigene App; veränderbar, weil das System Gerät und Ergebnis einträgt
                val intent = Intent(ACTION_PERMISSION).setPackage(context.packageName)
                context.getSystemService(UsbManager::class.java)
                    .requestPermission(device, PendingIntent.getBroadcast(context, 0, intent, PendingIntent.FLAG_MUTABLE))
            }

        /**
         * Ob ein ESP steckt, fortlaufend
         */
        fun attached(context: Context): Flow<Boolean> = callbackFlow {
            val usbManager = context.getSystemService(UsbManager::class.java)
            val receiver = object : BroadcastReceiver() {
                override fun onReceive(context: Context, intent: Intent) {
                    val changed = intent.getParcelableExtra(UsbManager.EXTRA_DEVICE, UsbDevice::class.java)
                    // Beim Abziehen kann das Gerät noch in der Liste stehen
                    val gone = changed?.deviceName.takeIf { intent.action == UsbManager.ACTION_USB_DEVICE_DETACHED }
                    trySend(usbManager.deviceList.values.any { matches(it) && it.deviceName != gone })
                }
            }
            val filter = IntentFilter().apply {
                addAction(UsbManager.ACTION_USB_DEVICE_ATTACHED)
                addAction(UsbManager.ACTION_USB_DEVICE_DETACHED)
            }
            context.registerReceiver(receiver, filter, Context.RECEIVER_NOT_EXPORTED)
            trySend(find(usbManager) != null)
            awaitClose { context.unregisterReceiver(receiver) }
        }.distinctUntilChanged()
    }
}
