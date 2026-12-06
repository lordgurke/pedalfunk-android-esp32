// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.engine

/**
 * JNI-Funktionen von libitsengine.so (src/main/cpp/jni_bridge.cpp)
 */
internal object NativeEngine {
    val loadError: Throwable? by lazy {
        runCatching { System.loadLibrary("itsengine") }.exceptionOrNull()
    }

    external fun selfTest(): String

    /**
     * @return 0, wenn die Engine nicht startet (dann steht eine Ausnahme an)
     */
    external fun create(mapFile: String, mapDirectory: String, replayPositions: Boolean, receiver: ItsEngine): Long

    external fun destroy(handle: Long)

    external fun feedUsb(handle: Long, bytes: ByteArray, length: Int)

    external fun receiveClientMessage(handle: Long, message: ByteArray)

    external fun rescanMaps(handle: Long)

    external fun diagnostics(handle: Long): String?
}
