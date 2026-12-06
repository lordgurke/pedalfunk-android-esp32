// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.usb

import java.io.Closeable

/**
 * Woher der USB-Strom des ESP32 kommt: vom Gerät (EspUsbDevice) oder aus einem Mitschnitt (CaptureReplay)
 */
interface UsbByteSource {
    /**
     * Wartet, bis die Quelle bereit ist, und öffnet sie
     *
     * @param onPermissionPending vor der Rückfrage an den Nutzer (USB-Freigabe)
     */
    suspend fun open(onPermissionPending: () -> Unit): UsbStream
}

interface UsbStream : Closeable {
    /**
     * Liest bis zum Ende (abgezogen, Mitschnitt zu Ende); onBytes bekommt je Block den Puffer und die Länge
     */
    suspend fun readAll(onBytes: (ByteArray, Int) -> Unit)

    /**
     * Schreibt Bytes an den ESP, unverändert. Die Engine baut sie als fertige Datensätze des
     * USB-Protokolls (docs/esp32.md); die App ist hier nur der Draht.
     *
     * Eine Quelle ohne Rückweg (Mitschnitt) verwirft sie. Nie blockierend über die Zeit eines
     * Bulk-Transfers hinaus: Ein nicht abgenommener Sendeauftrag darf den Empfang nicht anhalten.
     *
     * @return false, wenn nichts geschrieben wurde
     */
    fun write(bytes: ByteArray): Boolean = false
}
