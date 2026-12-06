// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.usb

import android.util.Log
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import app.pedalfunk.esp32.engine.ReceiverEngine
import app.pedalfunk.esp32.link.ConnectionState
import app.pedalfunk.esp32.link.WarnerLink
import app.pedalfunk.esp32.protocol.EgoMessage
import app.pedalfunk.esp32.protocol.JunctionMessage
import app.pedalfunk.esp32.protocol.Messages
import app.pedalfunk.esp32.protocol.SituationMessage
import app.pedalfunk.esp32.protocol.StatusMessage

/**
 * Link zum ESP32 am USB: Bytes vom ESP in die Engine der App, deren Nachrichten an den Listener – wie
 * WarnerConnection sie vom Pi bekommt. Die Engine lebt so lange wie run() und übersteht Abziehen und
 * Wiederanstecken.
 *
 * @param createEngine baut die Engine; ihr Rückruf kommt aus einem fremden Thread
 * @param capture schneidet den Strom mit (Debug-Seite), null = nie
 */
class UsbWarner(
    private val source: UsbByteSource,
    private val createEngine: ((ByteArray) -> Unit) -> ReceiverEngine,
    private val liveSituation: StateFlow<Boolean>,
    private val listener: WarnerLink.Listener,
    private val capture: UsbCaptureSession? = null,
    private val clockMs: () -> Long = { System.nanoTime() / 1_000_000 },
    // Uhrzeit für den Mitschnitt; bei gestelltem GNSS genau genug, um die Spur auf UTC zu beziehen
    private val wallClockMs: () -> Long = System::currentTimeMillis,
) : WarnerLink {
    @Volatile private var engine: ReceiverEngine? = null
    // Seit wann der ESP verbunden ist, null = nicht verbunden
    @Volatile private var connectedSinceMs: Long? = null
    // Offener Strom, solange ein ESP hängt – für die Datensätze, die an ihn gehen
    @Volatile private var stream: UsbStream? = null
    // Was die Engine an den ESP schicken wollte, aber nicht konnte (kein ESP, kein Rückweg)
    @Volatile private var espWritesDropped = 0L

    override suspend fun run() = coroutineScope {
        val messages = Channel<ByteArray>(Channel.UNLIMITED)
        val engine = try {
            createEngine { message -> messages.trySend(message) }
        } catch (error: Exception) {
            Log.w(TAG, "Engine nicht startbar: ${error.message}")
            listener.onState(ConnectionState.DISCONNECTED)
            awaitCancellation()
        }
        this@UsbWarner.engine = engine
        // Nachrichten im eigenen Takt der Coroutine weitergeben, nicht im Thread der Engine
        val delivery = launch {
            for (message in messages) deliver(message)
        }
        try {
            while (isActive) {
                listener.onState(ConnectionState.SEARCHING)
                val stream = source.open { listener.onState(ConnectionState.CONNECTING) }
                connectedSinceMs = clockMs()
                this@UsbWarner.stream = stream
                listener.onState(ConnectionState.CONNECTED)
                try {
                    stream.readAll { bytes, length ->
                        capture?.write(bytes, length)
                        engine.feedUsb(bytes, length)
                    }
                } finally {
                    connectedSinceMs = null
                    this@UsbWarner.stream = null
                    stream.close()
                    capture?.close()
                }
                listener.onState(ConnectionState.DISCONNECTED)
                delay(RECONNECT_DELAY_MS)
            }
        } finally {
            this@UsbWarner.engine = null
            delivery.cancel()
            // Wartet auf den Thread der Engine
            withContext(NonCancellable) { engine.close() }
        }
    }

    /**
     * Geht immer an die Engine, auch ohne ESP: Position und Einstellungen sind dann beim Anstecken schon da
     */
    override suspend fun sendClientMessage(payload: ByteArray) {
        engine?.receiveClientMessage(payload)
    }

    /**
     * Die Position geht zusätzlich in den Mitschnitt (Typ 0x11), damit er für sich auswertbar und
     * nachfahrbar ist – siehe docs/esp32.md.
     */
    override suspend fun sendEgo(ego: EgoMessage) {
        capture?.writePosition(ego.latitudeDeg, ego.longitudeDeg, ego.speedMps, ego.headingDeg, ego.accuracyMeters,
                               ego.ageMs, wallClockMs() - ego.ageMs, ego.yawRateDegPerSec, ego.headingTrusted,
                               ego.accelerationMps2)
        sendClientMessage(ego.encode())
    }

    fun rescanMaps() {
        engine?.rescanMaps()
    }

    fun diagnostics(): String? = engine?.diagnostics()

    // Für die Debug-Seite: Sendeaufträge, die nicht auf die Leitung kamen
    fun droppedEspWrites(): Long = espWritesDropped

    private fun deliver(bytes: ByteArray) {
        /*
         * Datensätze für den ESP gehen nicht an die Anzeige, sondern auf die Leitung. Hängt kein ESP
         * oder hat er keinen Rückweg, wird der Auftrag verworfen und gezählt – die Engine erzeugt
         * weiter, und die Firmware wäre ohnehin die letzte Instanz.
         */
        Messages.espWritePayload(bytes)?.let { payload ->
            if (stream?.write(payload) != true) {
                espWritesDropped++
            }
            return
        }
        val message = Messages.decode(bytes) ?: return
        val connectedSince = connectedSinceMs
        when (message) {
            /*
             * Das Lagebild kommt auch ohne ESP durch: Es trägt die Position des Smartphones, und daraus
             * zeichnet die Anzeige die Karte. Fahrzeuge stehen ohne Empfang ohnehin keine darin.
             * Nur solange es jemand braucht – sonst rechnet die Engine für niemanden.
             */
            is SituationMessage, is JunctionMessage -> if (!liveSituation.value) return
            // Der ESP braucht nach dem Anstecken einen Moment bis zum ersten Status – nicht gleich "Funk fehlt" melden
            is StatusMessage -> {
                if (connectedSince == null) return
                if (!message.radioUp && clockMs() - connectedSince < RADIO_GRACE_MS) return
            }
            // Warnungen und Ereignisse setzen einen Empfänger voraus
            else -> if (connectedSince == null) return
        }
        listener.onMessage(message)
    }

    companion object {
        private const val TAG = "UsbWarner"
        private const val RECONNECT_DELAY_MS = 1_000L
        const val RADIO_GRACE_MS = 5_000L
    }
}
