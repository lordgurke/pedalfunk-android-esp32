// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.alert.AlertPolicy
import app.pedalfunk.esp32.alert.Phrases
import app.pedalfunk.esp32.alert.ProximityBeep
import app.pedalfunk.esp32.protocol.ObjectInfo
import app.pedalfunk.esp32.settings.WarningSpeech
import app.pedalfunk.esp32.alert.Tone
import app.pedalfunk.esp32.alert.Vibration
import app.pedalfunk.esp32.protocol.EventKind
import app.pedalfunk.esp32.protocol.EventMessage
import app.pedalfunk.esp32.protocol.Level
import app.pedalfunk.esp32.settings.DirectionStyle
import app.pedalfunk.esp32.protocol.SignalManeuvers
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class AlertTest {
    private fun event(kind: EventKind, level: Level = Level.NONE, stationId: Long = 1, stationType: Int = 5,
                      sector: Int? = 6, causeCode: Int? = null, distance: Double? = null) =
        EventMessage(kind, level, stationId, stationType, null, causeCode, distance, null, sector, true)

    @Test
    fun phrases() {
        // Richtung zuerst
        assertEquals("Rechts ein Lkw", Phrases.warning(8, 2, true))
        assertEquals("Vorne links ein Auto", Phrases.warning(5, 7, true))
        assertEquals("Aus Nordwesten ein Fahrzeug", Phrases.warning(0, 7, false))
        assertEquals("Links eine Straßenbahn", Phrases.warning(11, 6, true))
        assertEquals("Eine Straßenbahn", Phrases.warning(11, null, true))
        assertEquals("Ein Auto", Phrases.warning(5, null, true))
        assertEquals("Hinten ein Einsatzfahrzeug", Phrases.emergency(4, true))
        assertEquals("Ein Einsatzfahrzeug", Phrases.emergency(null, true))

        // Uhrzeit statt Seitenangabe
        assertEquals("Auf sieben Uhr ein Lkw", Phrases.warning(8, 5, true, 7, DirectionStyle.CLOCK))
        assertEquals("Auf zwölf Uhr eine Straßenbahn", Phrases.warning(11, 0, true, 12, DirectionStyle.CLOCK))
        assertEquals("Auf ein Uhr ein Einsatzfahrzeug", Phrases.emergency(0, true, 1, DirectionStyle.CLOCK))
        // Ohne Uhrzeit vom Pi oder ohne Fahrtrichtung bleibt es bei der bisherigen Angabe
        assertEquals("Hinten links ein Lkw", Phrases.warning(8, 5, true, null, DirectionStyle.CLOCK))
        assertEquals("Aus Norden ein Lkw", Phrases.warning(8, 0, false, 12, DirectionStyle.CLOCK))
        assertEquals("Hinten links ein Lkw", Phrases.warning(8, 5, true, 7, DirectionStyle.RELATIVE))

        // Zusatz aus der Straßenkarte
        assertEquals("Links ein Auto an der nächsten Einmündung", Phrases.warning(5, 6, true, junction = 1))
        assertEquals("Auf drei Uhr ein Lkw an der nächsten Kreuzung", Phrases.warning(8, 2, true, 3, DirectionStyle.CLOCK, 2))
        assertEquals("Links ein Auto", Phrases.warning(5, 6, true, junction = null))
        // Unbekannter Wert (neueres its-rx): kein Zusatz statt falscher Aussage
        assertEquals("Links ein Auto", Phrases.warning(5, 6, true, junction = 7))
        assertEquals("Baustelle in 150 Metern", Phrases.hazard(3, 152.0))
        assertEquals("Stauende in 40 Metern", Phrases.hazard(27, 38.0))
        assertEquals("Gefahrenstelle in 1,2 Kilometern", Phrases.hazard(8, 1234.0))
    }

    @Test
    fun warningLifecycleSpeaksOnlyOnNewsAndEscalation() {
        val policy = AlertPolicy()

        val start = policy.onEvent(event(EventKind.WARNING_START, Level.CAUTION))
        assertEquals("Links ein Auto", start.speech)
        assertEquals(Vibration.CAUTION, start.vibration)
        // Gelb: Hinweiston
        assertEquals(Tone.INFO, start.tone)

        // Nur Richtung geändert -> still
        assertTrue(policy.onEvent(event(EventKind.WARNING_UPDATE, Level.CAUTION, sector = 7)).isEmpty)

        // Eskalation -> dringend
        val danger = policy.onEvent(event(EventKind.WARNING_UPDATE, Level.DANGER, sector = 7))
        assertEquals("Vorne links ein Auto", danger.speech)
        assertTrue(danger.urgent)
        // Rot: harter Warnton
        assertEquals(Tone.ALARM, danger.tone)
        assertEquals(Vibration.DANGER, danger.vibration)

        // Entschärfung -> still
        assertTrue(policy.onEvent(event(EventKind.WARNING_UPDATE, Level.CAUTION, sector = 7)).isEmpty)

        // Anderes Objekt -> ansagen
        assertEquals("Rechts ein Lkw",
            policy.onEvent(event(EventKind.WARNING_UPDATE, Level.CAUTION, stationId = 2, stationType = 8, sector = 2)).speech)

        val end = policy.onEvent(event(EventKind.WARNING_END))
        assertNull(end.speech)
        assertEquals("", end.notification)
    }

    @Test
    fun brakingCarGetsAttentionInsteadOfWarning() {
        assertEquals("Aufmerksamkeit links", Phrases.attention(6, true))
        assertEquals("Aufmerksamkeit vorne rechts", Phrases.attention(1, true))
        assertEquals("Aufmerksamkeit auf neun Uhr", Phrases.attention(6, true, 9, DirectionStyle.CLOCK))
        assertEquals("Aufmerksamkeit aus Nordwesten", Phrases.attention(7, false))
        assertEquals("Aufmerksamkeit", Phrases.attention(null, true))

        val policy = AlertPolicy()
        val alarm = policy.onEvent(event(EventKind.WARNING_START, Level.DANGER))
        assertEquals(Tone.ALARM, alarm.tone)
        // Das Auto bremst für das Rad: neuer Hinweis, obwohl die Stufe sinkt
        val attention = policy.onEvent(event(EventKind.WARNING_UPDATE, Level.CAUTION).copy(yielding = true))
        assertEquals("Aufmerksamkeit links", attention.speech)
        assertEquals(Tone.ATTENTION, attention.tone)
        assertFalse(attention.urgent)
        // Unverändert: nichts Neues
        assertTrue(policy.onEvent(event(EventKind.WARNING_UPDATE, Level.CAUTION).copy(yielding = true)).isEmpty)
        // Bremse gelöst: wieder die gewöhnliche Warnung
        val again = policy.onEvent(event(EventKind.WARNING_UPDATE, Level.CAUTION))
        assertEquals("Links ein Auto", again.speech)
        assertEquals(Tone.INFO, again.tone)
    }

    @Test
    fun crossingPedestriansAreAnnouncedWhenEnabled() {
        assertEquals("Fußgänger kreuzen", Phrases.crossing(true))
        assertEquals("Fußgänger kreuzen beim Rechtsabbiegen", Phrases.crossing(true, SignalManeuvers.RIGHT))
        assertEquals("Fußgänger kreuzen beim Linksabbiegen", Phrases.crossing(true, SignalManeuvers.LEFT))
        assertEquals("Fußgänger kreuzen beim Abbiegen", Phrases.crossing(true, SignalManeuvers.LEFT or SignalManeuvers.RIGHT))
        assertEquals("Fußgänger kreuzen geradeaus und beim Rechtsabbiegen",
            Phrases.crossing(true, SignalManeuvers.STRAIGHT or SignalManeuvers.RIGHT))
        // Nennt das Ereignis niemanden, den diese Version kennt, gibt es nichts zu sagen
        assertNull(Phrases.crossing(false, SignalManeuvers.RIGHT))

        var enabled = true
        val policy = AlertPolicy(announceCrossing = { enabled })
        val crossing = event(EventKind.CROSSING).copy(crossingPedestrians = true, signalManeuvers = SignalManeuvers.RIGHT)
        val action = policy.onEvent(crossing)
        assertEquals("Fußgänger kreuzen beim Rechtsabbiegen", action.speech)
        assertEquals(Tone.INFO, action.tone)
        // Keine Warnung: weder Vibration noch Benachrichtigung
        assertEquals(null, action.vibration)
        assertEquals(null, action.notification)

        // Abgeschaltet: auch kein Ton – der wäre allein nicht zu deuten
        enabled = false
        assertTrue(policy.onEvent(crossing).isEmpty)
        enabled = true
        assertTrue(policy.onEvent(crossing.copy(crossingPedestrians = false)).isEmpty)
    }

    @Test
    fun wideOncomingHasItsOwnToneAndNoVibration() {
        assertEquals("Breiter Transporter kommt entgegen", Phrases.wideOncoming(7))
        assertEquals("Breites Auto kommt entgegen", Phrases.wideOncoming(5))
        assertEquals("Breiter Lkw kommt entgegen", Phrases.wideOncoming(8))
        assertEquals("Breites Fahrzeug kommt entgegen", Phrases.wideOncoming(0))

        var enabled = true
        val policy = AlertPolicy(announceWideOncoming = { enabled })
        val oncoming = event(EventKind.WIDE_ONCOMING, stationType = 7, sector = 0).copy(widthMeters = 2.4)
        val action = policy.onEvent(oncoming)
        assertEquals("Breiter Transporter kommt entgegen", action.speech)
        assertEquals(Tone.ONCOMING, action.tone)
        assertEquals(null, action.vibration)
        assertEquals(null, action.notification)
        // Eine laufende Warnung bleibt davon unberührt
        assertFalse(policy.warningActive)

        enabled = false
        assertTrue(policy.onEvent(oncoming).isEmpty)
    }

    @Test
    fun signalChangeIsAnnouncedWhenEnabled() {
        assertEquals("Noch fünf Sekunden bis Grün", Phrases.signalChange(true, 5.0))
        assertEquals("Noch fünf Sekunden bis Rot", Phrases.signalChange(false, 4.6))
        assertEquals("Noch vier Sekunden bis Grün für Linksabbieger", Phrases.signalChange(true, 3.8, SignalManeuvers.LEFT))
        assertEquals("Noch fünf Sekunden bis Rot für Linksabbieger und Geradeausfahrer",
            Phrases.signalChange(false, 5.0, SignalManeuvers.LEFT or SignalManeuvers.STRAIGHT))
        assertEquals("Noch eine Sekunde bis Grün für Rechtsabbieger", Phrases.signalChange(true, 1.2, SignalManeuvers.RIGHT))

        var enabled = true
        val policy = AlertPolicy(announceSignalChange = { enabled })
        val change = event(EventKind.SIGNAL_CHANGE).copy(signalToGreen = true, signalSeconds = 5.0, signalManeuvers = SignalManeuvers.LEFT)
        val action = policy.onEvent(change)
        assertEquals("Noch fünf Sekunden bis Grün für Linksabbieger", action.speech)
        assertEquals(Tone.INFO, action.tone)
        // Keine Warnung: weder Vibration noch Benachrichtigung
        assertEquals(null, action.vibration)
        assertEquals(null, action.notification)

        // Sprache aus: Der Hinweiston bleibt
        enabled = false
        val silent = policy.onEvent(change)
        assertNull(silent.speech)
        assertEquals(Tone.INFO, silent.tone)
        // Ohne Ziel (unvollständige Nachricht) wird nichts angesagt
        enabled = true
        assertTrue(policy.onEvent(event(EventKind.SIGNAL_CHANGE)).isEmpty)
    }

    @Test
    fun policyFollowsDirectionSetting() {
        var style = DirectionStyle.RELATIVE
        val policy = AlertPolicy(directionStyle = { style })
        val warning = EventMessage(EventKind.WARNING_START, Level.CAUTION, 1, 5, null, null, null, null, 6, true, clock = 9)
        assertEquals("Links ein Auto", policy.onEvent(warning).speech)

        // Umschalten wirkt ab der nächsten Ansage
        style = DirectionStyle.CLOCK
        assertEquals("Auf neun Uhr ein Auto", policy.onEvent(warning.copy(stationId = 2)).speech)
    }

    @Test
    fun emergencyAndHazard() {
        val policy = AlertPolicy()
        val emergency = policy.onEvent(event(EventKind.EMERGENCY_START, sector = 4))
        assertEquals("Hinten ein Einsatzfahrzeug", emergency.speech)
        assertEquals(Tone.INFO, emergency.tone)
        val hazard = policy.onEvent(event(EventKind.HAZARD_START, causeCode = 3, distance = 150.0))
        assertEquals("Baustelle in 150 Metern", hazard.speech)
        assertEquals(Tone.INFO, hazard.tone)
        assertTrue(policy.onEvent(event(EventKind.HAZARD_END)).isEmpty)
    }

    @Test
    fun trafficJamIsOnlyAnnouncedWhenEnabled() {
        var announce = false
        val policy = AlertPolicy(announceTrafficJam = { announce })
        val jam = event(EventKind.HAZARD_START, causeCode = 1, distance = 200.0)
        // Standard: nur anzeigen
        assertTrue(policy.onEvent(jam).isEmpty)
        // Andere Gefahren (hier: Stauende) werden immer angesagt
        assertEquals("Stauende in 200 Metern", policy.onEvent(event(EventKind.HAZARD_START, causeCode = 27, distance = 200.0)).speech)

        announce = true
        val announced = policy.onEvent(jam)
        assertEquals("Stau in 200 Metern", announced.speech)
        assertEquals(Tone.INFO, announced.tone)
    }

    @Test
    fun shortPhrases() {
        assertEquals("Neun Uhr!", Phrases.shortWarning(6, true, 9, DirectionStyle.CLOCK))
        assertEquals("Ein Uhr!", Phrases.shortWarning(0, true, 1, DirectionStyle.CLOCK))
        assertEquals("Hinten links!", Phrases.shortWarning(5, true, 7, DirectionStyle.RELATIVE))
        // Ohne Uhrzeit bzw. ohne Fahrtrichtung wie bei der vollständigen Ansage
        assertEquals("Links!", Phrases.shortWarning(6, true, null, DirectionStyle.CLOCK))
        assertEquals("Aus Nordwesten!", Phrases.shortWarning(7, false, 11, DirectionStyle.CLOCK))
        assertEquals("Achtung!", Phrases.shortWarning(null, true))
    }

    @Test
    fun speechIsConfiguredPerWarningLevel() {
        var caution = WarningSpeech.OFF
        var danger = WarningSpeech.SHORT
        val policy = AlertPolicy(cautionSpeech = { caution }, dangerSpeech = { danger })

        // Gelb stumm: Ton, Vibration und Benachrichtigung bleiben
        val yellow = policy.onEvent(event(EventKind.WARNING_START, Level.CAUTION))
        assertNull(yellow.speech)
        assertEquals(Tone.INFO, yellow.tone)
        assertEquals(Vibration.CAUTION, yellow.vibration)
        assertEquals("Links ein Auto", yellow.notification)
        // "Aufmerksamkeit" gehört zu Gelb
        val yielding = policy.onEvent(event(EventKind.WARNING_UPDATE, Level.CAUTION).copy(yielding = true))
        assertNull(yielding.speech)
        assertEquals(Tone.ATTENTION, yielding.tone)

        // Rot kurz
        val red = policy.onEvent(event(EventKind.WARNING_UPDATE, Level.DANGER))
        assertEquals("Links!", red.speech)
        assertTrue(red.urgent)
        assertEquals(Tone.ALARM, red.tone)
        assertEquals("Links ein Auto", red.notification)
        policy.onEvent(event(EventKind.WARNING_END))

        // Umgekehrt: Gelb vollständig, Rot stumm
        caution = WarningSpeech.FULL
        danger = WarningSpeech.OFF
        assertEquals("Links ein Auto", policy.onEvent(event(EventKind.WARNING_START, Level.CAUTION)).speech)
        assertEquals("Aufmerksamkeit links", policy.onEvent(event(EventKind.WARNING_UPDATE, Level.CAUTION).copy(yielding = true)).speech)
        val silentRed = policy.onEvent(event(EventKind.WARNING_UPDATE, Level.DANGER))
        assertNull(silentRed.speech)
        assertEquals(Tone.ALARM, silentRed.tone)
        assertEquals(Vibration.DANGER, silentRed.vibration)
    }

    @Test
    fun hazardSpeechCanBeSwitchedOff() {
        var announce = false
        val policy = AlertPolicy(announceHazards = { announce }, announceTrafficJam = { true })
        // Sprache aus: Hinweiston (und beim Einsatzfahrzeug die Vibration) bleiben
        val hazard = policy.onEvent(event(EventKind.HAZARD_START, causeCode = 3, distance = 152.0))
        assertNull(hazard.speech)
        assertEquals(Tone.INFO, hazard.tone)
        val emergency = policy.onEvent(event(EventKind.EMERGENCY_START))
        assertNull(emergency.speech)
        assertEquals(Tone.INFO, emergency.tone)
        assertEquals(Vibration.CAUTION, emergency.vibration)
        // Warnungen vor Fahrzeugen hängen nicht daran
        assertEquals("Links ein Auto", policy.onEvent(event(EventKind.WARNING_START, Level.CAUTION)).speech)

        announce = true
        assertEquals("Baustelle in 150 Metern", policy.onEvent(event(EventKind.HAZARD_START, causeCode = 3, distance = 152.0)).speech)
        assertEquals("Links ein Einsatzfahrzeug", policy.onEvent(event(EventKind.EMERGENCY_START)).speech)
    }

    @Test
    fun notificationsCanBeSwitchedOff() {
        var show = false
        val policy = AlertPolicy(showNotifications = { show })
        val start = policy.onEvent(event(EventKind.WARNING_START, Level.DANGER))
        assertNull(start.notification)
        // Ansage, Ton und Vibration bleiben
        assertEquals("Links ein Auto", start.speech)
        assertEquals(Tone.ALARM, start.tone)
        assertEquals(Vibration.DANGER, start.vibration)
        // Eine noch stehende Benachrichtigung wird weiter zurückgenommen
        assertEquals("", policy.onEvent(event(EventKind.WARNING_END)).notification)

        show = true
        assertEquals("Links ein Auto", policy.onEvent(event(EventKind.WARNING_START, Level.CAUTION)).notification)
    }

    private fun vehicle(level: Level, distance: Double?, yielding: Boolean = false) =
        ObjectInfo(1, 5, distance, null, null, null, null, level, null, lightBar = false, siren = false, yielding = yielding)

    @Test
    fun proximityBeepGetsFasterWithDistance() {
        assertNull(ProximityBeep.patternFor(emptyList()))
        // Unkritische und bremsende Fahrzeuge piepsen nicht
        assertNull(ProximityBeep.patternFor(listOf(vehicle(Level.NONE, 8.0), vehicle(Level.CAUTION, 8.0, yielding = true))))

        val far = ProximityBeep.patternFor(listOf(vehicle(Level.CAUTION, 60.0)))!!
        val middle = ProximityBeep.patternFor(listOf(vehicle(Level.CAUTION, 22.5)))!!
        val near = ProximityBeep.patternFor(listOf(vehicle(Level.CAUTION, 3.0)))!!
        assertFalse(far.alarm)
        assertEquals(1000L, far.intervalMillis)
        assertEquals(575L, middle.intervalMillis)
        assertEquals(150L, near.intervalMillis)
        // Das nächste Fahrzeug bestimmt den Takt; ohne Entfernung der langsamste
        assertEquals(near, ProximityBeep.patternFor(listOf(vehicle(Level.CAUTION, 30.0), vehicle(Level.CAUTION, 3.0), vehicle(Level.NONE, 1.0))))
        assertEquals(far, ProximityBeep.patternFor(listOf(vehicle(Level.CAUTION, null))))

        // Rote Warnung: lang gezogener Warnton, egal wie weit
        val danger = ProximityBeep.patternFor(listOf(vehicle(Level.CAUTION, 3.0), vehicle(Level.DANGER, 35.0)))!!
        assertTrue(danger.alarm)
        assertEquals(800L, danger.intervalMillis)
    }
}
