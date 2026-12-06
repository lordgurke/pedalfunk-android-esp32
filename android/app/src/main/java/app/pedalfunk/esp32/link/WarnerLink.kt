// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.link

import app.pedalfunk.esp32.protocol.EgoMessage
import app.pedalfunk.esp32.protocol.ProtocolMessage

enum class ConnectionState { STOPPED, SEARCHING, CONNECTING, CONNECTED, DISCONNECTED }

/**
 * Weg zum Empfänger: der ESP32 am USB mit der Engine in der App (UsbWarner) oder die Wiedergabe
 * eines Mitschnitts (CaptureReplay). Dahinter dieselben CBOR-Nachrichten (docs/android.md), die
 * auch its-rx schickt – die Protokollschicht ist geteilt.
 */
interface WarnerLink {
    interface Listener {
        fun onState(state: ConnectionState)
        fun onMessage(message: ProtocolMessage)
    }

    /**
     * Läuft, bis die Coroutine abgebrochen wird
     */
    suspend fun run()

    /**
     * Nachricht der App an den Empfänger (ego, config oder maps); ohne Verbindung verworfen
     */
    suspend fun sendClientMessage(payload: ByteArray)

    suspend fun sendEgo(ego: EgoMessage) = sendClientMessage(ego.encode())
}
