// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.protocol.Cbor
import app.pedalfunk.esp32.protocol.CborLimits
import app.pedalfunk.esp32.protocol.CborValue
import app.pedalfunk.esp32.protocol.CborWriter
import app.pedalfunk.esp32.protocol.hexToBytes
import app.pedalfunk.esp32.protocol.toHex
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Test

class CborTest {
    @Test
    fun writerUsesMinimalIntegerEncoding() {
        // RFC 8949, Anhang A
        val bytes = CborWriter().integer(0).integer(23).integer(24).integer(1000).integer(-1).integer(-1000).toByteArray()
        // 0 | 23 | 24 | 1000 | -1 | -1000
        assertEquals("00" + "17" + "1818" + "1903e8" + "20" + "3903e7", bytes.toHex())
    }

    @Test
    fun decodesFloatsOfAllWidths() {
        assertEquals(1.5, (Cbor.decode("f93e00".hexToBytes()) as CborValue.Floating).value, 0.0)
        assertEquals(100000.0, (Cbor.decode("fa47c35000".hexToBytes()) as CborValue.Floating).value, 0.0)
        assertEquals(1.1, (Cbor.decode("fb3ff199999999999a".hexToBytes()) as CborValue.Floating).value, 0.0)
    }

    @Test
    fun decodesNestedMap() {
        val value = Cbor.decode("a2011903e8028201f5".hexToBytes())!!.asMap()!!
        assertEquals(1000L, value[1]!!.asLong())
        assertEquals(listOf(CborValue.Integer(1), CborValue.Bool(true)), value[2]!!.asList())
    }

    @Test
    fun rejectsHostileInput() {
        listOf(
            "",                     // leer
            "1903",                 // abgeschnitten
            "0102",                 // überzählige Bytes
            "6561",                 // Text länger als Eingabe
            "9bffffffffffffffff",   // riesige Array-Länge
            "9f01ff",               // unbestimmte Länge
            "a1616101",             // Text-Schlüssel
            "a201010102",           // doppelter Schlüssel
            "430102",               // Byte-String, dessen Länge über die Eingabe hinausweist
            "1bffffffffffffffff",   // Integer über Long.MAX_VALUE
        ).forEach { hex -> assertNull("sollte abgelehnt werden: $hex", Cbor.decode(hex.hexToBytes())) }
    }

    @Test
    fun enforcesDepthLimit() {
        val nested = ByteArray(20) { 0x81.toByte() } + byteArrayOf(0x00)
        assertNull(Cbor.decode(nested))
        assertNotNull(Cbor.decode(nested, CborLimits(maxDepth = 32)))
    }

    /**
     * Byte-Strings trägt das Protokoll seit den Rahmen für den ESP (type espWrite)
     */
    @Test
    fun readsByteStrings() {
        val decoded = Cbor.decode("440088ff47".hexToBytes())
        assertNotNull(decoded)
        val bytes = decoded!!.asBytes()
        assertNotNull("Byte-String erwartet", bytes)
        assertEquals("0088ff47", bytes!!.toHex())
        // Ein Byte-String ist kein Text und keine Zahl
        assertNull(decoded.asLong())
    }

    @Test
    fun byteStringKeepsItsLengthLimit() {
        // Byte-String mit 2561 Byte Länge: über der Vorgabe
        val tooLong = "590a01" + "5a".repeat(2561)
        assertNull(Cbor.decode(tooLong.hexToBytes()))

        val allowed = "590a00" + "5a".repeat(2560)
        assertNotNull(Cbor.decode(allowed.hexToBytes()))
    }
}
