// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.settings

import android.content.Context

/**
 * Wie Richtungen angesagt und angezeigt werden
 */
enum class DirectionStyle(val key: String) {
    // "Hinten links"
    RELATIVE("relative"),
    // "Auf sieben Uhr" (12 Uhr = vorn)
    CLOCK("clock");

    companion object {
        fun fromKey(key: String?): DirectionStyle = entries.firstOrNull { it.key == key } ?: RELATIVE
    }
}

/**
 * Sprachausgabe für eine Warnstufe. Die Töne (Piepsen nach Abstand, Warnton) laufen unabhängig davon.
 */
enum class WarningSpeech(val key: String) {
    // "Auf neun Uhr ein Auto"
    FULL("full"),
    // "Neun Uhr!"
    SHORT("short"),
    OFF("off");

    companion object {
        fun fromKey(key: String?, fallback: WarningSpeech = FULL): WarningSpeech = entries.firstOrNull { it.key == key } ?: fallback
    }
}

/**
 * Ausschnitt des Lagebilds: wie weit man vom eigenen Symbol bis zum Bildrand sieht
 */
enum class MapRange(val key: String) {
    // Nach Tempo: im Stand nah, bei schneller Fahrt weit
    AUTO("auto"),
    NEAR("near"),
    MEDIUM("medium"),
    FAR("far");

    companion object {
        fun fromKey(key: String?): MapRange = entries.firstOrNull { it.key == key } ?: AUTO
    }
}

/**
 * Woher die Fahrtrichtung kommt, wenn das Smartphone die Position liefert
 */
enum class HeadingSource(val key: String) {
    // Nur aus der Bewegung (GNSS-Kurs): im Stand eingefroren
    GNSS("gnss"),
    // GNSS plus Gyroskop: auch im Stand und in Kurven, dazu die Drehrate
    FUSED("fused");

    companion object {
        fun fromKey(key: String?): HeadingSource = entries.firstOrNull { it.key == key } ?: GNSS
    }
}

/**
 * Als was man unterwegs ist – bestimmt, welche Ampelsignale its-rx auswählt.
 * Die Codes gehen so durchs Protokoll (config.role).
 */
enum class RoadUserRole(val key: String, val code: Int) {
    CYCLIST("cyclist", 0),
    CAR("car", 1),
    PEDESTRIAN("pedestrian", 2);

    companion object {
        fun fromKey(key: String?): RoadUserRole = entries.firstOrNull { it.key == key } ?: CYCLIST
    }
}

/**
 * Womit man unterwegs ist. Bestimmt Piktogramm und Rolle; E-Scooter verhalten sich wie Fahrräder
 * (auch auf Radwegen), Motorräder wie Autos.
 */
enum class TravelMode(val key: String, val role: RoadUserRole) {
    BICYCLE("bicycle", RoadUserRole.CYCLIST),
    E_SCOOTER("eScooter", RoadUserRole.CYCLIST),
    PEDESTRIAN("pedestrian", RoadUserRole.PEDESTRIAN),
    CAR("car", RoadUserRole.CAR),
    MOTORCYCLE("motorcycle", RoadUserRole.CAR);

    companion object {
        /**
         * @param legacyRoleKey Rolle aus einer früheren Version, die nur drei Rollen kannte
         */
        fun fromKey(key: String?, legacyRoleKey: String? = null): TravelMode =
            entries.firstOrNull { it.key == key } ?: when (RoadUserRole.fromKey(legacyRoleKey)) {
                RoadUserRole.CYCLIST -> BICYCLE
                RoadUserRole.CAR -> CAR
                RoadUserRole.PEDESTRIAN -> PEDESTRIAN
            }
    }
}

/**
 * Fest eingestellte Position für Tests – ersetzt das Smartphone-GPS
 */
data class SimulationSettings(
    val enabled: Boolean = false,
    val latitudeDeg: Double = 52.5163,
    val longitudeDeg: Double = 13.3777,
    val headingDeg: Double = 0.0,
    val speedKmh: Double = 0.0,
) {
    val isValid: Boolean
        get() = latitudeDeg in -90.0..90.0 && longitudeDeg in -180.0..180.0
            && headingDeg >= 0.0 && headingDeg < 360.0 && speedKmh in 0.0..MAX_SPEED_KMH

    companion object {
        const val MAX_SPEED_KMH = 140.0
    }
}

data class WarnerSettings(
    val directionStyle: DirectionStyle = DirectionStyle.RELATIVE,
    /*
      * Sprachausgabe je Warnstufe (Gelb, Rot). Zurückhaltend als Vorgabe: Gelb kommt oft und bleibt
      * beim Ton, Rot meldet sich knapp. Wer mehr hören will, stellt es in den Einstellungen um.
      */
    val cautionSpeech: WarningSpeech = WarningSpeech.OFF,
    val dangerSpeech: WarningSpeech = WarningSpeech.SHORT,
    // Einsatzfahrzeuge und Gefahrenstellen ansagen; aus: nur der Hinweiston
    val announceHazards: Boolean = true,
    // Zustand ansagen: "Warner verbunden", "Verbindung verloren", "Funkempfänger nicht bereit"
    val announceInfo: Boolean = false,
    // Klick-Klack wie ein Blinker, solange das Gyroskop eine Kurve misst (nur mit Fahrtrichtung "GNSS + Gyroskop")
    val turnClick: Boolean = false,
    // Warnungen zusätzlich als Benachrichtigung des Systems einblenden (Banner, Sperrbildschirm)
    val showNotifications: Boolean = false,
    // Bei ausgeschaltetem oder gesperrtem Bildschirm aufwecken und das Lagebild zeigen – unabhängig vom Banner
    val wakeScreen: Boolean = true,
    val mapRange: MapRange = MapRange.AUTO,
    // Unkritische Fahrzeuge im Lagebild zeigen (klein und grau)
    val showOtherVehicles: Boolean = true,
    val headingSource: HeadingSource = HeadingSource.GNSS,
    // Bremsen und Anfahren aus dem Accelerometer in die Bewertung geben (nur bei Position vom Smartphone)
    val useAcceleration: Boolean = true,
    /*
     * Eigene CAMs senden (docs/senden.md). Vorgabe aus, und zwar bewusst: Dabei geht die eigene
     * Position unsigniert und im Klartext über Funk. Wirksam nur mit einer Firmware, die senden
     * kann – die Betriebsfirmware kann es nicht.
     */
    val transmit: Boolean = false,
    val simulation: SimulationSettings = SimulationSettings(),
    val mode: TravelMode = TravelMode.BICYCLE,
    // Staumeldungen (DENM "Verkehrslage") ansagen; angezeigt werden sie immer
    val announceTrafficJam: Boolean = false,
    // "Noch fünf Sekunden bis Grün": nur bei Ampeln, die eine verlässliche Restzeit senden; aus: nur der Hinweiston
    val announceSignalChange: Boolean = true,
    // "Fußgänger kreuzen": beim Sprung der eigenen Ampel auf Grün, wenn eine gekreuzte Furt ebenfalls Grün hat
    val announceCrossing: Boolean = true,
    // "Breiter Transporter kommt entgegen": gegen die Einbahnstraße, wenn ein breites Fahrzeug entgegenkommt
    val announceWideOncoming: Boolean = true,
    // Importierte Offline-Karte unter das Lagebild legen
    val showMap: Boolean = true,
    // Ampeln aller Zufahrten und Furten der nächsten Kreuzung ins Lagebild zeichnen (its-rx schickt sie nur auf Bestellung)
    val showJunction: Boolean = false,
    // Hinweis beim Start der App (experimentell, Verkehrsregeln gelten, Blick auf die Straße)
    val showStartNotice: Boolean = true,
    // Einrichtung beim ersten Start durchlaufen (Menü → Einrichtung holt sie zurück)
    val onboardingDone: Boolean = false,
) {
    // Geht so durchs Protokoll und an die Anzeige
    val role: RoadUserRole get() = mode.role
}

/**
 * Einstellungen der App, abgelegt in den SharedPreferences
 */
object AppSettings {
    private const val FILE = "settings"
    private const val KEY_DIRECTION_STYLE = "directionStyle"
    // Frühere Sammel-Einstellung (full, short, tones): liefert nur noch die Voreinstellung der einzelnen Schalter
    private const val KEY_LEGACY_ANNOUNCEMENT_MODE = "announcementMode"
    private const val KEY_CAUTION_SPEECH = "cautionSpeech"
    private const val KEY_DANGER_SPEECH = "dangerSpeech"
    private const val KEY_ANNOUNCE_HAZARDS = "announceHazards"
    private const val KEY_ANNOUNCE_INFO = "announceInfo"
    private const val KEY_SHOW_NOTIFICATIONS = "showNotifications"
    private const val KEY_WAKE_SCREEN = "wakeScreen"
    private const val KEY_TURN_CLICK = "turnClick"
    private const val KEY_MAP_RANGE = "mapRange"
    private const val KEY_SHOW_OTHER_VEHICLES = "showOtherVehicles"
    private const val KEY_HEADING_SOURCE = "headingSource"
    private const val KEY_USE_ACCELERATION = "useAcceleration"
    private const val KEY_TRANSMIT = "transmit"
    // Frühere Auswahl aus drei Rollen: liefert nur noch die Voreinstellung für den Modus
    private const val KEY_LEGACY_ROLE = "role"
    private const val KEY_MODE = "mode"
    private const val KEY_SHOW_START_NOTICE = "showStartNotice"
    private const val KEY_ONBOARDING_DONE = "onboardingDone"
    private const val KEY_ANNOUNCE_TRAFFIC_JAM = "announceTrafficJam"
    private const val KEY_ANNOUNCE_SIGNAL_CHANGE = "announceSignalChange"
    private const val KEY_ANNOUNCE_CROSSING = "announceCrossing"
    private const val KEY_ANNOUNCE_WIDE_ONCOMING = "announceWideOncoming"
    private const val KEY_SHOW_MAP = "showMap"
    private const val KEY_SHOW_JUNCTION = "showJunction"
    private const val KEY_SIMULATION_ENABLED = "simulationEnabled"
    private const val KEY_SIMULATION_LATITUDE = "simulationLatitude"
    private const val KEY_SIMULATION_LONGITUDE = "simulationLongitude"
    private const val KEY_SIMULATION_HEADING = "simulationHeading"
    private const val KEY_SIMULATION_SPEED = "simulationSpeedKmh"

    fun load(context: Context): WarnerSettings {
        val preferences = context.getSharedPreferences(FILE, Context.MODE_PRIVATE)
        val defaults = SimulationSettings()
        // Als Text gespeichert: SharedPreferences kennt kein Double
        fun number(key: String, fallback: Double) = preferences.getString(key, null)?.toDoubleOrNull() ?: fallback
        val simulation = SimulationSettings(
            enabled = preferences.getBoolean(KEY_SIMULATION_ENABLED, false),
            latitudeDeg = number(KEY_SIMULATION_LATITUDE, defaults.latitudeDeg),
            longitudeDeg = number(KEY_SIMULATION_LONGITUDE, defaults.longitudeDeg),
            headingDeg = number(KEY_SIMULATION_HEADING, defaults.headingDeg),
            speedKmh = number(KEY_SIMULATION_SPEED, defaults.speedKmh),
        )
        /*
         * Vor den Einzelschaltern gab es einen Modus für alles. Wer ihn gesetzt hatte, behält sein
         * Verhalten; eine frische Installation bekommt die heutigen Vorgaben aus WarnerSettings().
         */
        val legacyMode = preferences.getString(KEY_LEGACY_ANNOUNCEMENT_MODE, null)
        val legacyTonesOnly = legacyMode == "tones"
        val fresh = WarnerSettings()
        fun speechFallback(current: WarningSpeech) = when (legacyMode) {
            "short" -> WarningSpeech.SHORT
            "tones" -> WarningSpeech.OFF
            "full" -> WarningSpeech.FULL
            else -> current
        }
        fun announceFallback(current: Boolean) = if (legacyMode == null) current else !legacyTonesOnly
        return WarnerSettings(
            directionStyle = DirectionStyle.fromKey(preferences.getString(KEY_DIRECTION_STYLE, null)),
            cautionSpeech = WarningSpeech.fromKey(preferences.getString(KEY_CAUTION_SPEECH, null),
                                                  speechFallback(fresh.cautionSpeech)),
            dangerSpeech = WarningSpeech.fromKey(preferences.getString(KEY_DANGER_SPEECH, null),
                                                 speechFallback(fresh.dangerSpeech)),
            announceHazards = preferences.getBoolean(KEY_ANNOUNCE_HAZARDS, announceFallback(fresh.announceHazards)),
            announceInfo = preferences.getBoolean(KEY_ANNOUNCE_INFO, announceFallback(fresh.announceInfo)),
            showNotifications = preferences.getBoolean(KEY_SHOW_NOTIFICATIONS, false),
            wakeScreen = preferences.getBoolean(KEY_WAKE_SCREEN, true),
            turnClick = preferences.getBoolean(KEY_TURN_CLICK, false),
            transmit = preferences.getBoolean(KEY_TRANSMIT, false),
            mapRange = MapRange.fromKey(preferences.getString(KEY_MAP_RANGE, null)),
            showOtherVehicles = preferences.getBoolean(KEY_SHOW_OTHER_VEHICLES, true),
            headingSource = HeadingSource.fromKey(preferences.getString(KEY_HEADING_SOURCE, null)),
            useAcceleration = preferences.getBoolean(KEY_USE_ACCELERATION, true),
            // Kaputte gespeicherte Werte nie verwenden
            simulation = if (simulation.isValid) simulation else defaults,
            mode = TravelMode.fromKey(preferences.getString(KEY_MODE, null), preferences.getString(KEY_LEGACY_ROLE, null)),
            announceTrafficJam = preferences.getBoolean(KEY_ANNOUNCE_TRAFFIC_JAM, false),
            announceSignalChange = preferences.getBoolean(KEY_ANNOUNCE_SIGNAL_CHANGE, !legacyTonesOnly),
            announceCrossing = preferences.getBoolean(KEY_ANNOUNCE_CROSSING, true),
            announceWideOncoming = preferences.getBoolean(KEY_ANNOUNCE_WIDE_ONCOMING, true),
            showMap = preferences.getBoolean(KEY_SHOW_MAP, true),
            showJunction = preferences.getBoolean(KEY_SHOW_JUNCTION, false),
            showStartNotice = preferences.getBoolean(KEY_SHOW_START_NOTICE, true),
            onboardingDone = preferences.getBoolean(KEY_ONBOARDING_DONE, false),
        )
    }

    fun save(context: Context, settings: WarnerSettings) {
        context.getSharedPreferences(FILE, Context.MODE_PRIVATE).edit()
            .putString(KEY_DIRECTION_STYLE, settings.directionStyle.key)
            .remove(KEY_LEGACY_ANNOUNCEMENT_MODE)
            .putString(KEY_CAUTION_SPEECH, settings.cautionSpeech.key)
            .putString(KEY_DANGER_SPEECH, settings.dangerSpeech.key)
            .putBoolean(KEY_ANNOUNCE_HAZARDS, settings.announceHazards)
            .putBoolean(KEY_ANNOUNCE_INFO, settings.announceInfo)
            .putBoolean(KEY_SHOW_NOTIFICATIONS, settings.showNotifications)
            .putBoolean(KEY_WAKE_SCREEN, settings.wakeScreen)
            .putBoolean(KEY_TURN_CLICK, settings.turnClick)
            .putBoolean(KEY_TRANSMIT, settings.transmit)
            .putString(KEY_MAP_RANGE, settings.mapRange.key)
            .putBoolean(KEY_SHOW_OTHER_VEHICLES, settings.showOtherVehicles)
            .putString(KEY_HEADING_SOURCE, settings.headingSource.key)
            .putBoolean(KEY_USE_ACCELERATION, settings.useAcceleration)
            .putString(KEY_MODE, settings.mode.key)
            .remove(KEY_LEGACY_ROLE)
            .putBoolean(KEY_ANNOUNCE_TRAFFIC_JAM, settings.announceTrafficJam)
            .putBoolean(KEY_ANNOUNCE_SIGNAL_CHANGE, settings.announceSignalChange)
            .putBoolean(KEY_ANNOUNCE_CROSSING, settings.announceCrossing)
            .putBoolean(KEY_ANNOUNCE_WIDE_ONCOMING, settings.announceWideOncoming)
            .putBoolean(KEY_SHOW_MAP, settings.showMap)
            .putBoolean(KEY_SHOW_JUNCTION, settings.showJunction)
            .putBoolean(KEY_SHOW_START_NOTICE, settings.showStartNotice)
            .putBoolean(KEY_ONBOARDING_DONE, settings.onboardingDone)
            .putBoolean(KEY_SIMULATION_ENABLED, settings.simulation.enabled)
            .putString(KEY_SIMULATION_LATITUDE, settings.simulation.latitudeDeg.toString())
            .putString(KEY_SIMULATION_LONGITUDE, settings.simulation.longitudeDeg.toString())
            .putString(KEY_SIMULATION_HEADING, settings.simulation.headingDeg.toString())
            .putString(KEY_SIMULATION_SPEED, settings.simulation.speedKmh.toString())
            .apply()
    }
}
