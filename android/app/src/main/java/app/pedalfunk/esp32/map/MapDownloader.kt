// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.map

import java.io.ByteArrayOutputStream
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.io.InputStream
import java.net.HttpURLConnection
import java.net.URL
import java.security.MessageDigest

/**
 * Der Download wurde vom Nutzer abgebrochen; die angefangene Datei bleibt für das Fortsetzen liegen
 */
class DownloadCancelledException : IOException("abgebrochen")

/**
 * Holt Index und Regionskarten vom Kartenserver (docs/karten-verteilung.md).
 *
 * Kartendateien werden gegen Größe und SHA-256 aus dem geprüften Index geprüft; ein abgebrochener Download
 * wird fortgesetzt (HTTP Range). Blockiert – nicht auf dem Main-Thread aufrufen.
 *
 * @param baseUrl Adresse ohne Schrägstrich am Ende, darunter liegt v2/
 * @param allowHttp nur für Tests gegen einen lokalen Server; im Betrieb ausschließlich HTTPS
 */
class MapDownloader(private val baseUrl: String, allowHttp: Boolean = false) {
    init {
        require(baseUrl.startsWith("https://") || (allowHttp && baseUrl.startsWith("http://"))) { "Kartenserver nur über HTTPS" }
    }

    private fun connect(name: String, resumeAt: Long = 0): HttpURLConnection {
        val connection = URL("$baseUrl/$FORMAT_DIRECTORY/$name").openConnection() as HttpURLConnection
        connection.connectTimeout = CONNECT_TIMEOUT_MS
        connection.readTimeout = READ_TIMEOUT_MS
        // Der Server leitet nicht um; eine Umleitung führte womöglich aus HTTPS oder zu einem anderen Host
        connection.instanceFollowRedirects = false
        connection.setRequestProperty("Accept-Encoding", "identity")
        if (resumeAt > 0) {
            connection.setRequestProperty("Range", "bytes=$resumeAt-")
        }
        return connection
    }

    /**
     * @return Bytes von index.json, ungeprüft – die Signatur prüft MapIndex.parse()
     * @throws IOException bei Netzfehlern, anderem Status als 200 oder einem zu großen Index
     */
    fun fetchIndex(): ByteArray {
        val connection = connect(INDEX_NAME)
        try {
            if (connection.responseCode != HttpURLConnection.HTTP_OK) {
                throw IOException("Kartenserver antwortet mit ${connection.responseCode}")
            }
            val output = ByteArrayOutputStream()
            connection.inputStream.use { input -> copy(input, output::write, MAX_INDEX_SIZE.toLong()) { false } }
            return output.toByteArray()
        } finally {
            connection.disconnect()
        }
    }

    /**
     * Lädt eine Region in die Datei target und setzt dabei einen angefangenen Download fort.
     * Am Ende hat target genau Größe und SHA-256 aus dem Index – sonst wird sie gelöscht und es gibt eine Ausnahme.
     *
     * @param cancelled wird regelmäßig gefragt; true bricht ab (DownloadCancelledException), target bleibt liegen
     * @param progress bisher vorhandene Bytes
     */
    fun fetchRegion(region: MapRegion, target: File, cancelled: () -> Boolean = { false }, progress: (Long) -> Unit = {}) {
        var existing = if (target.isFile) target.length() else 0L
        if (existing >= region.size) {
            // Mehr als erwartet kann nur Müll sein; genau so viel wird unten nur noch geprüft
            if (existing > region.size) {
                target.delete()
                existing = 0
            }
        }
        if (existing < region.size) {
            val connection = connect(region.file, existing)
            try {
                val status = connection.responseCode
                val resumed = existing > 0 && status == HttpURLConnection.HTTP_PARTIAL
                    && connection.getHeaderField("Content-Range")?.startsWith("bytes $existing-") == true
                if (!resumed && status != HttpURLConnection.HTTP_OK) {
                    throw IOException("Kartenserver antwortet mit $status")
                }
                // Kein Fortsetzen möglich (oder nicht verlangt): von vorn
                if (!resumed) existing = 0
                FileOutputStream(target, resumed).use { output ->
                    var written = existing
                    progress(written)
                    connection.inputStream.use { input ->
                        copy(input, { buffer, offset, length ->
                            output.write(buffer, offset, length)
                            written += length
                            progress(written)
                        }, region.size - existing, cancelled)
                    }
                }
            } finally {
                connection.disconnect()
            }
        }
        if (target.length() != region.size || sha256(target) != region.sha256) {
            target.delete()
            throw IOException("Heruntergeladene Karte passt nicht zum Index")
        }
    }

    /**
     * @param limit mehr als so viele Bytes sind ein Fehler (der Server liefert etwas anderes als angekündigt)
     */
    private fun copy(input: InputStream, write: (ByteArray, Int, Int) -> Unit, limit: Long, cancelled: () -> Boolean) {
        val buffer = ByteArray(64 * 1024)
        var total = 0L
        while (true) {
            if (cancelled()) throw DownloadCancelledException()
            val read = input.read(buffer)
            if (read < 0) return
            total += read
            if (total > limit) throw IOException("Kartenserver liefert mehr als angekündigt")
            write(buffer, 0, read)
        }
    }

    private fun sha256(file: File): String {
        val digest = MessageDigest.getInstance("SHA-256")
        file.inputStream().use { input ->
            val buffer = ByteArray(64 * 1024)
            while (true) {
                val read = input.read(buffer)
                if (read < 0) break
                digest.update(buffer, 0, read)
            }
        }
        return digest.digest().joinToString("") { "%02x".format(it) }
    }

    companion object {
        private const val FORMAT_DIRECTORY = "v2"
        private const val INDEX_NAME = "index.json"
        // Der Index für 52 Regionen hat 16 KB
        private const val MAX_INDEX_SIZE = 1024 * 1024
        private const val CONNECT_TIMEOUT_MS = 15_000
        private const val READ_TIMEOUT_MS = 30_000
    }
}
