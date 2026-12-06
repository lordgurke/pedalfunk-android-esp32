// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.map

import android.content.Context
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.update
import app.pedalfunk.esp32.BuildConfig
import app.pedalfunk.esp32.service.WarnerHub
import java.io.File
import java.io.IOException
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.Executors

/**
 * Stand der Karten-Verteilung für die Oberfläche
 */
data class MapCatalog(
    // Zuletzt geprüfter Index, null solange keiner geladen wurde
    val index: MapIndex? = null,
    // Dateinamen der heruntergeladenen Regionen
    val installedFiles: Set<String> = emptySet(),
    // Laufende und wartende Downloads: Regions-ID -> bisher geladene Bytes
    val downloading: Map<String, Long> = emptyMap(),
    val refreshing: Boolean = false,
    // Letzter Fehler, null wenn der letzte Vorgang gelang
    val error: MapError? = null,
    /**
     * Alter der gespeicherten Regionsliste in Millisekunden, null solange keine gespeichert ist.
     * Die Oberfläche zeigt es an, damit sichtbar ist, worauf sich die Liste bezieht.
     */
    val indexAgeMillis: Long? = null,
) {
    /** Was von einer Region auf dem Gerät liegt */
    fun installedFileOf(region: MapRegion): String? = installedFiles.firstOrNull { it.startsWith("${region.id}-") }
}

enum class MapError { INDEX_UNREACHABLE, INDEX_INVALID, DOWNLOAD_FAILED, STORAGE }

/**
 * Lädt den Index und Regionskarten im Hintergrund. Prozessweit: Ein Download läuft weiter, wenn die
 * Karten-Seite geschlossen wird, und endet mit dem Prozess – beim nächsten Mal wird er fortgesetzt.
 *
 * **Karten** werden nur auf Wunsch geladen, nie von selbst – sie sind hunderte Megabyte groß. Die
 * **Regionsliste** dagegen erneuert sich von selbst, sobald sie älter als [INDEX_MAX_AGE_DAYS] Tage
 * ist: Sie wiegt wenige Kilobyte, und eine veraltete Liste verschweigt neue Regionen und zeigt
 * falsche Größen.
 */
object MapDownloads {
    /** So lange gilt eine gespeicherte Regionsliste als brauchbar */
    const val INDEX_MAX_AGE_DAYS = 14L
    private const val INDEX_MAX_AGE_MILLIS = INDEX_MAX_AGE_DAYS * 24 * 60 * 60 * 1000

    val catalog = MutableStateFlow(MapCatalog())

    // Ein Download nach dem anderen: schont Verbindung und Akku
    private val executor = Executors.newSingleThreadExecutor()
    private val cancelled = ConcurrentHashMap.newKeySet<String>()
    private val downloader = MapDownloader(BuildConfig.MAPS_BASE_URL)
    @Volatile
    private var initialized = false

    /**
     * Gespeicherten Index und Bestand einlesen – einmal je Prozess
     */
    fun initialize(context: Context) {
        if (initialized) return
        initialized = true
        val appContext = context.applicationContext
        executor.execute {
            val index = MapStore.cachedIndex(appContext)?.let { envelope ->
                try {
                    MapIndex.parse(envelope)
                } catch (error: IOException) {
                    null
                }
            }
            catalog.update {
                it.copy(index = index, installedFiles = MapStore.installedRegionFiles(appContext),
                        indexAgeMillis = MapStore.indexAgeMillis(appContext))
            }
        }
    }

    /**
     * Holt die Regionsliste, wenn keine gespeichert ist oder die gespeicherte zu alt ist.
     *
     * Gedacht für das Öffnen der Kartenseite: Dort will man eine Liste sehen, auf die man sich
     * verlassen kann, ohne an „Liste aktualisieren" denken zu müssen. Ist sie frisch, passiert
     * nichts – und ein laufender Abruf wird nicht verdoppelt.
     */
    fun refreshIndexIfStale(context: Context) {
        val current = catalog.value
        if (current.refreshing) return
        val age = current.indexAgeMillis
        val stale = current.index == null || age == null || age > INDEX_MAX_AGE_MILLIS
        if (!stale) return
        refreshIndex(context)
    }

    /**
     * Index neu vom Server holen. Ein älterer als der gespeicherte wird nicht übernommen.
     */
    fun refreshIndex(context: Context) {
        val appContext = context.applicationContext
        catalog.update { it.copy(refreshing = true, error = null) }
        executor.execute {
            val envelope = try {
                downloader.fetchIndex()
            } catch (error: IOException) {
                catalog.update { it.copy(refreshing = false, error = MapError.INDEX_UNREACHABLE) }
                return@execute
            }
            try {
                val index = MapIndex.parse(envelope)
                val known = catalog.value.index
                // ISO-8601-Zeiten in UTC lassen sich als Text vergleichen
                if (known != null && index.generated < known.generated) throw IOException("Index ist älter als der bekannte")
                MapStore.storeIndex(appContext, envelope)
                catalog.update {
                    it.copy(index = index, refreshing = false,
                            indexAgeMillis = MapStore.indexAgeMillis(appContext))
                }
            } catch (error: IOException) {
                catalog.update { it.copy(refreshing = false, error = MapError.INDEX_INVALID) }
            }
        }
    }

    fun download(context: Context, region: MapRegion) {
        val appContext = context.applicationContext
        if (catalog.value.downloading.containsKey(region.id)) return
        cancelled.remove(region.id)
        catalog.update { it.copy(downloading = it.downloading + (region.id to 0L), error = null) }
        executor.execute {
            var failure: MapError? = null
            try {
                val directory = MapStore.regionsDirectory(appContext).apply { mkdirs() }
                val target = File(directory, region.file + MapStore.PART_SUFFIX)
                var lastReport = 0L
                downloader.fetchRegion(region, target, cancelled = { region.id in cancelled }) { bytes ->
                    // Nicht bei jedem Block die Oberfläche anstoßen
                    if (bytes - lastReport >= PROGRESS_STEP_BYTES || bytes == region.size) {
                        lastReport = bytes
                        catalog.update { it.copy(downloading = it.downloading + (region.id to bytes)) }
                    }
                }
                try {
                    MapStore.installRegion(appContext, target, region)
                } catch (error: IOException) {
                    target.delete()
                    failure = MapError.STORAGE
                }
                WarnerHub.mapRevision.update { it + 1 }
            } catch (error: DownloadCancelledException) {
                // Vom Nutzer gewollt, kein Fehler
            } catch (error: IOException) {
                failure = MapError.DOWNLOAD_FAILED
            }
            catalog.update {
                it.copy(downloading = it.downloading - region.id, installedFiles = MapStore.installedRegionFiles(appContext),
                        error = failure ?: it.error)
            }
        }
    }

    /**
     * Laufenden oder wartenden Download abbrechen; das schon Geladene bleibt für später liegen
     */
    fun cancel(regionId: String) {
        cancelled.add(regionId)
    }

    fun delete(context: Context, region: MapRegion) {
        val appContext = context.applicationContext
        cancel(region.id)
        executor.execute {
            MapStore.deleteRegion(appContext, region.id)
            WarnerHub.mapRevision.update { it + 1 }
            catalog.update { it.copy(installedFiles = MapStore.installedRegionFiles(appContext)) }
        }
    }

    private const val PROGRESS_STEP_BYTES = 256 * 1024
}
