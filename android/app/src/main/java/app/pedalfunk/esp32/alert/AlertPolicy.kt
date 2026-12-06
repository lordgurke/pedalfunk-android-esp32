// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.alert

import app.pedalfunk.esp32.protocol.EventKind
import app.pedalfunk.esp32.protocol.EventMessage
import app.pedalfunk.esp32.protocol.Level
import app.pedalfunk.esp32.settings.WarningSpeech
import app.pedalfunk.esp32.settings.DirectionStyle

enum class Vibration { CAUTION, DANGER }

/**
 * Ton vor der Ansage: INFO = kurzer Hinweiston, ALARM = harter Warnton (rote Warnung),
 * ATTENTION = pulsierend (Fahrzeug bremst für das Rad), ONCOMING = Doppelton (breites Fahrzeug kommt entgegen)
 */
enum class Tone { INFO, ALARM, ATTENTION, ONCOMING }

/**
 * Was bei einem Event passieren soll. null-Felder = nichts tun.
 */
data class AlertAction(
    val speech: String? = null,
    // Dringende Ansage unterbricht laufende (QUEUE_FLUSH)
    val urgent: Boolean = false,
    val vibration: Vibration? = null,
    val tone: Tone? = null,
    // Text für die Benachrichtigung; leer = Benachrichtigung zurücknehmen
    val notification: String? = null,
) {
    val isEmpty: Boolean get() = speech == null && vibration == null && tone == null && notification == null
}

/**
 * Entscheidet, welche Events angesagt werden. Grundsatz: Neues und Schlimmeres sofort,
 * Entwarnungen und reine Richtungswechsel still (sonst redet das Smartphone ununterbrochen).
 */
class AlertPolicy(
    private val directionStyle: () -> DirectionStyle = { DirectionStyle.RELATIVE },
    // Staumeldungen kommen an Ampeln häufig – ob sie angesagt werden, ist einstellbar
    private val announceTrafficJam: () -> Boolean = { false },
    private val announceSignalChange: () -> Boolean = { true },
    // "Fußgänger kreuzen", wenn die eigene Ampel auf Grün springt
    private val announceCrossing: () -> Boolean = { true },
    // "Breiter Transporter kommt entgegen" in der Einbahnstraße
    private val announceWideOncoming: () -> Boolean = { true },
    // Sprachausgabe je Warnstufe; "Aufmerksamkeit" (Fahrzeug bremst für das Rad) zählt zu Gelb
    private val cautionSpeech: () -> WarningSpeech = { WarningSpeech.FULL },
    private val dangerSpeech: () -> WarningSpeech = { WarningSpeech.FULL },
    // Einsatzfahrzeuge und Gefahrenstellen ansagen
    private val announceHazards: () -> Boolean = { true },
    // Braucht jemand den Text der Warnung als Benachrichtigung (Banner oder Aufwecken)?
    private val showNotifications: () -> Boolean = { true },
) {
    private var currentStationId: Long? = null
    private var currentLevel = Level.NONE
    private var currentYielding = false

    /** Läuft gerade eine Warnung vor einem Fahrzeug? Dann braucht die App das Lagebild für das Piepsen nach Abstand. */
    val warningActive: Boolean get() = currentStationId != null

    /**
     * Ist die Sprache für eine Art von Meldung abgeschaltet, bleiben Ton und Vibration
     */
    fun onEvent(event: EventMessage): AlertAction {
        var action = decide(event)
        // Abgeschaltet: nichts Neues einblenden. Das Zurücknehmen (leerer Text) bleibt, falls noch eine steht.
        if (!showNotifications() && !action.notification.isNullOrEmpty()) {
            action = action.copy(notification = null)
        }
        return action
    }

    private fun decide(event: EventMessage): AlertAction = when (event.kind) {
        EventKind.WARNING_START -> announceWarning(event)
        EventKind.WARNING_UPDATE -> {
            val escalated = event.level.ordinal > currentLevel.ordinal
            val otherObject = event.stationId != currentStationId
            // Auch der Wechsel zwischen Warnung und "bremst für dich" wird angesagt, in beide Richtungen
            val yieldingChanged = event.yielding != currentYielding
            if (escalated || otherObject || yieldingChanged) announceWarning(event) else remember(event)
        }
        EventKind.WARNING_END -> {
            currentStationId = null
            currentLevel = Level.NONE
            currentYielding = false
            AlertAction(notification = "")
        }
        EventKind.EMERGENCY_START -> AlertAction(
            speech = Phrases.emergency(event.sector, event.relativeSector, event.clock, directionStyle()).takeIf { announceHazards() },
            vibration = Vibration.CAUTION,
            tone = Tone.INFO,
        )
        EventKind.HAZARD_START -> if (event.causeCode == CAUSE_TRAFFIC_CONDITION && !announceTrafficJam()) {
            // Nur anzeigen
            AlertAction()
        } else {
            AlertAction(
                speech = Phrases.hazard(event.causeCode, event.distanceMeters).takeIf { announceHazards() },
                tone = Tone.INFO,
            )
        }
        EventKind.SIGNAL_CHANGE -> if (event.signalToGreen != null) {
            // Lenkt den Blick zurück zur Ampel; ohne Vibration, das ist keine Warnung
            AlertAction(
                speech = Phrases.signalChange(event.signalToGreen, event.signalSeconds, event.signalManeuvers)
                    .takeIf { announceSignalChange() },
                tone = Tone.INFO,
            )
        } else {
            AlertAction()
        }
        // Wie der Ampelwechsel: Hinweiston, keine Vibration. Ohne Ansage wäre der Ton allein nicht zu deuten.
        EventKind.CROSSING -> Phrases.crossing(event.crossingPedestrians, event.signalManeuvers)
            ?.takeIf { announceCrossing() }
            ?.let { AlertAction(speech = it, tone = Tone.INFO) }
            ?: AlertAction()
        // Eigener Ton, ohne Vibration: kein Alarm, aber Platz machen. Abgeschaltet gibt es auch keinen Ton.
        EventKind.WIDE_ONCOMING -> if (announceWideOncoming()) {
            AlertAction(speech = Phrases.wideOncoming(event.stationType), tone = Tone.ONCOMING)
        } else {
            AlertAction()
        }
        EventKind.EMERGENCY_END, EventKind.HAZARD_END -> AlertAction()
    }

    fun reset() {
        currentStationId = null
        currentLevel = Level.NONE
        currentYielding = false
    }

    companion object {
        // DENM causeCode 1: Verkehrslage/Stau
        const val CAUSE_TRAFFIC_CONDITION = 1
    }

    private fun remember(event: EventMessage): AlertAction {
        currentStationId = event.stationId
        currentLevel = event.level
        currentYielding = event.yielding
        return AlertAction()
    }

    private fun announceWarning(event: EventMessage): AlertAction {
        remember(event)
        if (event.yielding) {
            // Das Fahrzeug bremst für das Rad: kein Alarm, aber hinsehen
            val text = Phrases.attention(event.sector, event.relativeSector, event.clock, directionStyle())
            return AlertAction(speech = text.takeUnless { cautionSpeech() == WarningSpeech.OFF }, vibration = Vibration.CAUTION,
                               tone = Tone.ATTENTION, notification = text)
        }
        val danger = event.level == Level.DANGER
        val text = Phrases.warning(event.stationType, event.sector, event.relativeSector, event.clock, directionStyle(), event.junction)
        return AlertAction(
            speech = when (if (danger) dangerSpeech() else cautionSpeech()) {
                WarningSpeech.FULL -> text
                WarningSpeech.SHORT -> Phrases.shortWarning(event.sector, event.relativeSector, event.clock, directionStyle())
                WarningSpeech.OFF -> null
            },
            urgent = danger,
            vibration = if (danger) Vibration.DANGER else Vibration.CAUTION,
            tone = if (danger) Tone.ALARM else Tone.INFO,
            notification = text,
        )
    }
}
