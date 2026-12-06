// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.ui

import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.net.ConnectivityManager
import android.os.Bundle
import android.view.View
import android.widget.Button
import android.widget.LinearLayout
import android.widget.Switch
import android.widget.TextView
import android.widget.Toast
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import app.pedalfunk.esp32.R
import app.pedalfunk.esp32.map.MapCatalog
import app.pedalfunk.esp32.map.MapDownloads
import app.pedalfunk.esp32.map.MapError
import app.pedalfunk.esp32.map.MapIndex
import app.pedalfunk.esp32.map.MapRegion
import app.pedalfunk.esp32.map.MapStore
import app.pedalfunk.esp32.protocol.StatusMessage
import app.pedalfunk.esp32.service.WarnerHub
import app.pedalfunk.esp32.settings.AppSettings
import java.io.IOException
import java.util.Locale

/**
 * Karten: Stand der geladenen Karten, aus Datei laden, Regionen vom Kartenserver laden und löschen,
 * Karten der App (docs/karten-verteilung.md). Die Engine liest sie aus dem Verzeichnis der App.
 */
class MapsActivity : Activity() {
    private var scope: CoroutineScope? = null
    // Liste in diesem Besuch schon angefordert? Verhindert Wiederholungen nach einem Fehlschlag
    private var indexRequested = false
    private lateinit var manualStatus: TextView
    private lateinit var indexStatus: TextView
    private lateinit var regionList: LinearLayout
    private lateinit var attribution: TextView
    // Zeilen der Regionen, aufgebaut für genau diesen Index
    private var shownIndex: MapIndex? = null
    private val regionRows = mutableMapOf<String, View>()
    // Regionskarten, die der verbundene Warner geladen hat (Dateinamen ohne ".cbrm")

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_maps)

        manualStatus = findViewById(R.id.maps_manual_status)
        indexStatus = findViewById(R.id.maps_index_status)
        regionList = findViewById(R.id.maps_regions)
        attribution = findViewById(R.id.maps_attribution)

        findViewById<Button>(R.id.map_import).setOnClickListener {
            // Systemdialog: die App braucht dafür keine Speicher-Berechtigung
            startActivityForResult(
                Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"),
                REQUEST_IMPORT_MAP,
            )
        }
        findViewById<Button>(R.id.map_delete).setOnClickListener {
            MapStore.delete(this)
            WarnerHub.mapRevision.value += 1
        }
        findViewById<Button>(R.id.maps_refresh).setOnClickListener { MapDownloads.refreshIndex(this) }
        findViewById<Button>(R.id.button_back).setOnClickListener { finish() }

        MapDownloads.initialize(this)
    }

    override fun onStart() {
        super.onStart()
        val activityScope = CoroutineScope(SupervisorJob() + Dispatchers.Main)
        scope = activityScope
        activityScope.launch {
            MapDownloads.catalog.collect { catalog ->
                showCatalog(catalog)
                /*
                 * Ohne Liste gäbe es hier nichts zu sehen, und mit einer alten stünden falsche
                 * Größen und fehlende Regionen darin – man müsste erst "Aktualisieren" drücken.
                 * Einmal je Besuch, und nur wenn kein Abruf läuft oder schon gescheitert ist –
                 * sonst liefe es nach einem Fehler in einer Schleife.
                 */
                if (!indexRequested && !catalog.refreshing && catalog.error == null) {
                    indexRequested = true
                    MapDownloads.refreshIndexIfStale(this@MapsActivity)
                }
            }
        }
        // Import, Löschen und fertige Downloads ändern den Bestand der eigenen Datei
        activityScope.launch {
            WarnerHub.mapRevision.collect {
                val present = withContext(Dispatchers.IO) { MapStore.hasManualMap(this@MapsActivity) }
                manualStatus.setText(if (present) R.string.maps_manual_present else R.string.maps_manual_none)
            }
        }
    }

    override fun onStop() {
        scope?.cancel()
        scope = null
        super.onStop()
    }

    /**
     * Öffnen der Karten liest deren Index von der Platte – nicht auf dem Main-Thread
     */

    private fun showCatalog(catalog: MapCatalog) {
        val index = catalog.index
        indexStatus.text = when {
            catalog.refreshing -> getString(R.string.maps_index_loading)
            catalog.error != null -> getString(
                when (catalog.error) {
                    MapError.INDEX_UNREACHABLE -> R.string.maps_error_unreachable
                    MapError.INDEX_INVALID -> R.string.maps_error_invalid
                    MapError.DOWNLOAD_FAILED -> R.string.maps_error_download
                    MapError.STORAGE -> R.string.maps_error_storage
                }
            )
            index == null -> getString(R.string.maps_index_none)
            // Datum ohne Uhrzeit genügt: "2026-10-11T13:17:03Z"
            else -> getString(R.string.maps_index_present, index.generated.take(10), index.regions.size) +
                " " + describeIndexAge(catalog.indexAgeMillis)
        }
        attribution.text = index?.attribution.orEmpty()

        if (index != shownIndex) {
            shownIndex = index
            buildRegionRows(index)
        }
        index?.regions?.forEach { region -> regionRows[region.id]?.let { showRegion(it, region, catalog) } }
    }

    /**
     * Wann die Liste zuletzt geholt wurde. Ab [MapDownloads.INDEX_MAX_AGE_DAYS] Tagen erneuert sie
     * sich von selbst – dann steht das auch da, damit der Abruf nicht unerklärt erscheint.
     */
    private fun describeIndexAge(ageMillis: Long?): String {
        if (ageMillis == null) return ""
        val days = ageMillis / (24 * 60 * 60 * 1000)
        return when {
            days <= 0 -> getString(R.string.maps_index_checked_today)
            days > MapDownloads.INDEX_MAX_AGE_DAYS -> getString(R.string.maps_index_checked_stale, days)
            else -> getString(R.string.maps_index_checked_days, days)
        }
    }

    /**
     * Je Staat eine Überschrift, darunter die Regionen nach Namen
     */
    private fun buildRegionRows(index: MapIndex?) {
        regionList.removeAllViews()
        regionRows.clear()
        if (index == null) return
        val countries = listOf("DE" to R.string.maps_country_de, "AT" to R.string.maps_country_at,
                               "CH" to R.string.maps_country_ch, "LI" to R.string.maps_country_li)
        val known = countries.map { it.first }.toSet()
        // Staaten, die diese Version der App nicht kennt, erscheinen unter ihrem Kürzel
        val groups = countries.map { (code, label) -> getString(label) to index.regions.filter { it.country == code } } +
            index.regions.filter { it.country !in known }.groupBy { it.country }.toSortedMap().map { (code, regions) -> code to regions }

        for ((title, regions) in groups) {
            if (regions.isEmpty()) continue
            regionList.addView(layoutInflater.inflate(R.layout.item_region_heading, regionList, false).apply {
                (this as TextView).text = title
            })
            for (region in regions.sortedBy { it.name }) {
                val row = layoutInflater.inflate(R.layout.item_region, regionList, false)
                row.findViewById<TextView>(R.id.region_name).text = region.name
                regionRows[region.id] = row
                regionList.addView(row)
            }
        }
    }

    private fun megabytes(bytes: Long): String = String.format(Locale.GERMANY, "%.1f", bytes / 1e6)

    private fun showRegion(row: View, region: MapRegion, catalog: MapCatalog) {
        val status = row.findViewById<TextView>(R.id.region_status)
        val action = row.findViewById<Button>(R.id.region_action)
        val delete = row.findViewById<Button>(R.id.region_delete)
        val installed = catalog.installedFileOf(region)
        val progress = catalog.downloading[region.id]

        delete.visibility = if (installed != null && progress == null) View.VISIBLE else View.GONE
        delete.setOnClickListener { MapDownloads.delete(this, region) }
        when {
            progress != null -> {
                status.text = if (progress > 0) getString(R.string.maps_region_downloading, (progress * 100 / region.size).toInt())
                else getString(R.string.maps_region_waiting)
                action.visibility = View.VISIBLE
                action.setText(R.string.maps_region_cancel)
                action.setOnClickListener { MapDownloads.cancel(region.id) }
            }
            installed == region.file -> {
                val text = getString(R.string.maps_region_installed, megabytes(region.size))
                status.text = text
                action.visibility = View.GONE
            }
            else -> {
                status.text = getString(
                    if (installed != null) R.string.maps_region_outdated else R.string.maps_region_available, megabytes(region.size)
                )
                action.visibility = View.VISIBLE
                action.setText(if (installed != null) R.string.maps_region_update else R.string.maps_region_download)
                action.setOnClickListener { startDownload(region) }
            }
        }
    }

    /**
     * Über eine begrenzte oder kostenpflichtige Verbindung erst nachfragen
     */
    private fun startDownload(region: MapRegion) {
        val metered = getSystemService(ConnectivityManager::class.java).isActiveNetworkMetered
        if (!metered || region.size < METERED_QUESTION_BYTES) {
            MapDownloads.download(this, region)
            return
        }
        AlertDialog.Builder(this)
            .setTitle(R.string.maps_metered_title)
            .setMessage(getString(R.string.maps_metered_question, region.name, megabytes(region.size)))
            .setPositiveButton(R.string.maps_region_download) { _, _ -> MapDownloads.download(this, region) }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    @Deprecated("Deprecated in Java")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        val source = data?.data
        if (requestCode != REQUEST_IMPORT_MAP || resultCode != RESULT_OK || source == null) return
        manualStatus.setText(R.string.settings_map_importing)
        // Kopieren und Prüfen einer großen Datei gehört nicht auf den Main-Thread
        Thread {
            val message = try {
                getString(R.string.settings_map_imported, MapStore.import(applicationContext, source))
            } catch (error: IOException) {
                getString(R.string.settings_map_invalid)
            }
            runOnUiThread {
                WarnerHub.mapRevision.value += 1
                if (!isDestroyed) {
                    Toast.makeText(this, message, Toast.LENGTH_LONG).show()
                }
            }
        }.start()
    }

    companion object {
        private const val REQUEST_IMPORT_MAP = 1
        // Kleine Regionen ohne Rückfrage, auch über Mobilfunk
        private const val METERED_QUESTION_BYTES = 5L * 1024 * 1024
    }
}
