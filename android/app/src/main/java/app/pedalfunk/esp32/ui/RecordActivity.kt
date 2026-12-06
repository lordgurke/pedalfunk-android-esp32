// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.ui

import android.Manifest
import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Bundle
import android.os.SystemClock
import android.view.WindowManager
import android.widget.Button
import android.widget.TextView
import android.widget.Toast
import androidx.core.content.FileProvider
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import app.pedalfunk.esp32.R
import app.pedalfunk.esp32.recording.RecordingState
import app.pedalfunk.esp32.recording.RideLog
import app.pedalfunk.esp32.recording.RideRecorder
import app.pedalfunk.esp32.service.WarnerHub
import app.pedalfunk.esp32.service.WarnerService

/**
 * Fahrt-Aufzeichnung: starten, stoppen, während der Fahrt markieren ("jetzt Radweg") und die Datei weitergeben.
 * Große Tasten – das Smartphone sitzt am Lenker.
 */
class RecordActivity : Activity() {
    private var scope: CoroutineScope? = null
    private lateinit var statusText: TextView
    private lateinit var toggleButton: Button
    private lateinit var markButtons: List<Button>

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_record)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        statusText = findViewById(R.id.record_status)
        toggleButton = findViewById(R.id.record_toggle)
        toggleButton.setOnClickListener { toggle() }

        val marks = mapOf(
            R.id.mark_cycle_track to RideLog.MARK_CYCLE_TRACK, R.id.mark_cycle_lane to RideLog.MARK_CYCLE_LANE,
            R.id.mark_carriageway to RideLog.MARK_CARRIAGEWAY, R.id.mark_bridge to RideLog.MARK_BRIDGE,
            R.id.mark_underpass to RideLog.MARK_UNDERPASS, R.id.mark_note to RideLog.MARK_NOTE,
        )
        markButtons = marks.map { (id, mark) ->
            findViewById<Button>(id).apply {
                setOnClickListener {
                    startService(Intent(this@RecordActivity, WarnerService::class.java)
                        .setAction(WarnerService.ACTION_RECORD_MARK).putExtra(WarnerService.EXTRA_MARK, mark))
                }
            }
        }
        findViewById<Button>(R.id.record_share).setOnClickListener { shareLatest() }
        findViewById<Button>(R.id.record_delete).setOnClickListener { confirmDelete() }
        findViewById<Button>(R.id.button_back).setOnClickListener { finish() }
    }

    override fun onStart() {
        super.onStart()
        val activityScope = CoroutineScope(SupervisorJob() + Dispatchers.Main)
        scope = activityScope
        activityScope.launch { WarnerHub.recording.collect(::show) }
        // Laufzeit weiterzählen
        activityScope.launch {
            while (isActive) {
                delay(1_000)
                show(WarnerHub.recording.value)
            }
        }
    }

    override fun onStop() {
        scope?.cancel()
        scope = null
        super.onStop()
    }

    private fun toggle() {
        if (WarnerHub.recording.value != null) {
            startService(Intent(this, WarnerService::class.java).setAction(WarnerService.ACTION_RECORD_STOP))
            return
        }
        if (checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(arrayOf(Manifest.permission.ACCESS_FINE_LOCATION), PERMISSION_REQUEST)
            return
        }
        WarnerService.start(this, WarnerService.ACTION_RECORD_START)
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode != PERMISSION_REQUEST) return
        if (grantResults.all { it == PackageManager.PERMISSION_GRANTED }) {
            WarnerService.start(this, WarnerService.ACTION_RECORD_START)
        } else {
            // Ohne Standort ist die Aufzeichnung nicht auswertbar
            Toast.makeText(this, R.string.record_needs_location, Toast.LENGTH_LONG).show()
        }
    }

    private fun show(state: RecordingState?) {
        val running = state != null
        toggleButton.setText(if (running) R.string.record_stop else R.string.record_start)
        markButtons.forEach { it.isEnabled = running }
        statusText.text = if (state == null) {
            val count = RideRecorder.recordings(this).size
            resources.getQuantityString(R.plurals.record_idle, count, count)
        } else {
            val seconds = (SystemClock.elapsedRealtime() - state.startedAtElapsedMillis) / 1000
            getString(R.string.record_running, seconds / 60, seconds % 60, state.gnssFixes, state.markers,
                      state.lastMark?.let(::markLabel) ?: "–")
        }
    }

    private fun markLabel(mark: String): String = getString(
        when (mark) {
            RideLog.MARK_CYCLE_TRACK -> R.string.mark_cycle_track
            RideLog.MARK_CYCLE_LANE -> R.string.mark_cycle_lane
            RideLog.MARK_CARRIAGEWAY -> R.string.mark_carriageway
            RideLog.MARK_BRIDGE -> R.string.mark_bridge
            RideLog.MARK_UNDERPASS -> R.string.mark_underpass
            else -> R.string.mark_note
        }
    )

    private fun shareLatest() {
        val running = WarnerHub.recording.value?.fileName
        // Die laufende Datei ist noch nicht abgeschlossen
        val file = RideRecorder.recordings(this).firstOrNull { it.name != running }
        if (file == null) {
            Toast.makeText(this, R.string.record_nothing_to_share, Toast.LENGTH_SHORT).show()
            return
        }
        val uri = FileProvider.getUriForFile(this, "$packageName.rides", file)
        val send = Intent(Intent.ACTION_SEND)
            .setType("application/gzip")
            .putExtra(Intent.EXTRA_STREAM, uri)
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        startActivity(Intent.createChooser(send, file.name))
    }

    private fun confirmDelete() {
        val running = WarnerHub.recording.value?.fileName
        val files = RideRecorder.recordings(this).filter { it.name != running }
        if (files.isEmpty()) {
            Toast.makeText(this, R.string.record_nothing_to_share, Toast.LENGTH_SHORT).show()
            return
        }
        AlertDialog.Builder(this)
            .setMessage(resources.getQuantityString(R.plurals.record_delete_question, files.size, files.size))
            .setPositiveButton(R.string.record_delete) { _, _ ->
                files.forEach { it.delete() }
                show(WarnerHub.recording.value)
            }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    companion object {
        private const val PERMISSION_REQUEST = 2
    }
}
