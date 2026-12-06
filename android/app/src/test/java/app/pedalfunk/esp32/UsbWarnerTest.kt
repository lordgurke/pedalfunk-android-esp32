// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import app.pedalfunk.esp32.engine.ReceiverEngine
import app.pedalfunk.esp32.link.ConnectionState
import app.pedalfunk.esp32.link.WarnerLink
import app.pedalfunk.esp32.protocol.ProtocolMessage
import app.pedalfunk.esp32.protocol.SituationMessage
import app.pedalfunk.esp32.protocol.StatusMessage
import app.pedalfunk.esp32.protocol.hexToBytes
import app.pedalfunk.esp32.usb.UsbByteSource
import app.pedalfunk.esp32.usb.UsbStream
import app.pedalfunk.esp32.usb.UsbWarner
import org.json.JSONObject
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.ByteArrayOutputStream

class UsbWarnerTest {
    private val vectors = JSONObject(javaClass.classLoader!!.getResourceAsStream("protocol-vectors.json")!!.bufferedReader().readText())
    private val status = vectors.getString("status").hexToBytes()
    // Derselbe Status mit "Funk nicht bereit" (Schlüssel 5: true -> false)
    private val statusRadioDown = vectors.getString("status").replace("0905f5", "0905f4").hexToBytes()
    private val situation = vectors.getString("situation").hexToBytes()

    /**
     * Steht für die native Engine: merkt sich, was hineingeht, und sendet auf Zuruf
     */
    private class FakeEngine(val emit: (ByteArray) -> Unit) : ReceiverEngine {
        val fed = ByteArrayOutputStream()
        val clientMessages = mutableListOf<ByteArray>()
        @Volatile var closed = false

        override fun feedUsb(bytes: ByteArray, length: Int) = synchronized(fed) { fed.write(bytes, 0, length) }
        override fun receiveClientMessage(message: ByteArray) = synchronized(clientMessages) { clientMessages += message; Unit }
        override fun rescanMaps() = Unit
        override fun diagnostics(): String? = null
        override fun close() { closed = true }
    }

    /**
     * Ein ESP, der einmal steckt, ein paar Blöcke liefert und auf Zuruf abgezogen wird
     */
    private class ScriptedSource(private val chunks: List<ByteArray>) : UsbByteSource {
        val unplug = CompletableDeferred<Unit>()
        @Volatile var opened = 0

        override suspend fun open(onPermissionPending: () -> Unit): UsbStream {
            if (++opened > 1) awaitCancellation()
            onPermissionPending()
            return object : UsbStream {
                override suspend fun readAll(onBytes: (ByteArray, Int) -> Unit) {
                    chunks.forEach { onBytes(it, it.size) }
                    unplug.await()
                }

                override fun close() = Unit
            }
        }
    }

    private class RecordingListener : WarnerLink.Listener {
        val states = mutableListOf<ConnectionState>()
        val messages = mutableListOf<ProtocolMessage>()

        override fun onState(state: ConnectionState) = synchronized(this) { states += state; Unit }
        override fun onMessage(message: ProtocolMessage) = synchronized(this) { messages += message; Unit }
        fun lastState() = synchronized(this) { states.lastOrNull() }
        fun messageCount() = synchronized(this) { messages.size }
    }

    private suspend fun waitUntil(condition: () -> Boolean) {
        repeat(200) {
            if (condition()) return
            delay(10)
        }
        throw AssertionError("Bedingung nicht erfüllt")
    }

    @Test
    fun feedsTheEngineAndDeliversItsMessagesWhileConnected() = runBlocking {
        val source = ScriptedSource(listOf(byteArrayOf(0, 1, 2), byteArrayOf(3, 4)))
        val listener = RecordingListener()
        var engine: FakeEngine? = null
        val warner = UsbWarner(source, { emit -> FakeEngine(emit).also { engine = it } }, MutableStateFlow(true), listener)
        val job = launch(Dispatchers.Default) { warner.run() }

        waitUntil { listener.lastState() == ConnectionState.CONNECTED && engine!!.fed.size() == 5 }
        assertEquals(listOf(ConnectionState.SEARCHING, ConnectionState.CONNECTING, ConnectionState.CONNECTED), listener.states)
        assertArrayEquals(byteArrayOf(0, 1, 2, 3, 4), engine!!.fed.toByteArray())

        engine!!.emit(status)
        engine!!.emit(situation)
        waitUntil { listener.messageCount() == 2 }
        assertTrue(listener.messages[0] is StatusMessage)
        assertTrue(listener.messages[1] is SituationMessage)

        // Position und Einstellungen gehen an die Engine
        warner.sendClientMessage(byteArrayOf(42))
        assertEquals(1, engine!!.clientMessages.size)

        // Abgezogen: nichts mehr an den Listener
        source.unplug.complete(Unit)
        waitUntil { listener.lastState() == ConnectionState.DISCONNECTED || listener.lastState() == ConnectionState.SEARCHING }
        engine!!.emit(status)
        delay(100)
        assertEquals(2, listener.messageCount())

        job.cancelAndJoin()
        assertTrue(engine!!.closed)
    }

    @Test
    fun withholdsWhatNobodyNeedsYet() = runBlocking {
        val source = ScriptedSource(emptyList())
        val listener = RecordingListener()
        val live = MutableStateFlow(false)
        var now = 0L
        var engine: FakeEngine? = null
        val warner = UsbWarner(source, { emit -> FakeEngine(emit).also { engine = it } }, live, listener, clockMs = { now })
        val job = launch(Dispatchers.Default) { warner.run() }
        waitUntil { listener.lastState() == ConnectionState.CONNECTED }

        // Lagebild nur, wenn es jemand braucht – wie bei Bluetooth
        engine!!.emit(situation)
        // Kurz nach dem Anstecken meldet der ESP noch keinen Funk: das ist kein Ausfall
        engine!!.emit(statusRadioDown)
        engine!!.emit(status)
        waitUntil { listener.messageCount() == 1 }
        assertEquals(true, (listener.messages.single() as StatusMessage).radioUp)

        now = UsbWarner.RADIO_GRACE_MS
        engine!!.emit(statusRadioDown)
        live.value = true
        engine!!.emit(situation)
        waitUntil { listener.messageCount() == 3 }
        assertEquals(false, (listener.messages[1] as StatusMessage).radioUp)
        assertTrue(listener.messages[2] is SituationMessage)

        job.cancelAndJoin()
    }

    @Test
    fun survivesEngineThatCannotStart() = runBlocking {
        val listener = RecordingListener()
        val warner = UsbWarner(ScriptedSource(emptyList()), { throw IllegalStateException("keine Bibliothek") }, MutableStateFlow(true), listener)
        val job = launch(Dispatchers.Default) { warner.run() }
        waitUntil { listener.lastState() == ConnectionState.DISCONNECTED }
        // Nachrichten ohne Engine verpuffen, statt abzustürzen
        warner.sendClientMessage(byteArrayOf(1))
        job.cancelAndJoin()
    }
}
