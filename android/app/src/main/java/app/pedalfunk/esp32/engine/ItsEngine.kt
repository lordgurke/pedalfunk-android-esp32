// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.engine

import java.io.File
import java.util.concurrent.locks.ReentrantReadWriteLock
import kotlin.concurrent.read
import kotlin.concurrent.write

/**
 * Empfang und Bewertung für den ESP32 am USB, wie its-rx auf dem Pi (docs/plan-esp32.md, Stufe 5).
 * Heraus kommen dieselben CBOR-Nachrichten wie per BLE.
 */
interface ReceiverEngine : AutoCloseable {
    fun feedUsb(bytes: ByteArray, length: Int)

    fun receiveClientMessage(message: ByteArray)

    fun rescanMaps()

    /**
     * Zähler für die Debug-Seite; null, wenn die Engine nicht antwortet. Wartet bis zu 1 s.
     */
    fun diagnostics(): String?
}

/**
 * Die native ReceiverEngine. Ihre Nachrichten kommen aus dem Thread der Engine.
 */
class ItsEngine private constructor(private val onMessage: (ByteArray) -> Unit) : ReceiverEngine {
    // Aufrufe teilen sich die Engine, close() wartet, bis keiner mehr läuft
    private val lock = ReentrantReadWriteLock()
    private var handle = 0L

    override fun feedUsb(bytes: ByteArray, length: Int) {
        lock.read {
            if (handle != 0L) {
                NativeEngine.feedUsb(handle, bytes, length)
            }
        }
    }

    override fun receiveClientMessage(message: ByteArray) {
        lock.read {
            if (handle != 0L) {
                NativeEngine.receiveClientMessage(handle, message)
            }
        }
    }

    override fun rescanMaps() {
        lock.read {
            if (handle != 0L) {
                NativeEngine.rescanMaps(handle)
            }
        }
    }

    override fun diagnostics(): String? = lock.read {
        if (handle != 0L) NativeEngine.diagnostics(handle) else null
    }

    override fun close() {
        lock.write {
            if (handle != 0L) {
                NativeEngine.destroy(handle)
                handle = 0L
            }
        }
    }

    /**
     * Aus dem Thread der Engine (JNI, Name fest in jni_bridge.cpp)
     */
    @Suppress("unused")
    fun onEngineMessage(message: ByteArray) = onMessage(message)

    companion object {
        /**
         * @param mapFile einzelne Karte, null = keine
         * @param mapDirectory Verzeichnis mit Regionskarten, null = keines
         * @param replayPositions true: Positionen aus dem Strom (Typ 0x11) gelten als eigene Position.
         *     Nur für die Wiedergabe eines Mitschnitts – im Fahrbetrieb kommt die Position vom Smartphone.
         * @throws IllegalStateException wenn die Bibliothek fehlt oder die Engine nicht startet
         */
        fun create(
            mapFile: File?,
            mapDirectory: File?,
            replayPositions: Boolean = false,
            onMessage: (ByteArray) -> Unit,
        ): ItsEngine {
            NativeEngine.loadError?.let { throw IllegalStateException("Native Bibliothek nicht geladen", it) }
            val engine = ItsEngine(onMessage)
            engine.handle = NativeEngine.create(mapFile?.path.orEmpty(), mapDirectory?.path.orEmpty(), replayPositions,
                                                engine)
            check(engine.handle != 0L) { "Engine nicht gestartet" }
            return engine
        }

        /**
         * Dekodiert die Testnachrichten und baut den GN-Router auf; liefert eine Zeile je Prüfung
         */
        fun selfTest(): String {
            NativeEngine.loadError?.let { return "Bibliothek nicht geladen: ${it.message}" }
            return try {
                NativeEngine.selfTest()
            } catch (error: UnsatisfiedLinkError) {
                // Bibliothek geladen, aber ohne passende JNI-Funktion (z.B. veraltete .so)
                "Funktion fehlt in der Bibliothek: ${error.message}"
            }
        }
    }
}
