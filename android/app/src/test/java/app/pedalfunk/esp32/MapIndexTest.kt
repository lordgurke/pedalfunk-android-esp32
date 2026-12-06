// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.map.Ed25519
import app.pedalfunk.esp32.map.MapIndex
import app.pedalfunk.esp32.map.MapTrust
import app.pedalfunk.esp32.protocol.hexToBytes
import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.IOException
import java.security.KeyPair
import java.security.KeyPairGenerator
import java.security.Signature
import java.util.Base64
import java.util.Random

class MapIndexTest {
    private fun fixture(): ByteArray = javaClass.classLoader!!.getResourceAsStream("map-index-2026-10-11.json")!!.readBytes()

    /** Roher öffentlicher Schlüssel: die letzten 32 Byte der X.509-Form */
    private fun rawPublicKey(pair: KeyPair): ByteArray = pair.public.encoded.takeLast(32).toByteArray()

    private fun sign(pair: KeyPair, message: ByteArray): ByteArray =
        Signature.getInstance("Ed25519").apply { initSign(pair.private); update(message) }.sign()

    private fun envelope(pair: KeyPair, payload: String): ByteArray = JSONObject()
        .put("keyId", MapIndex.keyId(rawPublicKey(pair)))
        .put("signature", Base64.getEncoder().encodeToString(sign(pair, payload.toByteArray())))
        .put("payload", payload)
        .toString().toByteArray()

    private fun payload(vararg regions: JSONObject, format: String = "CBRM2", schema: Int = 1): String = JSONObject()
        .put("schema", schema).put("generated", "2026-10-11T13:17:03Z").put("attribution", "© OpenStreetMap-Mitwirkende")
        .put("format", format).put("zoom", 14).put("regions", JSONArray(regions.toList()))
        .toString()

    private fun region(id: String = "DE-NW", sha256: String = "ab".repeat(32), file: String? = null, size: Long = 1000): JSONObject =
        JSONObject().put("id", id).put("name", "Nordrhein-Westfalen").put("country", "DE")
            .put("file", file ?: "$id-${sha256.take(16)}.cbrm").put("size", size).put("sha256", sha256)
            .put("serial", 3).put("osmTimestamp", "2026-10-09T20:21:04Z")

    @Test
    fun rfc8032TestVector() {
        // RFC 8032, Abschnitt 7.1, Test 1: leere Nachricht
        val publicKey = "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a".hexToBytes()
        val signature = ("e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155" +
            "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b").hexToBytes()
        assertTrue(Ed25519.verify(publicKey, ByteArray(0), signature))
        assertFalse(Ed25519.verify(publicKey, byteArrayOf(0), signature))
    }

    @Test
    fun agreesWithTheJdkImplementation() {
        val random = Random(4711)
        val generator = KeyPairGenerator.getInstance("Ed25519")
        repeat(12) { round ->
            val pair = generator.generateKeyPair()
            val message = ByteArray(round * 37).also(random::nextBytes)
            val signature = sign(pair, message)
            val key = rawPublicKey(pair)
            assertTrue("Runde $round", Ed25519.verify(key, message, signature))

            // Jede Veränderung an Nachricht, Signatur oder Schlüssel muss auffallen
            if (message.isNotEmpty()) {
                assertFalse(Ed25519.verify(key, message.copyOf().also { it[0] = (it[0] + 1).toByte() }, signature))
            }
            for (position in listOf(0, 31, 32, 63)) {
                val damaged = signature.copyOf().also { it[position] = (it[position].toInt() xor 0x01).toByte() }
                assertFalse("Runde $round, Byte $position", Ed25519.verify(key, message, damaged))
            }
            assertFalse(Ed25519.verify(rawPublicKey(generator.generateKeyPair()), message, signature))
        }
    }

    @Test
    fun rejectsMalformedInputWithoutThrowing() {
        val pair = KeyPairGenerator.getInstance("Ed25519").generateKeyPair()
        val message = "Karte".toByteArray()
        val signature = sign(pair, message)
        val key = rawPublicKey(pair)
        assertFalse(Ed25519.verify(key.copyOf(31), message, signature))
        assertFalse(Ed25519.verify(key, message, signature.copyOf(63)))
        assertFalse(Ed25519.verify(key, message, ByteArray(64)))
        // S außerhalb des gültigen Bereichs (alle Bits gesetzt)
        assertFalse(Ed25519.verify(key, message, signature.copyOf().also { it.fill(0xFF.toByte(), 32, 64) }))
        // y außerhalb des Körpers: kein gültiger Punkt
        assertFalse(Ed25519.verify(ByteArray(32) { 0xFF.toByte() }, message, signature))
    }

    @Test
    fun acceptsTheIndexPublishedByTheMapServer() {
        // Vom Kartenbau (Python, OpenSSL) signiert und am 2026-10-11 von mapdownload.pedalfunk.app geladen
        val index = MapIndex.parse(fixture())
        assertEquals("2026-10-11T13:17:03Z", index.generated)
        assertEquals(52, index.regions.size)
        assertTrue(index.attribution.contains("OpenStreetMap"))

        val burgenland = index.regions.first()
        assertEquals("AT-1", burgenland.id)
        assertEquals("Burgenland", burgenland.name)
        assertEquals("AT", burgenland.country)
        assertEquals("AT-1-3585dd2bca9c52fa.cbrm", burgenland.file)
        assertEquals(1929185L, burgenland.size)
        assertEquals(setOf("AT", "CH", "DE", "LI"), index.regions.map { it.country }.toSet())
        assertEquals("e6f02c24642e1d00", MapIndex.keyId(MapTrust.PUBLIC_KEYS.single()))
    }

    @Test
    fun rejectsTamperedOrForeignIndex() {
        val original = JSONObject(String(fixture()))
        // Ein Zeichen im Inhalt geändert
        val tampered = JSONObject(original.toString())
            .put("payload", original.getString("payload").replace("Burgenland", "Burgenlanb"))
        assertThrows(IOException::class.java) { MapIndex.parse(tampered.toString().toByteArray()) }

        // Gültig signiert, aber mit einem Schlüssel, dem die App nicht vertraut
        val stranger = KeyPairGenerator.getInstance("Ed25519").generateKeyPair()
        assertThrows(IOException::class.java) { MapIndex.parse(envelope(stranger, payload(region()))) }

        for (broken in listOf("", "kein JSON", "{}", """{"payload":"{}","signature":"kein base64!"}""")) {
            assertThrows(IOException::class.java) { MapIndex.parse(broken.toByteArray()) }
        }
    }

    @Test
    fun acceptsAnyOfTheTrustedKeys() {
        val active = KeyPairGenerator.getInstance("Ed25519").generateKeyPair()
        val reserve = KeyPairGenerator.getInstance("Ed25519").generateKeyPair()
        val trusted = listOf(rawPublicKey(active), rawPublicKey(reserve))
        assertEquals(1, MapIndex.parse(envelope(active, payload(region())), trusted).regions.size)
        assertEquals(1, MapIndex.parse(envelope(reserve, payload(region())), trusted).regions.size)
    }

    @Test
    fun rejectsEntriesThatCouldLeadSomewhereElse() {
        val pair = KeyPairGenerator.getInstance("Ed25519").generateKeyPair()
        val trusted = listOf(rawPublicKey(pair))
        fun rejected(payloadText: String) =
            assertThrows(IOException::class.java) { MapIndex.parse(envelope(pair, payloadText), trusted) }

        // Auch ein gültig signierter Index darf keinen Pfad und keine fremde Adresse einschleusen
        rejected(payload(region(file = "../../databases/settings")))
        rejected(payload(region(file = "DE-NW-0000000000000000.cbrm")))
        rejected(payload(region(id = "de-nw")))
        rejected(payload(region(sha256 = "kurz")))
        rejected(payload(region(size = 0)))
        rejected(payload(region(size = 5L * 1024 * 1024 * 1024)))
        rejected(payload(region(), region()))
        rejected(payload(region(), format = "CBRM3"))
        rejected(payload(region(), schema = 2))
    }
}
