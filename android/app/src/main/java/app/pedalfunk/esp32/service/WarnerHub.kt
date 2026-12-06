// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.service

import android.content.Context
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.update
import app.pedalfunk.esp32.link.ConnectionState
import app.pedalfunk.esp32.link.LinkKind
import app.pedalfunk.esp32.location.EgoFeedMode
import app.pedalfunk.esp32.protocol.EgoMessage
import app.pedalfunk.esp32.protocol.StatusMessage
import app.pedalfunk.esp32.recording.RecordingState
import app.pedalfunk.esp32.settings.AppSettings
import app.pedalfunk.esp32.settings.WarnerSettings
import java.io.File

/**
 * Ein empfangenes Lagebild im JSON-Format der Symbol-Anzeige.
 *
 * Die laufende Nummer macht jedes Lagebild einzigartig: Ein StateFlow unterdrückt gleiche Werte,
 * die Anzeige braucht aber auch unveränderte Lagebilder als Lebenszeichen (sonst meldet sie "offline",
 * z.B. beim Warten an einer roten Ampel).
 */
data class SituationUpdate(val json: String, val sequence: Long)

/**
 * Prozessweiter Zustand zwischen Service und Oberfläche
 */
object WarnerHub {
    val connectionState = MutableStateFlow(ConnectionState.STOPPED)
    val status = MutableStateFlow<StatusMessage?>(null)
    val situation = MutableStateFlow<SituationUpdate?>(null)
    // Anzeige sichtbar -> Lagebild-Strom abonnieren (sonst nur Events, spart Akku)
    val liveSituation = MutableStateFlow(false)
    // Läuft eine Warnung vor einem Fahrzeug? Dann kommt das Lagebild auch im Hintergrund (für das Piepsen nach Abstand)
    val warningActive = MutableStateFlow(false)
    // Woher its-rx gerade die Position vom Smartphone bekommt (aus = Pi hat eigenes GNSS oder keine Berechtigung)
    val egoFeedMode = MutableStateFlow(EgoFeedMode.OFF)
    // Aus den SharedPreferences geladen, sobald Service oder Oberfläche starten
    val settings = MutableStateFlow(WarnerSettings())
    // Zählt hoch, wenn eine Karte importiert oder gelöscht wurde – die Anzeige lädt dann neu
    val mapRevision = MutableStateFlow(0)
    // Laufende Fahrt-Aufzeichnung, null = keine
    val recording = MutableStateFlow<RecordingState?>(null)

    // Weg zum Empfänger: ESP32 am USB oder Wiedergabe eines USB-Mitschnitts
    val linkKind = MutableStateFlow(LinkKind.USB)
    // Debug-Seite: USB-Strom des ESP mitschneiden
    val usbCapture = MutableStateFlow(false)
    // Debug-Seite: Mitschnitt, der statt des ESP abgespielt wird, null = keiner
    val replayFile = MutableStateFlow<File?>(null)
    /*
     * Debug-Seite: Der Link gibt den ESP am USB frei, weil ihn jemand anders braucht (Download-Modus,
     * später der Flasher). Das CDC-Interface ist exklusiv – ohne diese Übergabe kommt niemand daran.
     * Solange die Übergabe läuft, wird kein USB-Link aufgebaut; danach kommt er von selbst zurück.
     */
    val usbHandover = MutableStateFlow(false)
    // Zähler der Engine für die Debug-Seite, gesetzt vom Service; liefert null ohne ESP-Weg
    @Volatile
    var engineDiagnostics: (() -> String?)? = null

    // Zuletzt vom Smartphone an its-rx gesendete Position (echt oder fest eingestellt), null = Smartphone liefert keine
    val lastEgo = MutableStateFlow<EgoMessage?>(null)
    // Der Starthinweis kommt je Prozess einmal, nicht bei jedem Neuaufbau der Oberfläche
    var startNoticeShown = false

    /**
     * Einstellungen ändern, speichern und sofort wirksam machen
     */
    fun updateSettings(context: Context, change: (WarnerSettings) -> WarnerSettings) {
        val changed = change(AppSettings.load(context))
        AppSettings.save(context, changed)
        settings.value = changed
    }

    fun publishSituation(json: String) {
        situation.update { previous -> SituationUpdate(json, (previous?.sequence ?: 0L) + 1L) }
    }
}
