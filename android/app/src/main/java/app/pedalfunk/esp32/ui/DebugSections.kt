// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.ui

import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.net.Uri
import android.view.View
import android.widget.Button
import android.widget.EditText
import android.widget.Switch
import android.widget.TextView
import android.widget.Toast
import androidx.core.content.FileProvider
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import app.pedalfunk.esp32.BuildConfig
import app.pedalfunk.esp32.R
import app.pedalfunk.esp32.engine.ItsEngine
import app.pedalfunk.esp32.firmware.FirmwareFlash
import app.pedalfunk.esp32.firmware.FirmwareState
import app.pedalfunk.esp32.firmware.FirmwareVersion
import app.pedalfunk.esp32.firmware.firmwareState
import app.pedalfunk.esp32.link.ConnectionState
import app.pedalfunk.esp32.location.EgoFeedMode
import app.pedalfunk.esp32.location.PlusCode
import app.pedalfunk.esp32.protocol.EgoMessage
import app.pedalfunk.esp32.protocol.EspFirmware
import app.pedalfunk.esp32.service.SituationUpdate
import app.pedalfunk.esp32.service.WarnerHub
import app.pedalfunk.esp32.service.WarnerService
import app.pedalfunk.esp32.settings.AppSettings
import app.pedalfunk.esp32.settings.SimulationSettings
import app.pedalfunk.esp32.usb.EspUsbDevice
import app.pedalfunk.esp32.usb.UsbCaptureFormat
import app.pedalfunk.esp32.usb.UsbCaptureReader
import app.pedalfunk.esp32.usb.UsbCaptures
import org.json.JSONException
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.util.Locale

/** Ergebniscodes der Dateiauswahl, über die Abschnitte hinweg eindeutig */
internal const val REPLAY_REQUEST = 1
internal const val FIRMWARE_REQUEST = 2

/**
 * Was die App gerade als eigene Position kennt, und eine feste Position zum Testen
 */
class PositionSection : DebugSection {
    override val titleRes = R.string.debug_section_position
    override val hintRes = R.string.debug_section_position_hint
    override val layoutRes = R.layout.section_position
    // Ohne das bliebe die Position des Pi leer: sie wird nur für das Lagebild geliefert
    override val needsLiveSituation = true

    private lateinit var enabled: Switch
    private lateinit var latitude: EditText
    private lateinit var longitude: EditText
    private lateinit var heading: EditText
    private lateinit var speed: EditText

    override fun bind(activity: Activity, root: View) {
        enabled = root.findViewById(R.id.simulation_enabled)
        latitude = root.findViewById(R.id.simulation_latitude)
        longitude = root.findViewById(R.id.simulation_longitude)
        heading = root.findViewById(R.id.simulation_heading)
        speed = root.findViewById(R.id.simulation_speed)

        val simulation = AppSettings.load(activity).simulation
        latitude.setText(simulation.latitudeDeg.toString())
        longitude.setText(simulation.longitudeDeg.toString())
        heading.setText(simulation.headingDeg.toString())
        speed.setText(simulation.speedKmh.toString())
        enabled.isChecked = simulation.enabled

        enabled.setOnCheckedChangeListener { _, checked -> apply(activity, checked) }
        root.findViewById<Button>(R.id.simulation_apply).setOnClickListener { apply(activity, enabled.isChecked) }
        root.findViewById<Button>(R.id.simulation_plus_code_apply).setOnClickListener { applyPlusCode(activity, root) }
    }

    override fun observe(activity: Activity, root: View, scope: CoroutineScope) {
        val text = root.findViewById<TextView>(R.id.debug_position)
        scope.launch {
            combine(WarnerHub.lastEgo, WarnerHub.situation, WarnerHub.egoFeedMode) { ego, situation, mode ->
                describe(activity, ego, situation, mode)
            }.collect { text.text = it }
        }
    }

    /**
     * Eingetippte Werte gelten auch ohne „Übernehmen", sobald man die Seite verlässt; ungültige
     * bleiben stillschweigend unberücksichtigt
     */
    override fun onLeave(activity: Activity, root: View) {
        read(enabled.isChecked)?.let { simulation ->
            WarnerHub.updateSettings(activity) { it.copy(simulation = simulation) }
        }
    }

    /**
     * Trägt die Mitte des Plus Codes als Breite und Länge ein. Übernommen wird erst mit „Werte
     * übernehmen". Ein verkürzter Code („7552+CR Wuppertal") bezieht sich auf die bisherige Position.
     */
    private fun applyPlusCode(activity: Activity, root: View) {
        val code = root.findViewById<EditText>(R.id.simulation_plus_code).text.toString()
        val position = PlusCode.decode(code, number(latitude), number(longitude))
        if (position == null) {
            Toast.makeText(activity, R.string.settings_simulation_plus_code_invalid, Toast.LENGTH_LONG).show()
            return
        }
        latitude.setText(String.format(Locale.ROOT, "%.6f", position.latitudeDeg))
        longitude.setText(String.format(Locale.ROOT, "%.6f", position.longitudeDeg))
    }

    /** Ungültige Eingaben werden nicht gespeichert und schalten die feste Position nicht ein */
    private fun apply(activity: Activity, wanted: Boolean) {
        val simulation = read(wanted)
        if (simulation == null) {
            Toast.makeText(activity, R.string.settings_simulation_invalid, Toast.LENGTH_LONG).show()
            if (enabled.isChecked) {
                enabled.isChecked = false
            }
            return
        }
        WarnerHub.updateSettings(activity) { it.copy(simulation = simulation) }
    }

    // Dezimalkomma zulassen
    private fun number(field: EditText) = field.text.toString().trim().replace(',', '.').toDoubleOrNull()

    private fun read(wanted: Boolean): SimulationSettings? {
        val simulation = SimulationSettings(
            enabled = wanted,
            latitudeDeg = number(latitude) ?: return null,
            longitudeDeg = number(longitude) ?: return null,
            headingDeg = number(heading) ?: return null,
            speedKmh = number(speed) ?: return null,
        )
        return simulation.takeIf { it.isValid }
    }

    /**
     * Liefert das Smartphone die Position, gilt die gesendete Meldung (nur sie kennt die Genauigkeit);
     * sonst die Position des Pi aus dem Lagebild.
     */
    private fun describe(activity: Activity, phoneEgo: EgoMessage?, situation: SituationUpdate?,
                         feedMode: EgoFeedMode): String {
        fun degrees(value: Double?) = value?.let { String.format(Locale.ROOT, "%.6f°", it) } ?: "–"
        fun heading(value: Double?) = value?.let { String.format(Locale.ROOT, "%.0f°", it) } ?: "–"
        fun speed(metersPerSecond: Double?) =
            metersPerSecond?.let { String.format(Locale.ROOT, "%.1f km/h", it * 3.6) } ?: "–"

        if (phoneEgo != null) {
            val source = activity.getString(
                if (feedMode == EgoFeedMode.SIMULATED) R.string.gnss_simulated else R.string.gnss_phone)
            val accuracy = phoneEgo.accuracyMeters?.let { String.format(Locale.ROOT, "± %.1f m", it) } ?: "–"
            return activity.getString(R.string.debug_position_values, source, degrees(phoneEgo.latitudeDeg),
                                      degrees(phoneEgo.longitudeDeg), heading(phoneEgo.headingDeg),
                                      speed(phoneEgo.speedMps), accuracy)
        }
        val ego = try {
            situation?.let { JSONObject(it.json).optJSONObject("ego") }
        } catch (error: JSONException) {
            null
        }
        if (ego == null || !ego.optBoolean("fix")) return activity.getString(R.string.debug_position_none)
        fun number(key: String) = if (ego.isNull(key)) null else ego.optDouble(key).takeUnless(Double::isNaN)
        // Ohne Smartphone-Position bleibt das, was die Engine selbst hat – bei der Wiedergabe die aus dem Mitschnitt
        return activity.getString(R.string.debug_position_values, activity.getString(R.string.gnss_capture),
                                  degrees(number("lat")), degrees(number("lon")), heading(number("heading")),
                                  speed(number("speed")), "–")
    }
}

/**
 * Ansage und Anzeige einer Warnung auslösen, ohne dass etwas passiert ist
 */
class AlertSection : DebugSection {
    override val titleRes = R.string.debug_section_alerts
    override val hintRes = R.string.debug_section_alerts_hint
    override val layoutRes = R.layout.section_alerts

    override fun bind(activity: Activity, root: View) {
        mapOf(
            R.id.test_info to WarnerService.TEST_LEVEL_INFO,
            R.id.test_caution to WarnerService.TEST_LEVEL_CAUTION,
            R.id.test_danger to WarnerService.TEST_LEVEL_DANGER,
        ).forEach { (buttonId, level) ->
            root.findViewById<Button>(buttonId).setOnClickListener {
                activity.startForegroundService(
                    Intent(activity, WarnerService::class.java)
                        .setAction(WarnerService.ACTION_TEST_ALERT)
                        .putExtra(WarnerService.EXTRA_TEST_LEVEL, level)
                )
            }
        }
    }
}

/**
 * Welche Firmware auf dem Board läuft, und sie neu schreiben
 */
class FirmwareSection : DebugSection {
    override val titleRes = R.string.debug_section_firmware
    override val hintRes = R.string.debug_section_firmware_hint
    override val layoutRes = R.layout.section_firmware

    // Aus firmware/esp32c5/main/version.h, vom Gradle-Build geprüft – kann hier nicht fehlschlagen
    private val bundled = requireNotNull(FirmwareVersion.parse(BuildConfig.FIRMWARE_VERSION))

    override fun bind(activity: Activity, root: View) {
        root.findViewById<Button>(R.id.button_firmware_probe).setOnClickListener { FirmwareFlash.probe(activity) }
        root.findViewById<Button>(R.id.button_firmware_flash).setOnClickListener {
            confirm(activity, activity.getString(R.string.debug_firmware_confirm_bundled,
                                                 BuildConfig.FIRMWARE_VERSION)) {
                FirmwareFlash.flashBundled(activity)
            }
        }
        root.findViewById<Button>(R.id.button_firmware_file).setOnClickListener {
            @Suppress("DEPRECATION")
            activity.startActivityForResult(
                Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"),
                FIRMWARE_REQUEST)
        }
    }

    override fun observe(activity: Activity, root: View, scope: CoroutineScope) {
        scope.launch {
            val buttons = listOf(R.id.button_firmware_flash, R.id.button_firmware_file, R.id.button_firmware_probe)
                .map { root.findViewById<Button>(it) }
            val output = root.findViewById<TextView>(R.id.debug_firmware_log)
            FirmwareFlash.state.collect { state ->
                buttons.forEach { it.isEnabled = !state.running }
                output.text = state.text.ifEmpty {
                    if (state.running) activity.getString(R.string.debug_firmware_running) else ""
                }
            }
        }
        scope.launch {
            val text = root.findViewById<TextView>(R.id.debug_firmware_state)
            combine(
                EspUsbDevice.attached(activity),
                WarnerHub.connectionState,
                WarnerHub.status,
            ) { attached, state, status ->
                describe(activity, attached, state == ConnectionState.CONNECTED, status?.espFirmware)
            }.collect { text.text = it }
        }
    }

    override fun onResult(activity: Activity, requestCode: Int, resultCode: Int, data: Intent?) {
        val uri = data?.data ?: return
        if (requestCode != FIRMWARE_REQUEST || resultCode != Activity.RESULT_OK) return
        val name = uri.lastPathSegment?.substringAfterLast('/').orEmpty()
        confirm(activity, activity.getString(R.string.debug_firmware_confirm_file, name)) {
            FirmwareFlash.flashFile(activity, uri)
        }
    }

    /** Firmware zu schreiben lässt sich nicht zurücknehmen – also vorher fragen */
    private fun confirm(activity: Activity, message: String, onConfirmed: () -> Unit) {
        AlertDialog.Builder(activity)
            .setTitle(R.string.debug_firmware_confirm_title)
            .setMessage(message)
            .setPositiveButton(R.string.debug_firmware_confirm_action) { _, _ -> onConfirmed() }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    /**
     * Was mit der Firmware des angesteckten ESP ist. Ein Flash wird erst angeboten, wenn er etwas
     * behebt – die Beurteilung steckt in FirmwareState, hier nur der Text dazu.
     */
    private fun describe(activity: Activity, attached: Boolean, connected: Boolean,
                         firmware: EspFirmware?): String {
        val version = bundled.toString()
        val state = firmwareState(attached, connected, firmware, bundled, BuildConfig.VERSION_CODE)
        // Die Zustände ohne gemeldete Firmware zuerst: danach steht sie fest
        return when {
            state == FirmwareState.NO_DEVICE -> activity.getString(R.string.debug_firmware_none, version)
            state == FirmwareState.NOT_CONNECTED -> activity.getString(R.string.debug_firmware_unreachable)
            firmware == null -> activity.getString(R.string.debug_firmware_silent, version)
            state == FirmwareState.APP_TOO_OLD -> activity.getString(
                R.string.debug_firmware_app_too_old, firmware.version, firmware.minimumAppVersionCode ?: 0,
                BuildConfig.VERSION_CODE, version)
            state == FirmwareState.OUTDATED -> activity.getString(R.string.debug_firmware_outdated,
                                                                  firmware.version, version)
            state == FirmwareState.NEWER -> activity.getString(R.string.debug_firmware_newer,
                                                               firmware.version, version)
            else -> activity.getString(R.string.debug_firmware_current, firmware.version)
        }
    }
}

/**
 * Betriebsart des Funks: ITS-Kanal oder TX-Testmodus im SRD-Band (docs/senden.md)
 */
class TransmitSection : DebugSection {
    override val titleRes = R.string.debug_section_transmit
    override val hintRes = R.string.debug_transmit_hint
    override val layoutRes = R.layout.section_transmit

    override fun bind(activity: Activity, root: View) {
        val switch = root.findViewById<Switch>(R.id.debug_transmit)
        switch.isChecked = AppSettings.load(activity).transmit
        switch.setOnClickListener {
            if (!switch.isChecked) {
                store(activity, false)
                return@setOnClickListener
            }
            // Erst zurücknehmen: Gesetzt wird er nur, wenn die Rückfrage bejaht wird
            switch.isChecked = false
            AlertDialog.Builder(activity)
                .setMessage(R.string.debug_transmit_confirm)
                .setNegativeButton(android.R.string.cancel, null)
                .setPositiveButton(R.string.debug_transmit_confirm_action) { _, _ ->
                    switch.isChecked = true
                    store(activity, true)
                }
                .show()
        }
    }

    /**
     * Gemeldet wird, was der ESP wirklich tut, nicht was eingestellt ist: Wechselt die Firmware
     * nicht um, bleibt hier die alte Betriebsart stehen.
     */
    override fun observe(activity: Activity, root: View, scope: CoroutineScope) {
        val switch = root.findViewById<Switch>(R.id.debug_transmit)
        val state = root.findViewById<TextView>(R.id.debug_transmit_state)
        scope.launch {
            combine(WarnerHub.connectionState, WarnerHub.status) { connection, status ->
                (connection == ConnectionState.CONNECTED) to status?.espFirmware
            }.collect { (connected, firmware) ->
                val switchable = firmware?.modeSwitchable == true
                switch.isEnabled = connected && switchable
                val inTestMode = firmware?.txTestMode == true
                if (switchable && switch.isChecked != inTestMode) {
                    switch.isChecked = inTestMode
                }
                state.text = when {
                    !connected -> activity.getString(R.string.debug_transmit_needs_esp)
                    !switchable -> activity.getString(R.string.debug_transmit_needs_firmware)
                    !inTestMode -> firmware.normalMhz.let {
                        if (it > 0) activity.getString(R.string.debug_transmit_off, it)
                        else activity.getString(R.string.debug_transmit_off_unknown)
                    }
                    firmware.transmitCapable -> activity.getString(R.string.debug_transmit_on, firmware.testMhz)
                    // Umgeschaltet, aber diese Firmware kann dort nur hören
                    else -> activity.getString(R.string.debug_transmit_on_receive_only, firmware.testMhz)
                }
            }
        }
    }

    private fun store(activity: Activity, enabled: Boolean) {
        val settings = AppSettings.load(activity).copy(transmit = enabled)
        AppSettings.save(activity, settings)
        WarnerHub.settings.value = settings
    }
}

/**
 * Zähler der Engine, laufend abgefragt
 */
class DiagnosticsSection : DebugSection {
    override val titleRes = R.string.debug_section_diagnostics
    override val hintRes = R.string.debug_section_diagnostics_hint
    override val layoutRes = R.layout.section_diagnostics

    override fun observe(activity: Activity, root: View, scope: CoroutineScope) {
        val text = root.findViewById<TextView>(R.id.debug_esp_diagnostics)
        // Die Abfrage wartet auf dem Thread der Engine, deshalb nicht im UI-Thread
        scope.launch {
            while (true) {
                val provider = WarnerHub.engineDiagnostics
                val report = withContext(Dispatchers.IO) { provider?.invoke() }
                text.text = when {
                    provider == null -> activity.getString(R.string.debug_esp_inactive)
                    report == null -> activity.getString(R.string.debug_esp_no_answer)
                    else -> report
                }
                delay(DIAGNOSTICS_INTERVAL_MS)
            }
        }
    }

    private companion object {
        const val DIAGNOSTICS_INTERVAL_MS = 1_000L
    }
}

/**
 * Den Datenstrom des ESP aufzeichnen, teilen oder einen Mitschnitt abspielen
 */
class CaptureSection : DebugSection {
    override val titleRes = R.string.debug_section_capture
    override val hintRes = R.string.debug_section_capture_hint
    override val layoutRes = R.layout.section_capture

    // Anzeigename des abgespielten Mitschnitts
    private var replaySourceName = ""

    override fun bind(activity: Activity, root: View) {
        val capture = root.findViewById<Switch>(R.id.debug_usb_capture)
        capture.isChecked = WarnerHub.usbCapture.value
        capture.setOnCheckedChangeListener { _, checked -> WarnerHub.usbCapture.value = checked }
        root.findViewById<Button>(R.id.button_usb_capture_share).setOnClickListener { share(activity) }
        root.findViewById<Button>(R.id.button_usb_replay).setOnClickListener {
            if (WarnerHub.replayFile.value != null) {
                WarnerHub.replayFile.value = null
            } else {
                @Suppress("DEPRECATION")
                activity.startActivityForResult(
                    Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"),
                    REPLAY_REQUEST)
            }
        }
    }

    override fun observe(activity: Activity, root: View, scope: CoroutineScope) {
        scope.launch {
            WarnerHub.replayFile.collect { file ->
                root.findViewById<Button>(R.id.button_usb_replay)
                    .setText(if (file == null) R.string.debug_usb_replay else R.string.debug_usb_replay_stop)
                root.findViewById<TextView>(R.id.debug_usb_replay_state).text =
                    file?.let { activity.getString(R.string.debug_usb_replay_running, replaySourceName) }.orEmpty()
            }
        }
    }

    override fun onResult(activity: Activity, requestCode: Int, resultCode: Int, data: Intent?) {
        val uri = data?.data ?: return
        if (requestCode == REPLAY_REQUEST && resultCode == Activity.RESULT_OK) {
            startReplay(activity, uri)
        }
    }

    /** Der laufende Mitschnitt ist noch nicht abgeschlossen – geteilt wird der jüngste fertige */
    private fun share(activity: Activity) {
        val files = UsbCaptures.directory(activity)
            .listFiles { file -> file.name.endsWith(UsbCaptureFormat.FILE_SUFFIX) }
            .orEmpty().sortedByDescending { it.lastModified() }
        val file = files.drop(if (WarnerHub.usbCapture.value) 1 else 0).firstOrNull()
        if (file == null) {
            Toast.makeText(activity, R.string.debug_usb_capture_none, Toast.LENGTH_SHORT).show()
            return
        }
        val uri = FileProvider.getUriForFile(activity, "${activity.packageName}.rides", file)
        val send = Intent(Intent.ACTION_SEND)
            .setType("application/octet-stream")
            .putExtra(Intent.EXTRA_STREAM, uri)
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        activity.startActivity(Intent.createChooser(send, file.name))
    }

    /** Kopiert den gewählten Mitschnitt in den Cache und lässt den Service ihn statt des ESP abspielen */
    private fun startReplay(activity: Activity, uri: Uri) {
        val target = File(activity.cacheDir, "replay" + UsbCaptureFormat.FILE_SUFFIX)
        CoroutineScope(Dispatchers.Main).launch {
            val valid = withContext(Dispatchers.IO) {
                try {
                    activity.contentResolver.openInputStream(uri)?.use { input ->
                        target.outputStream().use { input.copyTo(it) }
                    }
                    UsbCaptureReader(target.inputStream()).use { true }
                } catch (error: IOException) {
                    false
                }
            }
            if (!valid) {
                Toast.makeText(activity, R.string.debug_usb_replay_invalid, Toast.LENGTH_LONG).show()
                return@launch
            }
            replaySourceName = uri.lastPathSegment ?: target.name
            WarnerHub.replayFile.value = target
            WarnerService.start(activity)
        }
    }
}

/**
 * Prüft die native Bibliothek samt OpenSSL
 */
class SelfTestSection : DebugSection {
    override val titleRes = R.string.debug_section_selftest
    override val hintRes = R.string.debug_native_hint
    override val layoutRes = R.layout.section_selftest

    private var scope: CoroutineScope? = null

    override fun observe(activity: Activity, root: View, scope: CoroutineScope) {
        this.scope = scope
        // Der erste Aufruf lädt die Bibliothek und initialisiert OpenSSL – nicht im UI-Thread
        root.findViewById<Button>(R.id.button_native_self_test).setOnClickListener {
            scope.launch {
                val report = withContext(Dispatchers.Default) { ItsEngine.selfTest() }
                root.findViewById<TextView>(R.id.debug_native_result).apply {
                    text = report
                    visibility = View.VISIBLE
                }
            }
        }
    }
}
