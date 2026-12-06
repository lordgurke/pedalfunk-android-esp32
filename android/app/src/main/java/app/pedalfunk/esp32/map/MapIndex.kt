// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.map

import org.json.JSONException
import org.json.JSONObject
import java.io.IOException
import java.security.MessageDigest
import java.util.Base64

/**
 * Öffentliche Schlüssel, deren Signatur unter dem Karten-Index die App annimmt (Ed25519, 32 Byte, base64).
 * Der private Teil liegt beim Kartenbau (docs/karten-verteilung.md). Ein weiterer Eintrag hier macht einen
 * Reserveschlüssel gültig.
 */
object MapTrust {
    val PUBLIC_KEYS: List<ByteArray> = listOf(
        "jt7bexG7lOTaEy1LJ/L55Lx1QdBlQw67rEeh70zT+G8=",
    ).map { Base64.getDecoder().decode(it) }
}

/**
 * Eine Region aus dem Index
 */
data class MapRegion(
    // ISO 3166-2, z.B. "DE-NW"; "LI" für Liechtenstein
    val id: String,
    val name: String,
    val country: String,
    // Dateiname auf dem Server und in der App: <id>-<erste 16 Stellen des SHA-256>.cbrm
    val file: String,
    val size: Long,
    val sha256: String,
    // Zählt je Region bei jeder Änderung hoch; nur zur Anzeige
    val serial: Int,
    val osmTimestamp: String,
)

/**
 * Geprüfter Inhalt des Karten-Index (<Server>/v2/index.json)
 */
data class MapIndex(
    // Erzeugt am (ISO 8601, UTC)
    val generated: String,
    val attribution: String,
    val regions: List<MapRegion>,
) {
    companion object {
        private const val SUPPORTED_SCHEMA = 1
        private const val SUPPORTED_FORMAT = "CBRM2"
        private const val MAX_REGIONS = 500
        // Größte Region im DACH-Gebiet: 48 MB
        private const val MAX_REGION_SIZE = 512L * 1024 * 1024
        private val REGION_ID = Regex("[A-Z]{2}(-[A-Z0-9]{1,3})?")
        private val SHA256 = Regex("[0-9a-f]{64}")

        /**
         * Kurzname eines Schlüssels wie im Feld "keyId" des Umschlags
         */
        fun keyId(publicKey: ByteArray): String =
            MessageDigest.getInstance("SHA-256").digest(publicKey).take(8).joinToString("") { "%02x".format(it) }

        /**
         * Prüft die Signatur und liest danach den Inhalt. Der Index kommt aus dem Netz: Jedes Feld wird geprüft,
         * bevor ihm ein Dateiname oder eine Größe geglaubt wird.
         *
         * @param envelope Bytes der Datei index.json: {"keyId", "signature", "payload"}
         * @throws IOException bei falscher Signatur, fremdem Schlüssel oder unbrauchbarem Inhalt
         */
        fun parse(envelope: ByteArray, trustedKeys: List<ByteArray> = MapTrust.PUBLIC_KEYS): MapIndex {
            try {
                val json = JSONObject(String(envelope, Charsets.UTF_8))
                val payloadText = json.getString("payload")
                val signature = try {
                    Base64.getDecoder().decode(json.getString("signature"))
                } catch (error: IllegalArgumentException) {
                    throw IOException("Signatur des Karten-Index ist unlesbar")
                }
                // Signiert sind genau die Bytes der Zeichenkette "payload"
                val signedBytes = payloadText.toByteArray(Charsets.UTF_8)
                if (trustedKeys.none { Ed25519.verify(it, signedBytes, signature) }) {
                    throw IOException("Signatur des Karten-Index ist ungültig")
                }
                return read(JSONObject(payloadText))
            } catch (error: JSONException) {
                throw IOException("Karten-Index ist unlesbar", error)
            }
        }

        private fun read(payload: JSONObject): MapIndex {
            if (payload.getInt("schema") != SUPPORTED_SCHEMA || payload.getString("format") != SUPPORTED_FORMAT) {
                throw IOException("Karten-Index hat ein Format, das diese Version der App nicht kennt")
            }
            val entries = payload.getJSONArray("regions")
            if (entries.length() > MAX_REGIONS) throw IOException("Karten-Index nennt zu viele Regionen")
            val regions = (0 until entries.length()).map { iFor1 ->
                val entry = entries.getJSONObject(iFor1)
                val id = entry.getString("id")
                val sha256 = entry.getString("sha256")
                val file = entry.getString("file")
                val size = entry.getLong("size")
                // Der Dateiname wird Teil einer Adresse und eines Pfads: nur genau die erwartete Form
                if (!REGION_ID.matches(id) || !SHA256.matches(sha256) || file != "$id-${sha256.take(16)}.cbrm"
                    || size <= 0 || size > MAX_REGION_SIZE
                ) {
                    throw IOException("Karten-Index enthält einen ungültigen Eintrag")
                }
                MapRegion(
                    id = id,
                    name = entry.getString("name").take(80),
                    country = entry.optString("country").take(2),
                    file = file,
                    size = size,
                    sha256 = sha256,
                    serial = entry.optInt("serial"),
                    osmTimestamp = entry.optString("osmTimestamp").take(40),
                )
            }
            if (regions.map { it.id }.toSet().size != regions.size) throw IOException("Karten-Index nennt eine Region doppelt")
            return MapIndex(
                generated = payload.getString("generated").take(40),
                attribution = payload.optString("attribution").take(200),
                regions = regions,
            )
        }
    }
}
