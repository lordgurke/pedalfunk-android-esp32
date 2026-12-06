// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.ui

import android.app.Activity
import android.content.Intent
import android.view.View
import kotlinx.coroutines.CoroutineScope
import app.pedalfunk.esp32.R

/**
 * Ein Abschnitt der Diagnoseseite, der auf einer eigenen Unterseite steht.
 *
 * Vorher lagen alle Abschnitte untereinander in einer einzigen Activity mit 24 Bedienelementen.
 * Der Vertrag hier hält sie getrennt, ohne je Abschnitt eine eigene Activity samt
 * Lebenszyklus-Gerüst zu brauchen: [DebugSectionActivity] bringt den Rahmen mit und ruft auf, was
 * der Abschnitt überschreibt.
 */
interface DebugSection {
    /** Überschrift der Unterseite */
    val titleRes: Int

    /** Eine Zeile darunter: wofür der Abschnitt gut ist */
    val hintRes: Int

    /** Layout des Inhalts, ohne Titel und Zurück-Taste */
    val layoutRes: Int

    /**
     * Die Position des Pi steht nur im Lagebild; Abschnitte, die sie anzeigen, müssen sie anfordern
     */
    val needsLiveSituation: Boolean get() = false

    /** Einmalige Einrichtung: Bedienelemente verbinden, Werte eintragen */
    fun bind(activity: Activity, root: View) {}

    /** Beobachtung, die mit der Anzeige beginnt und endet; der Scope wird in onStop abgebrochen */
    fun observe(activity: Activity, root: View, scope: CoroutineScope) {}

    /** Ergebnis einer Dateiauswahl */
    fun onResult(activity: Activity, requestCode: Int, resultCode: Int, data: Intent?) {}

    /** Beim Verlassen der Seite, etwa um eingetippte Werte zu übernehmen */
    fun onLeave(activity: Activity, root: View) {}
}

/**
 * Welche Abschnitte es gibt. Der Name wandert als Extra in den Intent, deshalb ist er Teil der
 * Schnittstelle zwischen Übersicht und Unterseite – und nicht die Ordnungszahl, die sich beim
 * Umsortieren verschieben würde.
 */
enum class DebugSectionId {
    POSITION,
    ALERTS,
    FIRMWARE,
    TRANSMIT,
    DIAGNOSTICS,
    CAPTURE,
    SELFTEST;

    fun create(): DebugSection = when (this) {
        POSITION -> PositionSection()
        ALERTS -> AlertSection()
        FIRMWARE -> FirmwareSection()
        TRANSMIT -> TransmitSection()
        DIAGNOSTICS -> DiagnosticsSection()
        CAPTURE -> CaptureSection()
        SELFTEST -> SelfTestSection()
    }

    /** Eintrag der Übersicht, der auf diesen Abschnitt führt */
    val entryId: Int
        get() = when (this) {
            POSITION -> R.id.debug_entry_position
            ALERTS -> R.id.debug_entry_alerts
            FIRMWARE -> R.id.debug_entry_firmware
            TRANSMIT -> R.id.debug_entry_transmit
            DIAGNOSTICS -> R.id.debug_entry_diagnostics
            CAPTURE -> R.id.debug_entry_capture
            SELFTEST -> R.id.debug_entry_selftest
        }
}
