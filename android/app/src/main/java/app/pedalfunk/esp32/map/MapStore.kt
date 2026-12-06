// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.map

import android.content.Context
import android.net.Uri
import android.webkit.WebResourceResponse
import androidx.webkit.WebViewAssetLoader
import java.io.ByteArrayInputStream
import java.io.File
import java.io.IOException

/**
 * Hält die Offline-Karten im App-Speicher und liefert ihre Kacheln an die Anzeige:
 * eine von Hand geladene Datei und die heruntergeladenen Regionen (docs/karten-verteilung.md).
 * Die von Hand geladene Datei hat Vorrang.
 */
object MapStore {
    private const val DIRECTORY = "map"
    private const val FILE_NAME = "roads.cbrm"
    private const val IMPORT_NAME = "roads.cbrm.import"
    private const val REGIONS_DIRECTORY = "regions"
    private const val INDEX_NAME = "index.json"
    const val PART_SUFFIX = ".part"
    // <Region>-<erste 16 Stellen des SHA-256>.cbrm, wie der Index sie nennt
    private val REGION_FILE = Regex("[A-Z]{2}(-[A-Z0-9]{1,3})?-[0-9a-f]{16}\\.cbrm")

    private var maps: MapSet? = null

    // Von Hand importierte Karte; liest auch die native Engine (ESP32 am USB)
    fun manualFile(context: Context) = File(File(context.filesDir, DIRECTORY), FILE_NAME)

    fun regionsDirectory(context: Context): File = File(File(context.filesDir, DIRECTORY), REGIONS_DIRECTORY)

    /**
     * Öffnet alle vorhandenen Karten; beschädigte Dateien zählen wie "nicht vorhanden"
     *
     * @return null ohne Karte
     */
    @Synchronized
    fun open(context: Context): MapSet? {
        maps?.let { return it }
        val candidates = listOf(manualFile(context)) + regionFiles(context).sortedBy { it.name }
        maps = MapSet.of(candidates.filter { it.isFile }.mapNotNull { file ->
            try {
                RoadMapFile.open(file)
            } catch (error: IOException) {
                null
            }
        })
        return maps
    }

    /**
     * Nach jeder Änderung am Bestand: Die Karten werden beim nächsten Zugriff neu geöffnet
     */
    @Synchronized
    private fun reset() {
        maps?.close()
        maps = null
    }

    @Synchronized
    fun hasManualMap(context: Context): Boolean = manualFile(context).isFile

    /**
     * Irgendeine Karte da – einzeln importiert oder als Region geladen?
     */
    fun hasAnyMap(context: Context): Boolean = hasManualMap(context) || regionFiles(context).isNotEmpty()

    /**
     * Kopiert die gewählte Datei in den App-Speicher. Die bisherige Karte bleibt erhalten, wenn die neue ungültig ist.
     *
     * @return Anzahl der Kacheln
     * @throws IOException wenn die Datei nicht lesbar oder keine gültige Karte ist
     */
    @Synchronized
    fun import(context: Context, source: Uri): Int {
        val directory = File(context.filesDir, DIRECTORY).apply { mkdirs() }
        val incoming = File(directory, IMPORT_NAME)
        try {
            val input = context.contentResolver.openInputStream(source) ?: throw IOException("Datei nicht lesbar")
            input.use { stream -> incoming.outputStream().use { stream.copyTo(it) } }
            // Erst prüfen, dann die alte Karte ersetzen
            val tiles = RoadMapFile.open(incoming).use { it.tileCount }
            reset()
            if (!incoming.renameTo(manualFile(context))) throw IOException("Karte konnte nicht gespeichert werden")
            return tiles
        } finally {
            incoming.delete()
        }
    }

    /**
     * Löscht die von Hand geladene Karte; heruntergeladene Regionen bleiben
     */
    @Synchronized
    fun delete(context: Context) {
        reset()
        manualFile(context).delete()
    }

    private fun regionFiles(context: Context): List<File> =
        regionsDirectory(context).listFiles { file -> file.isFile && REGION_FILE.matches(file.name) }?.toList() ?: emptyList()

    /**
     * @return Dateinamen der heruntergeladenen Regionen
     */
    @Synchronized
    fun installedRegionFiles(context: Context): Set<String> = regionFiles(context).map { it.name }.toSet()

    /**
     * Übernimmt eine fertig heruntergeladene und bereits gegen den Index geprüfte Region. Ältere Fassungen
     * derselben Region werden gelöscht.
     *
     * @param downloaded die Datei im Regionen-Verzeichnis, unter ihrem vorläufigen Namen
     * @throws IOException wenn sie keine lesbare Karte ist oder sich nicht übernehmen lässt
     */
    @Synchronized
    fun installRegion(context: Context, downloaded: File, region: MapRegion) {
        if (!REGION_FILE.matches(region.file)) throw IOException("unerwarteter Dateiname")
        RoadMapFile.open(downloaded).close()
        reset()
        if (!downloaded.renameTo(File(regionsDirectory(context), region.file))) {
            throw IOException("Karte konnte nicht gespeichert werden")
        }
        regionFiles(context).filter { it.name != region.file && it.name.startsWith("${region.id}-") }.forEach(File::delete)
    }

    /**
     * Löscht alle heruntergeladenen Fassungen einer Region samt angefangenem Download
     */
    @Synchronized
    fun deleteRegion(context: Context, regionId: String) {
        reset()
        regionsDirectory(context).listFiles { file -> file.isFile && file.name.startsWith("$regionId-") }?.forEach(File::delete)
    }

    /**
     * Zuletzt geprüfter Index, so wie er vom Server kam – geprüft wird beim Lesen erneut
     */
    /**
     * Wie alt die gespeicherte Regionsliste ist, in Millisekunden.
     *
     * Gemessen wird, wann wir sie geholt haben, nicht wann der Server sie erzeugt hat: Gefragt ist,
     * ob wir lange nicht nachgesehen haben. Ein Server, der monatelang denselben Index ausliefert,
     * soll keine Dauerschleife auslösen.
     *
     * @return null, wenn keine Liste gespeichert ist
     */
    fun indexAgeMillis(context: Context, now: Long = System.currentTimeMillis()): Long? {
        val file = File(regionsDirectory(context), INDEX_NAME).takeIf { it.isFile } ?: return null
        val fetched = file.lastModified().takeIf { it > 0 } ?: return null
        // Eine in der Zukunft liegende Dateizeit (verstellte Uhr) gilt als frisch, nicht als alt
        return (now - fetched).coerceAtLeast(0)
    }

    fun cachedIndex(context: Context): ByteArray? = try {
        File(regionsDirectory(context), INDEX_NAME).takeIf { it.isFile }?.readBytes()
    } catch (error: IOException) {
        null
    }

    fun storeIndex(context: Context, envelope: ByteArray) {
        val directory = regionsDirectory(context).apply { mkdirs() }
        val incoming = File(directory, INDEX_NAME + PART_SUFFIX)
        incoming.writeBytes(envelope)
        if (!incoming.renameTo(File(directory, INDEX_NAME))) throw IOException("Index konnte nicht gespeichert werden")
    }

    /**
     * Liefert Kacheln unter /map/<zoom>/<x>/<y> an die WebView. Unbekanntes wird mit 404 beantwortet –
     * nie mit einem Durchgriff aufs Dateisystem.
     */
    class TileHandler(private val context: Context) : WebViewAssetLoader.PathHandler {
        override fun handle(path: String): WebResourceResponse {
            val tile = TILE_PATH.matchEntire(path)?.let { match ->
                val (zoom, x, y) = match.destructured
                val roadMaps = open(context)
                if (roadMaps == null || zoom.toInt() != roadMaps.zoom) null else roadMaps.readTile(x.toInt(), y.toInt())
            }
            return if (tile != null) {
                WebResourceResponse("application/octet-stream", null, ByteArrayInputStream(tile))
            } else {
                WebResourceResponse("text/plain", "utf-8", 404, "Not Found", emptyMap(), ByteArrayInputStream(ByteArray(0)))
            }
        }

        companion object {
            // Höchstens sieben Ziffern: reicht bis Zoom 20 und läuft nicht über
            private val TILE_PATH = Regex("""(\d{1,2})/(\d{1,7})/(\d{1,7})""")
        }
    }
}
