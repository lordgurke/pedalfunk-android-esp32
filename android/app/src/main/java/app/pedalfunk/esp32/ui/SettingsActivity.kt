// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.ui

import android.app.Activity
import android.app.NotificationManager
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.os.PowerManager
import android.provider.Settings
import android.view.View
import android.widget.Button
import android.widget.RadioGroup
import android.widget.Switch
import android.widget.Toast
import android.widget.TextView
import app.pedalfunk.esp32.R
import app.pedalfunk.esp32.map.MapStore
import app.pedalfunk.esp32.service.WarnerHub
import app.pedalfunk.esp32.settings.AppSettings
import app.pedalfunk.esp32.settings.DirectionStyle
import app.pedalfunk.esp32.settings.HeadingSource
import app.pedalfunk.esp32.settings.MapRange
import app.pedalfunk.esp32.settings.WarnerSettings
import app.pedalfunk.esp32.settings.WarningSpeech

/**
 * Einstellungen für Ansagen und Lagebild. Jede Änderung gilt sofort (alles liest WarnerHub.settings).
 * Modus, Karten und die feste Position haben eigene Seiten.
 */
class SettingsActivity : Activity() {
    private lateinit var mapStatus: TextView
    private lateinit var fullScreenStatus: TextView
    private lateinit var fullScreenGrant: Button
    private lateinit var wakeScreen: Switch

    /**
     * Auswahl der Sprachausgabe für eine Warnstufe
     */
    private fun setUpSpeech(groupId: Int, fullId: Int, shortId: Int, offId: Int, selected: WarningSpeech,
                            change: (WarnerSettings, WarningSpeech) -> WarnerSettings) {
        val buttons = mapOf(WarningSpeech.FULL to fullId, WarningSpeech.SHORT to shortId, WarningSpeech.OFF to offId)
        val group = findViewById<RadioGroup>(groupId)
        group.check(buttons.getValue(selected))
        group.setOnCheckedChangeListener { _, checkedId ->
            val speech = buttons.entries.firstOrNull { it.value == checkedId }?.key ?: WarningSpeech.FULL
            update { change(it, speech) }
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_settings)

        val current = AppSettings.load(this)
        val directionGroup = findViewById<RadioGroup>(R.id.direction_style)
        directionGroup.check(
            if (current.directionStyle == DirectionStyle.CLOCK) R.id.direction_clock else R.id.direction_relative
        )
        directionGroup.setOnCheckedChangeListener { _, checkedId ->
            update { it.copy(directionStyle = if (checkedId == R.id.direction_clock) DirectionStyle.CLOCK else DirectionStyle.RELATIVE) }
        }

        setUpSpeech(R.id.caution_speech, R.id.caution_speech_full, R.id.caution_speech_short, R.id.caution_speech_off,
                    current.cautionSpeech) { settings, speech -> settings.copy(cautionSpeech = speech) }
        setUpSpeech(R.id.danger_speech, R.id.danger_speech_full, R.id.danger_speech_short, R.id.danger_speech_off,
                    current.dangerSpeech) { settings, speech -> settings.copy(dangerSpeech = speech) }

        val hazards = findViewById<Switch>(R.id.announce_hazards)
        hazards.isChecked = current.announceHazards
        hazards.setOnCheckedChangeListener { _, checked -> update { it.copy(announceHazards = checked) } }

        val info = findViewById<Switch>(R.id.announce_info)
        info.isChecked = current.announceInfo
        info.setOnCheckedChangeListener { _, checked -> update { it.copy(announceInfo = checked) } }

        val turnClick = findViewById<Switch>(R.id.turn_click)
        turnClick.isChecked = current.turnClick
        turnClick.setOnCheckedChangeListener { _, checked -> update { it.copy(turnClick = checked) } }

        val notifications = findViewById<Switch>(R.id.show_notifications)
        notifications.isChecked = current.showNotifications
        notifications.setOnCheckedChangeListener { _, checked -> update { it.copy(showNotifications = checked) } }

        wakeScreen = findViewById(R.id.wake_screen)
        wakeScreen.isChecked = current.wakeScreen
        wakeScreen.setOnCheckedChangeListener { _, checked ->
            update { it.copy(wakeScreen = checked) }
            showFullScreenGrant()
        }

        val mapRangeButtons = mapOf(
            MapRange.AUTO to R.id.map_range_auto, MapRange.NEAR to R.id.map_range_near,
            MapRange.MEDIUM to R.id.map_range_medium, MapRange.FAR to R.id.map_range_far,
        )
        val mapRangeGroup = findViewById<RadioGroup>(R.id.map_range)
        mapRangeGroup.check(mapRangeButtons.getValue(current.mapRange))
        mapRangeGroup.setOnCheckedChangeListener { _, checkedId ->
            val selected = mapRangeButtons.entries.firstOrNull { it.value == checkedId }?.key ?: MapRange.AUTO
            update { it.copy(mapRange = selected) }
        }

        // Stand vorher auf der Kartenseite; die Anzeige gehört zu den übrigen Anzeige-Einstellungen
        val showMap = findViewById<Switch>(R.id.show_map)
        showMap.isChecked = current.showMap
        showMap.setOnCheckedChangeListener { _, checked -> update { it.copy(showMap = checked) } }
        mapStatus = findViewById(R.id.map_status)
        findViewById<Button>(R.id.button_maps).setOnClickListener {
            startActivity(Intent(this, MapsActivity::class.java))
        }

        val otherVehicles = findViewById<Switch>(R.id.show_other_vehicles)
        otherVehicles.isChecked = current.showOtherVehicles
        otherVehicles.setOnCheckedChangeListener { _, checked -> update { it.copy(showOtherVehicles = checked) } }

        val junction = findViewById<Switch>(R.id.show_junction)
        junction.isChecked = current.showJunction
        junction.setOnCheckedChangeListener { _, checked -> update { it.copy(showJunction = checked) } }

        val headingGroup = findViewById<RadioGroup>(R.id.heading_source)
        headingGroup.check(if (current.headingSource == HeadingSource.FUSED) R.id.heading_fused else R.id.heading_gnss)
        headingGroup.setOnCheckedChangeListener { _, checkedId ->
            update { it.copy(headingSource = if (checkedId == R.id.heading_fused) HeadingSource.FUSED else HeadingSource.GNSS) }
        }

        val acceleration = findViewById<Switch>(R.id.use_acceleration)
        acceleration.isChecked = current.useAcceleration
        acceleration.setOnCheckedChangeListener { _, checked -> update { it.copy(useAcceleration = checked) } }

        val trafficJam = findViewById<Switch>(R.id.announce_traffic_jam)
        trafficJam.isChecked = current.announceTrafficJam
        trafficJam.setOnCheckedChangeListener { _, checked -> update { it.copy(announceTrafficJam = checked) } }

        val signalChange = findViewById<Switch>(R.id.announce_signal_change)
        signalChange.isChecked = current.announceSignalChange
        signalChange.setOnCheckedChangeListener { _, checked -> update { it.copy(announceSignalChange = checked) } }

        val crossing = findViewById<Switch>(R.id.announce_crossing)
        crossing.isChecked = current.announceCrossing
        crossing.setOnCheckedChangeListener { _, checked -> update { it.copy(announceCrossing = checked) } }

        val wideOncoming = findViewById<Switch>(R.id.announce_wide_oncoming)
        wideOncoming.isChecked = current.announceWideOncoming
        wideOncoming.setOnCheckedChangeListener { _, checked -> update { it.copy(announceWideOncoming = checked) } }

        fullScreenStatus = findViewById(R.id.full_screen_status)
        fullScreenGrant = findViewById(R.id.full_screen_grant)
        fullScreenGrant.setOnClickListener {
            startActivity(Intent(Settings.ACTION_MANAGE_APP_USE_FULL_SCREEN_INTENT, Uri.parse("package:$packageName")))
        }
        // Stand vorher auf der Diagnoseseite; eine Systemfreigabe gehört zu den übrigen
        findViewById<Button>(R.id.button_battery).setOnClickListener { requestBatteryExemption() }
        findViewById<Button>(R.id.button_back).setOnClickListener { finish() }
    }

    /**
     * Was von den Karten geladen ist. Steht hier, weil die Reichweite ohne Karte nichts bewirkt –
     * verwaltet werden sie auf der Kartenseite.
     */
    private fun refreshMapStatus() {
        Thread {
            val roadMaps = MapStore.open(applicationContext)
            val text = if (roadMaps == null) getString(R.string.settings_map_none)
            else getString(R.string.settings_map_present, roadMaps.fileCount, roadMaps.tileCount)
            runOnUiThread {
                if (!isDestroyed) {
                    mapStatus.text = text
                }
            }
        }.start()
    }

    /**
     * Ohne Ausnahme von der Akku-Optimierung hält Android den Dienst im Hintergrund an
     */
    private fun requestBatteryExemption() {
        val powerManager = getSystemService(PowerManager::class.java)
        if (powerManager.isIgnoringBatteryOptimizations(packageName)) {
            Toast.makeText(this, R.string.toast_battery_already, Toast.LENGTH_SHORT).show()
            return
        }
        startActivity(Intent(Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS, Uri.parse("package:$packageName")))
    }

    /**
     * Die Freigabe erteilt man in den Systemeinstellungen – beim Zurückkommen neu nachsehen
     */
    override fun onResume() {
        super.onResume()
        showFullScreenGrant()
        // Wer von der Kartenseite zurückkommt, hat dort vielleicht etwas geladen oder gelöscht
        refreshMapStatus()
    }

    /**
     * Stand der Freigabe – nur von Belang, solange das Aufwecken eingeschaltet ist
     */
    private fun showFullScreenGrant() {
        val granted = getSystemService(NotificationManager::class.java).canUseFullScreenIntent()
        val wanted = wakeScreen.isChecked
        fullScreenStatus.setText(if (granted) R.string.settings_full_screen_granted else R.string.settings_full_screen_missing)
        fullScreenStatus.visibility = if (wanted) View.VISIBLE else View.GONE
        fullScreenGrant.visibility = if (wanted && !granted) View.VISIBLE else View.GONE
    }

    private fun update(change: (WarnerSettings) -> WarnerSettings) = WarnerHub.updateSettings(this, change)
}
