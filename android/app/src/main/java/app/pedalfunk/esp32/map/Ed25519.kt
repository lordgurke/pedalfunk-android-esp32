// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.map

import java.math.BigInteger
import java.security.MessageDigest

/**
 * Prüft Ed25519-Signaturen (RFC 8032, Abschnitt 5.1.7) – nur prüfen, nicht signieren.
 *
 * Eigene Umsetzung statt der Plattform: Ob Android den Algorithmus über die Java-Schnittstellen anbietet, hängt
 * von Version und Hersteller ab, und davon soll nicht abhängen, ob die App Karten annimmt. Hier geht es nur um
 * öffentliche Daten (Schlüssel, Signatur, Nachricht), Laufzeit-Seitenkanäle spielen deshalb keine Rolle;
 * gerechnet wird schlicht mit BigInteger. Eine Prüfung dauert Millisekunden bis wenige zehn.
 *
 * Abgesichert durch Tests gegen die Umsetzung des JDK und gegen einen Index, den der Kartenbau (Python,
 * OpenSSL) signiert hat.
 */
object Ed25519 {
    const val PUBLIC_KEY_SIZE = 32
    const val SIGNATURE_SIZE = 64

    private val P: BigInteger = BigInteger.TWO.pow(255) - BigInteger.valueOf(19)
    // Ordnung der Untergruppe
    private val L: BigInteger = BigInteger.TWO.pow(252) + BigInteger("27742317777372353535851937790883648493")
    private val D: BigInteger = (-BigInteger.valueOf(121665) * BigInteger.valueOf(121666).modInverse(P)).mod(P)
    // Wurzel aus -1
    private val SQRT_MINUS_ONE: BigInteger = BigInteger.TWO.modPow((P - BigInteger.ONE) / BigInteger.valueOf(4), P)
    private val BASE_Y: BigInteger = (BigInteger.valueOf(4) * BigInteger.valueOf(5).modInverse(P)).mod(P)
    private val BASE: Point = Point(recoverX(BASE_Y, false)!!, BASE_Y)
    private val NEUTRAL = Point(BigInteger.ZERO, BigInteger.ONE)

    private data class Point(val x: BigInteger, val y: BigInteger)

    /**
     * @return true nur, wenn die Signatur zu Nachricht und Schlüssel passt. Falsche Längen und ungültige
     *         Kodierungen ergeben false, keine Ausnahme.
     */
    fun verify(publicKey: ByteArray, message: ByteArray, signature: ByteArray): Boolean {
        if (publicKey.size != PUBLIC_KEY_SIZE || signature.size != SIGNATURE_SIZE) return false
        val keyPoint = decodePoint(publicKey) ?: return false
        val encodedR = signature.copyOfRange(0, 32)
        val pointR = decodePoint(encodedR) ?: return false
        val s = littleEndian(signature.copyOfRange(32, 64))
        // Ohne diese Grenze gäbe es zu jeder Signatur weitere gültige
        if (s >= L) return false

        val digest = MessageDigest.getInstance("SHA-512")
        digest.update(encodedR)
        digest.update(publicKey)
        digest.update(message)
        val k = littleEndian(digest.digest()).mod(L)

        return multiply(s, BASE) == add(pointR, multiply(k, keyPoint))
    }

    private fun littleEndian(bytes: ByteArray): BigInteger = BigInteger(1, bytes.reversedArray())

    /**
     * Punkt aus 32 Byte: y in den unteren 255 Bit, im obersten Bit das Vorzeichen von x
     */
    private fun decodePoint(encoded: ByteArray): Point? {
        val negative = (encoded[31].toInt() and 0x80) != 0
        val yBytes = encoded.copyOf()
        yBytes[31] = (yBytes[31].toInt() and 0x7F).toByte()
        val y = littleEndian(yBytes)
        if (y >= P) return null
        val x = recoverX(y, negative) ?: return null
        return Point(x, y)
    }

    /**
     * x aus der Kurvengleichung -x² + y² = 1 + d·x²·y²
     */
    private fun recoverX(y: BigInteger, negative: Boolean): BigInteger? {
        val ySquared = y * y
        val u = (ySquared - BigInteger.ONE).mod(P)
        val v = (D * ySquared + BigInteger.ONE).mod(P)
        var x = (u * v.modInverse(P)).mod(P).modPow((P + BigInteger.valueOf(3)) / BigInteger.valueOf(8), P)
        if ((v * x * x - u).mod(P).signum() != 0) {
            x = (x * SQRT_MINUS_ONE).mod(P)
        }
        // Kein Punkt der Kurve
        if ((v * x * x - u).mod(P).signum() != 0) return null
        if (x.signum() == 0 && negative) return null
        return if (x.testBit(0) != negative) P - x else x
    }

    private fun add(a: Point, b: Point): Point {
        val product = (D * a.x * b.x % P * a.y * b.y).mod(P)
        val x = ((a.x * b.y + b.x * a.y) % P * (BigInteger.ONE + product).modInverse(P)).mod(P)
        val y = ((a.y * b.y + a.x * b.x) % P * (BigInteger.ONE - product).mod(P).modInverse(P)).mod(P)
        return Point(x, y)
    }

    private fun multiply(scalar: BigInteger, point: Point): Point {
        var result = NEUTRAL
        for (iFor1 in scalar.bitLength() - 1 downTo 0) {
            result = add(result, result)
            if (scalar.testBit(iFor1)) {
                result = add(result, point)
            }
        }
        return result
    }
}
