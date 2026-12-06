// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.protocol

import javax.crypto.Mac
import javax.crypto.spec.SecretKeySpec

/**
 * Antwort auf die Challenge von its-rx: HMAC-SHA256(PSK, Challenge)
 */
object ChallengeResponse {
    const val CHALLENGE_SIZE = 16

    fun respond(psk: ByteArray, challenge: ByteArray): ByteArray {
        require(challenge.size == CHALLENGE_SIZE) { "Challenge hat ${challenge.size} statt $CHALLENGE_SIZE Byte" }
        val mac = Mac.getInstance("HmacSHA256")
        mac.init(SecretKeySpec(psk, "HmacSHA256"))
        return mac.doFinal(challenge)
    }
}

fun String.hexToBytes(): ByteArray {
    val clean = filterNot { it.isWhitespace() }
    require(clean.length % 2 == 0) { "Hex-String mit ungerader Länge" }
    return ByteArray(clean.length / 2) { index -> clean.substring(index * 2, index * 2 + 2).toInt(16).toByte() }
}

fun ByteArray.toHex(): String = joinToString("") { "%02x".format(it.toInt() and 0xFF) }
