// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.protocol

import java.io.ByteArrayOutputStream

/**
 * Minimaler CBOR-Teil (RFC 8949), passend zu src/protocol/cbor.cpp in its-rx:
 * Integer, Float, Bool, Null, Text, Arrays und Maps mit Integer-Schlüsseln.
 */
sealed class CborValue {
    data class Integer(val value: Long) : CborValue()
    data class Floating(val value: Double) : CborValue()
    data class Bool(val value: Boolean) : CborValue()
    data object Null : CborValue()
    data class Text(val value: String) : CborValue()
    // Rohe Bytes, z.B. ein fertiger Datensatz für den ESP (type espWrite)
    data class Bytes(val value: ByteArray) : CborValue() {
        override fun equals(other: Any?): Boolean = other is Bytes && value.contentEquals(other.value)
        override fun hashCode(): Int = value.contentHashCode()
    }
    data class Array(val items: List<CborValue>) : CborValue()
    data class Map(val entries: kotlin.collections.Map<Long, CborValue>) : CborValue()

    fun asLong(): Long? = (this as? Integer)?.value
    fun asInt(): Int? = asLong()?.let { if (it in Int.MIN_VALUE..Int.MAX_VALUE) it.toInt() else null }
    fun asBoolean(): Boolean? = (this as? Bool)?.value
    fun asBytes(): ByteArray? = (this as? Bytes)?.value
    fun asMap(): kotlin.collections.Map<Long, CborValue>? = (this as? Map)?.entries
    fun asList(): List<CborValue>? = (this as? Array)?.items
}

data class CborLimits(
    val maxDepth: Int = 8,
    val maxItems: Int = 4096,
    val maxTextLength: Int = 256,
    // Byte-Strings dürfen länger sein als Text: ein 802.11-Rahmen samt USB-Rahmung passt hinein
    val maxByteStringLength: Int = 2560,
)

object Cbor {
    /**
     * Dekodiert genau ein Element, das die Eingabe vollständig ausfüllt; bei Fehlern null.
     * Die Daten kommen per Funk – Grenzen werden hart durchgesetzt.
     */
    fun decode(input: ByteArray, limits: CborLimits = CborLimits()): CborValue? =
        try {
            val decoder = Decoder(input, limits)
            val value = decoder.item(0)
            if (decoder.position == input.size) value else null
        } catch (_: CborException) {
            null
        }

    private class CborException : RuntimeException()

    private class Decoder(private val input: ByteArray, private val limits: CborLimits) {
        var position = 0
        private var items = 0

        private fun fail(): Nothing = throw CborException()

        private fun readUnsigned(count: Int): Long {
            if (input.size - position < count) fail()
            var result = 0L
            repeat(count) { result = (result shl 8) or (input[position++].toLong() and 0xFF) }
            return result
        }

        private fun argument(additional: Int): Long = when {
            additional < 24 -> additional.toLong()
            additional == 24 -> readUnsigned(1)
            additional == 25 -> readUnsigned(2)
            additional == 26 -> readUnsigned(4)
            // 8-Byte-Argumente über Long.MAX_VALUE werden negativ -> unten abgelehnt
            additional == 27 -> readUnsigned(8)
            else -> fail()
        }

        fun item(depth: Int): CborValue {
            if (depth > limits.maxDepth || ++items > limits.maxItems || position >= input.size) fail()
            val initial = input[position++].toInt() and 0xFF
            val major = initial ushr 5
            val additional = initial and 0x1F

            if (major == 7) return simple(additional)
            val argument = argument(additional)
            if (argument < 0) fail()

            return when (major) {
                0 -> CborValue.Integer(argument)
                1 -> CborValue.Integer(-1 - argument)
                2 -> {
                    if (argument > limits.maxByteStringLength || input.size - position < argument) fail()
                    val bytes = input.copyOfRange(position, position + argument.toInt())
                    position += argument.toInt()
                    CborValue.Bytes(bytes)
                }
                3 -> {
                    if (argument > limits.maxTextLength || input.size - position < argument) fail()
                    val text = String(input, position, argument.toInt(), Charsets.UTF_8)
                    position += argument.toInt()
                    CborValue.Text(text)
                }
                4 -> {
                    if (argument > limits.maxItems) fail()
                    CborValue.Array(List(argument.toInt()) { item(depth + 1) })
                }
                5 -> {
                    if (argument > limits.maxItems) fail()
                    val entries = LinkedHashMap<Long, CborValue>()
                    repeat(argument.toInt()) {
                        val key = item(depth + 1).asLong() ?: fail()
                        if (entries.put(key, item(depth + 1)) != null) fail()
                    }
                    CborValue.Map(entries)
                }
                else -> fail()
            }
        }

        private fun simple(additional: Int): CborValue = when (additional) {
            20 -> CborValue.Bool(false)
            21 -> CborValue.Bool(true)
            22 -> CborValue.Null
            25 -> CborValue.Floating(halfToDouble(readUnsigned(2).toInt()))
            26 -> CborValue.Floating(java.lang.Float.intBitsToFloat(readUnsigned(4).toInt()).toDouble())
            27 -> CborValue.Floating(java.lang.Double.longBitsToDouble(readUnsigned(8)))
            else -> fail()
        }

        private fun halfToDouble(half: Int): Double {
            val exponent = (half shr 10) and 0x1F
            val mantissa = half and 0x3FF
            val value = when (exponent) {
                0 -> Math.scalb(mantissa.toDouble(), -24)
                31 -> if (mantissa == 0) Double.POSITIVE_INFINITY else Double.NaN
                else -> Math.scalb((mantissa + 1024).toDouble(), exponent - 25)
            }
            return if (half and 0x8000 != 0) -value else value
        }
    }
}

/**
 * CBOR-Encoder mit minimaler Integer-Kodierung (identisch zum Writer in its-rx)
 */
class CborWriter {
    private val output = ByteArrayOutputStream()

    private fun head(majorType: Int, argument: Long) {
        val major = majorType shl 5
        when {
            argument < 24 -> output.write(major or argument.toInt())
            argument <= 0xFF -> { output.write(major or 24); writeBytes(argument, 1) }
            argument <= 0xFFFF -> { output.write(major or 25); writeBytes(argument, 2) }
            argument <= 0xFFFFFFFFL -> { output.write(major or 26); writeBytes(argument, 4) }
            else -> { output.write(major or 27); writeBytes(argument, 8) }
        }
    }

    private fun writeBytes(value: Long, count: Int) {
        for (index in count - 1 downTo 0) {
            output.write(((value ushr (index * 8)) and 0xFF).toInt())
        }
    }

    fun integer(value: Long): CborWriter = apply {
        if (value >= 0) head(0, value) else head(1, -1 - value)
    }

    fun text(value: String): CborWriter = apply {
        val bytes = value.toByteArray(Charsets.UTF_8)
        head(3, bytes.size.toLong())
        output.write(bytes)
    }

    fun beginArray(count: Int): CborWriter = apply { head(4, count.toLong()) }

    fun beginMap(count: Int): CborWriter = apply { head(5, count.toLong()) }

    fun toByteArray(): ByteArray = output.toByteArray()
}
