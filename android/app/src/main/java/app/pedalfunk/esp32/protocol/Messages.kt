// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.protocol

import app.pedalfunk.esp32.map.MapRegion
import kotlin.math.roundToLong

/*
 * Nachrichten des CBOR-Protokolls – Schema siehe src/protocol/message_cbor.hpp. Geteilt mit its-rx:
 * Dieselben Nachrichten kommen aus der Engine in der App und aus its-rx auf dem Pi.
 * Skalierungen: Winkel 1/10 Grad, Distanz 1/10 m, Zeit 1/10 s, Geschwindigkeit cm/s, Position 1e-7 Grad.
 */

enum class Level(val key: String) {
    NONE("none"), CAUTION("caution"), DANGER("danger");

    companion object {
        fun fromCode(code: Int?): Level = entries.getOrElse(code ?: 0) { NONE }
    }
}

enum class EgoSource { NONE, GPSD, PHONE, STATIC;
    companion object {
        fun fromCode(code: Int?): EgoSource = entries.getOrElse(code ?: 0) { NONE }
    }
}

enum class EventKind {
    WARNING_START, WARNING_UPDATE, WARNING_END,
    EMERGENCY_START, EMERGENCY_END,
    HAZARD_START, HAZARD_END,
    // Ein Signal der eigenen Zufahrt wechselt gleich
    SIGNAL_CHANGE,
    // Die eigene Ampel ist auf Grün gesprungen, auf dem eigenen Weg hat aber noch jemand Grün
    CROSSING,
    // In der Einbahnstraße kommt ein breites Fahrzeug entgegen (einmal je Fahrzeug, ohne Ende)
    WIDE_ONCOMING;

    companion object {
        fun fromCode(code: Int?): EventKind? = code?.let { entries.getOrNull(it) }
    }
}

/**
 * ETSI StationType -> Schlüssel wie stationTypeKey() in its-rx (für die Web-Anzeige)
 */
object StationTypes {
    private val keys = listOf(
        "unknown", "pedestrian", "cyclist", "moped", "motorcycle", "passengerCar", "bus", "lightTruck",
        "heavyTruck", "trailer", "specialVehicle", "tram", "lightVruVehicle", "animal", "agricultural", "roadSideUnit",
    )

    fun key(code: Int): String = keys.getOrElse(code) { "unknown" }

    const val ROAD_SIDE_UNIT = 15
}

/**
 * DENM causeCode -> Schlüssel wie causeCodeKey() in its-rx
 */
object CauseCodes {
    private val keys = mapOf(
        1 to "trafficCondition", 2 to "accident", 3 to "roadworks", 4 to "detectedRoadworks", 5 to "impassability",
        6 to "adverseWeatherAdhesion", 7 to "aquaplaning", 9 to "hazardousSurfaceCondition", 10 to "obstacleOnTheRoad",
        11 to "animalOnTheRoad", 12 to "humanPresenceOnTheRoad", 14 to "wrongWayDriving",
        15 to "rescueAndRecoveryWorkInProgress", 17 to "adverseWeatherExtremeWeather", 18 to "adverseWeatherVisibility",
        19 to "adverseWeatherPrecipitation", 26 to "slowVehicle", 27 to "dangerousEndOfQueue",
        28 to "publicTransportVehicleApproaching", 91 to "vehicleBreakdown", 92 to "postCrash", 93 to "humanProblem",
        94 to "stationaryVehicle", 95 to "emergencyVehicleApproaching", 96 to "dangerousCurve", 97 to "collisionRisk",
        98 to "signalViolation", 99 to "dangerousSituation",
    )

    fun key(code: Int?): String? = code?.let { keys[it] }
}

/**
 * Signalzustand (MovementPhaseState) -> Schlüssel wie signalPhaseKey() in its-rx
 */
object SignalPhases {
    private val keys = listOf(
        "unavailable", "dark", "flashing-red", "red", "red-amber",
        "green-permissive", "green", "amber-permissive", "amber", "flashing-amber",
    )

    fun key(code: Int): String = keys.getOrElse(code) { "unavailable" }
}

/**
 * Fahrtrichtung über die Kreuzung -> Schlüssel wie maneuverKey() in its-rx
 */
object Maneuvers {
    private val keys = listOf("straight", "left", "right")

    fun key(code: Int): String? = keys.getOrNull(code)
}

sealed interface ProtocolMessage

/**
 * Firmware des ESP32 am USB, wie sie der Status meldet (docs/esp32.md, Typ 0x02)
 *
 * @param minimumAppVersionCode kleinster versionCode der App, der zu dieser Firmware passt;
 *     null bei Firmware vor 0.3 – die sagt darüber nichts
 */
data class EspFirmware(
    val major: Int,
    val minor: Int,
    val patch: Int,
    val protocolVersion: Int,
    val minimumAppVersionCode: Int?,
    /*
     * Dieser ESP ist zum Senden gebaut (docs/senden.md). Die Betriebsfirmware ist es nicht, und
     * eine Firmware vor 0.5 sagt dazu nichts. Ohne das darf die App das Senden nicht anbieten:
     * Einschalten hätte keine Wirkung.
     */
    val transmitCapable: Boolean = false,
    /**
     * Betriebsart (docs/senden.md): Diese Firmware kann zur Laufzeit zwischen dem ITS-Kanal und
     * dem TX-Testmodus im SRD-Band umschalten, und sie läuft gerade im Testmodus. Eine Firmware
     * vor 0.6 sagt dazu nichts – dann bleibt es bei der gebauten Frequenz.
     */
    val modeSwitchable: Boolean = false,
    val txTestMode: Boolean = false,
    val normalMhz: Int = 0,
    val testMhz: Int = 0,
) {
    val version: String get() = "$major.$minor.$patch"

    /** Die Frequenz, auf der der ESP gerade hört – 0, wenn die Firmware sie nicht meldet */
    val currentMhz: Int get() = if (txTestMode) testMhz else normalMhz
}

data class StatusMessage(
    val version: Int,
    val egoSource: EgoSource,
    val egoFix: Boolean,
    val frames: Long,
    val cam: Long,
    val denm: Long,
    val undecodable: Long,
    val routerDrops: Long,
    val suppressedTx: Long,
    val egoRejected: Long,
    // false: Der Funkempfänger meldet sich nicht (ESP nicht bereit, am Pi: Karte nicht gesteckt)
    val radioUp: Boolean = true,
    val spatem: Long = 0,
    val mapem: Long = 0,
    // Bitmaske, siehe StatusFeatures; 0 bei älterem its-rx
    val features: Int = 0,
    // Rolle, nach der its-rx gerade die Ampeln auswählt (Code wie config.role); null bei älterem its-rx
    val role: Int? = null,
    // Ein Szenario des Simulators läuft oder die Position ist fest eingestellt: nicht echt
    val simulation: Boolean = false,
    // Regionskarten, die its-rx geladen hat: Dateinamen ohne ".cbrm" ("DE-NW-5ca3a173d3796543")
    val loadedMaps: List<String> = emptyList(),
    // Firmware des ESP am USB; null, solange sich keiner gemeldet hat
    val espFirmware: EspFirmware? = null,
) : ProtocolMessage {
    val supportsEgoExtensions: Boolean get() = features and StatusFeatures.EGO_EXTENSIONS != 0
    val supportsConfig: Boolean get() = features and StatusFeatures.CLIENT_CONFIG != 0
    val supportsEgoSimulated: Boolean get() = features and StatusFeatures.EGO_SIMULATED != 0
    val supportsJunction: Boolean get() = features and StatusFeatures.JUNCTION != 0
    val supportsMapOrder: Boolean get() = features and StatusFeatures.MAP_ORDER != 0
    val supportsTransmit: Boolean get() = features and StatusFeatures.TRANSMIT != 0
}

/**
 * Bits im Feld "who" eines CROSSING-Ereignisses
 */
object CrossingParties {
    const val PEDESTRIANS = 1 shl 0
}

object StatusFeatures {
    // its-rx versteht yawRate und headingTrusted in der Positionsmeldung
    const val EGO_EXTENSIONS = 1 shl 0
    // its-rx versteht die config-Nachricht (Rolle)
    const val CLIENT_CONFIG = 1 shl 1
    // its-rx versteht simulated in der Positionsmeldung und zieht eine solche Position dem eigenen GNSS vor
    const val EGO_SIMULATED = 1 shl 2
    // its-rx schickt auf Bestellung (config) alle Zufahrten und Furten der nächsten Kreuzung
    const val JUNCTION = 1 shl 3
    // its-rx nimmt die Karten-Bestellung an (ein Lade-Dienst ist eingerichtet)
    const val MAP_ORDER = 1 shl 4
    /*
     * Die Engine kann eigene CAMs erzeugen und erwartet, dass die App espWrite-Nachrichten an den
     * ESP durchschiebt (docs/senden.md). Ohne dieses Bit darf die App das Senden nicht anbieten.
     */
    const val TRANSMIT = 1 shl 5
}

data class EventMessage(
    val kind: EventKind,
    val level: Level,
    val stationId: Long,
    val stationType: Int,
    val sequenceNumber: Int?,
    val causeCode: Int?,
    val distanceMeters: Double?,
    val timeToConflict: Double?,
    val sector: Int?,
    val relativeSector: Boolean,
    // Richtung als Uhrzeit 1..12 (12 = vorn); fehlt ohne Fahrtrichtung und bei älterem its-rx
    val clock: Int? = null,
    // Fahrzeug trifft an der nächsten Einmündung (1) bzw. Kreuzung (2) auf die eigene Straße; null = keine Aussage
    val junction: Int? = null,
    // Das Fahrzeug bremst für das Rad oder steht schon: Hinweis "Aufmerksamkeit" statt Warnung
    val yielding: Boolean = false,
    // Nur SIGNAL_CHANGE: wohin die Ampel wechselt (true = Grün), in wie vielen Sekunden und für welche
    // Fahrtrichtungen (Bitmaske, siehe SignalManeuvers; 0 = für alle Richtungen der Zufahrt)
    val signalToGreen: Boolean? = null,
    val signalSeconds: Double? = null,
    val signalManeuvers: Int = 0,
    // Nur CROSSING: Fußgänger haben auf einer gekreuzten Furt Grün. Wo, steht in signalManeuvers (0 = überall).
    val crossingPedestrians: Boolean = false,
    // Nur WIDE_ONCOMING: gemeldete Breite des Fahrzeugs
    val widthMeters: Double? = null,
) : ProtocolMessage

object SignalManeuvers {
    const val STRAIGHT = 1 shl 0
    const val LEFT = 1 shl 1
    const val RIGHT = 1 shl 2
}

data class ObjectInfo(
    val stationId: Long,
    val stationType: Int,
    val distanceMeters: Double?,
    val bearingDeg: Double?,
    val relativeBearingDeg: Double?,
    val speedMps: Double?,
    val headingDeg: Double?,
    val level: Level,
    val timeToConflict: Double?,
    val lightBar: Boolean,
    val siren: Boolean,
    val accelerationMps2: Double? = null,
    val brake: Boolean = false,
    val gas: Boolean = false,
    val reversing: Boolean = false,
    val indicatorLeft: Boolean = false,
    val indicatorRight: Boolean = false,
    // Bremst für das Rad oder steht schon: Hinweis statt Warnung
    val yielding: Boolean = false,
    // Maße nur, wenn das Fahrzeug sie selbst meldet
    val lengthMeters: Double? = null,
    val widthMeters: Double? = null,
    // Breites Fahrzeug kommt in der Einbahnstraße entgegen
    val wideOncoming: Boolean = false,
    /*
     * Der von der Karte vorhergesagte Weg, den die Bewertung benutzt hat: Versatz in Metern ab der Position
     * des Fahrzeugs (Ost/Nord, erster Punkt 0/0). Leer, wenn das Fahrzeug nicht warnt oder die Karte den
     * Weg nicht kennt.
     */
    val predictedPath: List<Pair<Double, Double>> = emptyList(),
)

data class HazardInfo(
    val stationId: Long,
    val causeCode: Int?,
    val distanceMeters: Double?,
    val bearingDeg: Double?,
    val relativeBearingDeg: Double?,
)

data class SignalInfo(
    val maneuver: Int,
    val phase: Int,
    // Nur wenn die Anlage Restzeiten sendet
    val remainingSeconds: Double? = null,
    // true: remainingSeconds ist nur das früheste Ende
    val remainingIsMinimum: Boolean = false,
    // true: Auf diesem Weg kreuzt man eine Furt, an der Fußgänger gerade Grün haben
    val pedestrians: Boolean = false,
)

/**
 * Ampel der Zufahrt, auf der das Rad unterwegs ist
 */
data class TrafficLightInfo(
    val stationId: Long,
    val distanceMeters: Double?,
    val signals: List<SignalInfo>,
    // true: Fußgängerfurt (Entfernung bis zum Bordstein) statt Zufahrt
    val crosswalk: Boolean = false,
)

/**
 * Art eines Elements der Kreuzungssicht (Codes wie im Protokoll)
 */
object JunctionKinds {
    private val keys = listOf("motor", "cycle", "other", "crosswalk")

    fun key(code: Int): String? = keys.getOrNull(code)
}

/**
 * Zufahrts-Fahrstreifen oder Fußgängerfurt in der Kreuzungssicht, ohne Signalzustand
 */
data class JunctionElementInfo(
    val kind: Int,
    // Je Fahrtrichtung ein Signal (Furt: eines)
    val maneuvers: List<Int>,
    // Meter nach Osten und Norden ab dem Referenzpunkt. Zufahrt: der erste Punkt liegt an der Haltlinie.
    val points: List<Pair<Double, Double>>,
)

/**
 * Geometrie der nächsten Kreuzung. Kommt selten; die Signale dazu stehen in jedem Lagebild (JunctionSignals).
 */
data class JunctionMessage(
    val stationId: Long,
    val geometryVersion: Long,
    val latitudeDeg: Double,
    val longitudeDeg: Double,
    val elements: List<JunctionElementInfo>,
) : ProtocolMessage

/**
 * Signale der Kreuzungssicht im Lagebild
 */
data class JunctionSignals(
    // Muss zur gehaltenen JunctionMessage passen, sonst sind Anzahl und Reihenfolge nicht verlässlich
    val geometryVersion: Long,
    // Je Element und Fahrtrichtung eine Phase, in der Reihenfolge der Geometrie
    val phases: List<Int>,
    // Elemente der eigenen Zufahrt bzw. Furt (Index in der Geometrie)
    val ownElements: Set<Int>,
)

data class SituationMessage(
    val level: Level,
    val egoFix: Boolean,
    val egoMoving: Boolean,
    val egoSpeedMps: Double?,
    val egoHeadingDeg: Double?,
    // Eigene Position (für die Karte); fehlt ohne Fix und bei älterem its-rx
    val egoLatitudeDeg: Double? = null,
    val egoLongitudeDeg: Double? = null,
    // Laut Straßenkarte auf einem baulich getrennten Radweg
    val egoOnCycleTrack: Boolean = false,
    // Eigene Drehrate, wie its-rx sie für die Vorausberechnung benutzt (positiv = nach links)
    val egoYawRateDegPerSec: Double? = null,
    val objects: List<ObjectInfo>,
    val hazards: List<HazardInfo>,
    val trafficLight: TrafficLightInfo? = null,
    // Nur, wenn die Kreuzungssicht bestellt ist und eine Kreuzung in Reichweite liegt
    val junction: JunctionSignals? = null,
) : ProtocolMessage

/**
 * Position des Smartphones (Richtung App -> Pi)
 */
data class EgoMessage(
    val latitudeDeg: Double,
    val longitudeDeg: Double,
    val speedMps: Double?,
    val headingDeg: Double?,
    val accuracyMeters: Double?,
    val ageMs: Long,
    // Drehrate um die Hochachse, positiv = nach links (wie ETSI YawRate)
    val yawRateDegPerSec: Double? = null,
    // true: Der Kurs stimmt auch im Stand (Sensorfusion oder Simulation)
    val headingTrusted: Boolean = false,
    // true: fest eingestellte Position (Test). its-rx zieht sie dem GNSS am Pi vor und kennzeichnet die Simulation.
    val simulated: Boolean = false,
    // Längsbeschleunigung des Rads, negativ = bremst (ForwardAcceleration); null, solange der Sensor nicht bestätigt ist
    val accelerationMps2: Double? = null,
) {
    /**
     * Für ein älteres its-rx, das die Zusatzfelder nicht kennt (es verwirft sonst die ganze Meldung)
     */
    fun withoutExtensions(): EgoMessage =
        copy(yawRateDegPerSec = null, headingTrusted = false, simulated = false, accelerationMps2 = null)

    /**
     * Schlüssel aufsteigend, fehlende Werte weggelassen – wie im gemeinsamen Testvektor
     */
    fun encode(): ByteArray {
        val entries = sortedMapOf<Long, Long>(
            0L to MessageType.EGO,
            1L to (latitudeDeg * 1e7).roundToLong(),
            2L to (longitudeDeg * 1e7).roundToLong(),
            6L to ageMs,
        )
        speedMps?.let { entries[3L] = (it * 100.0).roundToLong() }
        headingDeg?.let { entries[4L] = (it * 10.0).roundToLong() }
        accuracyMeters?.let { entries[5L] = (it * 10.0).roundToLong() }
        yawRateDegPerSec?.let { entries[7L] = (it * 10.0).roundToLong() }
        if (headingTrusted) entries[8L] = 1L
        if (simulated) entries[9L] = 1L
        accelerationMps2?.let { entries[10L] = (it * 10.0).roundToLong() }

        val writer = CborWriter().beginMap(entries.size)
        entries.forEach { (key, value) -> writer.integer(key).integer(value) }
        return writer.toByteArray()
    }
}

/**
 * Bits im Feld "flags" eines Objekts (Pedale, Rückwärtsfahrt, Blinker)
 */
object ObjectFlags {
    const val BRAKE = 1 shl 0
    const val GAS = 1 shl 1
    const val REVERSING = 1 shl 2
    const val INDICATOR_LEFT = 1 shl 3
    const val INDICATOR_RIGHT = 1 shl 4
    const val YIELDING = 1 shl 5
    const val WIDE_ONCOMING = 1 shl 6
}

/**
 * Einstellungen für die Bewertung (Richtung App -> Engine)
 *
 * @param junctionView Kreuzungssicht mitschicken; null lässt das Feld weg (its-rx kennt es nicht)
 */
data class ConfigMessage(
    val role: Int,
    val junctionView: Boolean? = null,
    // Eigene CAMs senden (docs/senden.md); null lässt das Feld weg, dann bleibt es wie es ist
    val transmit: Boolean? = null,
) {
    fun encode(): ByteArray {
        val fields = 2 + (if (junctionView == null) 0 else 1) + (if (transmit == null) 0 else 1)
        val writer = CborWriter().beginMap(fields)
            .integer(0L).integer(MessageType.CONFIG)
            .integer(1L).integer(role.toLong())
        junctionView?.let { writer.integer(2L).integer(if (it) 1L else 0L) }
        transmit?.let { writer.integer(3L).integer(if (it) 1L else 0L) }
        return writer.toByteArray()
    }
}

/**
 * Karten-Bestellung (Richtung App -> Pi): Diese Regionen soll der Pi haben, alle anderen nicht mehr.
 * Er holt sie selbst vom Kartenserver und prüft Größe und SHA-256 (docs/karten-verteilung.md).
 */
data class MapOrderMessage(val regions: List<MapRegion>) {
    fun encode(): ByteArray {
        val writer = CborWriter().beginMap(2)
            .integer(0L).integer(MessageType.MAPS)
            .integer(1L).beginArray(regions.size)
        regions.forEach { writer.beginArray(3).text(it.id).integer(it.size).text(it.sha256) }
        return writer.toByteArray()
    }
}

object MessageType {
    const val STATUS = 1L
    const val EVENT = 2L
    const val SITUATION = 3L
    const val JUNCTION = 4L
    // Bytes, die unverändert an den ESP gehen – die App ist dabei nur der Draht
    const val ESP_WRITE = 5L
    const val EGO = 16L
    const val CONFIG = 17L
    const val MAPS = 18L
}

object Messages {
    private val limits = CborLimits(maxDepth = 6, maxItems = 4096, maxTextLength = 64)

    /**
     * Bytes aus einer espWrite-Nachricht, die unverändert an den ESP zu schreiben sind.
     *
     * Bewusst kein ProtocolMessage: Das geht nicht an die Anzeige, sondern direkt auf die Leitung.
     *
     * @return null, wenn es keine espWrite-Nachricht ist
     */
    fun espWritePayload(bytes: ByteArray): ByteArray? {
        val map = Cbor.decode(bytes, limits)?.asMap() ?: return null
        if (map[0]?.asLong() != MessageType.ESP_WRITE) return null
        return map[1]?.asBytes()
    }

    fun decode(bytes: ByteArray): ProtocolMessage? {
        val map = Cbor.decode(bytes, limits)?.asMap() ?: return null
        return when (map[0]?.asLong()) {
            MessageType.STATUS -> decodeStatus(map)
            MessageType.EVENT -> decodeEvent(map)
            MessageType.SITUATION -> decodeSituation(map)
            MessageType.JUNCTION -> decodeJunction(map)
            else -> null
        }
    }

    private fun Map<Long, CborValue>.scaled(key: Long, factor: Double): Double? = this[key]?.asLong()?.let { it / factor }

    private fun decodeStatus(map: Map<Long, CborValue>): StatusMessage? {
        val statistics = map[4]?.asList()?.map { it.asLong() ?: return null } ?: return null
        if (statistics.size < 7) return null
        return StatusMessage(
            version = map[1]?.asInt() ?: return null,
            egoSource = EgoSource.fromCode(map[2]?.asInt()),
            egoFix = map[3]?.asBoolean() ?: false,
            frames = statistics[0], cam = statistics[1], denm = statistics[2], undecodable = statistics[3],
            routerDrops = statistics[4], suppressedTx = statistics[5], egoRejected = statistics[6],
            radioUp = map[5]?.asBoolean() ?: true,
            // Ältere its-rx-Versionen senden nur sieben Zähler
            spatem = statistics.getOrElse(7) { 0L }, mapem = statistics.getOrElse(8) { 0L },
            features = map[6]?.asInt() ?: 0,
            role = map[7]?.asInt(),
            simulation = map[8]?.asInt() == 1,
            loadedMaps = map[9]?.asList()?.mapNotNull { (it as? CborValue.Text)?.value } ?: emptyList(),
            espFirmware = decodeEspFirmware(map[10]?.asList(), map[11]?.asInt() == 1, map),
        )
    }

    /**
     * [major, minor, patch, protokollVersion, minAppVersionCode] – der fünfte Wert fehlt bei
     * Firmware vor 0.3, kürzere Listen sind unbrauchbar
     */
    private fun decodeEspFirmware(
        values: List<CborValue>?,
        transmitCapable: Boolean,
        map: Map<Long, CborValue>,
    ): EspFirmware? {
        if (values == null || values.size < 4) return null
        val numbers = values.map { it.asInt() ?: return null }
        // Die Betriebsart steht in eigenen Schlüsseln und fehlt bei Firmware vor 0.6
        val switchable = map[12]?.asInt() == 1
        return EspFirmware(
            numbers[0], numbers[1], numbers[2], numbers[3], numbers.getOrNull(4), transmitCapable,
            modeSwitchable = switchable,
            txTestMode = switchable && map[13]?.asInt() == 1,
            normalMhz = map[14]?.asInt() ?: 0,
            testMhz = map[15]?.asInt() ?: 0,
        )
    }

    private fun decodeEvent(map: Map<Long, CborValue>): EventMessage? {
        val kind = EventKind.fromCode(map[1]?.asInt()) ?: return null
        val stationId = map[3]?.asLong() ?: return null
        return EventMessage(
            kind = kind,
            level = Level.fromCode(map[2]?.asInt()),
            stationId = stationId,
            stationType = map[4]?.asInt() ?: 0,
            sequenceNumber = map[5]?.asInt(),
            causeCode = map[6]?.asInt(),
            distanceMeters = map.scaled(7, 10.0),
            timeToConflict = map.scaled(8, 10.0),
            sector = map[9]?.asInt()?.takeIf { it in 0..7 },
            relativeSector = map[10]?.asBoolean() ?: false,
            clock = map[11]?.asInt()?.takeIf { it in 1..12 },
            junction = map[12]?.asInt()?.takeIf { it in 1..2 },
            yielding = map[13]?.asInt() == 1,
            signalToGreen = when (map[14]?.asInt()) {
                1 -> true
                2 -> false
                else -> null
            },
            signalSeconds = map.scaled(16, 10.0),
            signalManeuvers = (map[15]?.asInt() ?: 0) and 0x7,
            crossingPedestrians = (map[17]?.asInt() ?: 0) and CrossingParties.PEDESTRIANS != 0,
            widthMeters = map.scaled(18, 10.0),
        )
    }

    private fun decodeSituation(map: Map<Long, CborValue>): SituationMessage? {
        val ego = map[2]?.asMap() ?: return null
        val objects = map[3]?.asList()?.mapNotNull { item ->
            val entry = item.asMap() ?: return@mapNotNull null
            val flags = entry[12]?.asInt() ?: 0
            ObjectInfo(
                stationId = entry[1]?.asLong() ?: return@mapNotNull null,
                stationType = entry[2]?.asInt() ?: 0,
                distanceMeters = entry.scaled(3, 10.0),
                bearingDeg = entry.scaled(4, 10.0),
                relativeBearingDeg = entry.scaled(5, 10.0),
                speedMps = entry.scaled(6, 100.0),
                headingDeg = entry.scaled(7, 10.0),
                level = Level.fromCode(entry[8]?.asInt()),
                timeToConflict = entry.scaled(9, 10.0),
                lightBar = entry[10]?.asBoolean() ?: false,
                siren = entry[11]?.asBoolean() ?: false,
                accelerationMps2 = entry.scaled(13, 10.0),
                brake = flags and ObjectFlags.BRAKE != 0,
                gas = flags and ObjectFlags.GAS != 0,
                reversing = flags and ObjectFlags.REVERSING != 0,
                indicatorLeft = flags and ObjectFlags.INDICATOR_LEFT != 0,
                indicatorRight = flags and ObjectFlags.INDICATOR_RIGHT != 0,
                yielding = flags and ObjectFlags.YIELDING != 0,
                lengthMeters = entry.scaled(15, 10.0),
                widthMeters = entry.scaled(16, 10.0),
                wideOncoming = flags and ObjectFlags.WIDE_ONCOMING != 0,
                predictedPath = decodePath(entry[14]),
            )
        } ?: emptyList()
        val hazards = map[4]?.asList()?.mapNotNull { item ->
            val entry = item.asMap() ?: return@mapNotNull null
            HazardInfo(
                stationId = entry[1]?.asLong() ?: return@mapNotNull null,
                causeCode = entry[2]?.asInt(),
                distanceMeters = entry.scaled(3, 10.0),
                bearingDeg = entry.scaled(4, 10.0),
                relativeBearingDeg = entry.scaled(5, 10.0),
            )
        } ?: emptyList()

        return SituationMessage(
            level = Level.fromCode(map[1]?.asInt()),
            egoFix = ego[1]?.asBoolean() ?: false,
            egoMoving = ego[2]?.asBoolean() ?: false,
            egoSpeedMps = ego.scaled(3, 100.0),
            egoHeadingDeg = ego.scaled(4, 10.0),
            egoLatitudeDeg = ego.scaled(5, 1e7),
            egoLongitudeDeg = ego.scaled(6, 1e7),
            egoOnCycleTrack = ego[7]?.asBoolean() ?: false,
            egoYawRateDegPerSec = ego.scaled(8, 10.0),
            objects = objects,
            hazards = hazards,
            trafficLight = map[5]?.asMap()?.let(::decodeTrafficLight),
            junction = map[6]?.asMap()?.let(::decodeJunctionSignals),
        )
    }

    private fun decodeJunctionSignals(map: Map<Long, CborValue>): JunctionSignals? {
        val phases = map[2]?.asList()?.map { it.asInt() ?: return null } ?: return null
        return JunctionSignals(
            geometryVersion = map[1]?.asLong() ?: return null,
            phases = phases,
            ownElements = map[3]?.asList()?.mapNotNull { it.asInt() }?.toSet() ?: emptySet(),
        )
    }

    /**
     * Vorhergesagter Weg eines Fahrzeugs (Ost/Nord in 1/10 m). Anders als bei der Kreuzungsgeometrie ist ein
     * unlesbarer Weg kein Grund, das Fahrzeug zu verwerfen – er wird nur gezeichnet, bewertet ist schon alles.
     *
     * @return Punkte in Metern, oder leer bei fehlendem, ungeradem oder zu kurzem Inhalt
     */
    private fun decodePath(value: CborValue?): List<Pair<Double, Double>> {
        val coordinates = value?.asList()?.map { it.asLong() ?: return emptyList() } ?: return emptyList()
        if (coordinates.size < 4 || coordinates.size % 2 != 0) return emptyList()
        return coordinates.chunked(2).map { (east, north) -> east / 10.0 to north / 10.0 }
    }

    /**
     * Ein unlesbares Element macht die ganze Geometrie unbrauchbar: Die Signale im Lagebild werden über die
     * Reihenfolge zugeordnet.
     */
    private fun decodeJunction(map: Map<Long, CborValue>): JunctionMessage? {
        val elements = map[5]?.asList()?.map { item ->
            val entry = item.asList()?.takeIf { it.size >= 3 } ?: return null
            val coordinates = entry[2].asList()?.map { it.asLong() ?: return null } ?: return null
            if (coordinates.size < 4 || coordinates.size % 2 != 0) return null
            JunctionElementInfo(
                kind = entry[0].asInt() ?: return null,
                maneuvers = entry[1].asList()?.map { it.asInt() ?: return null } ?: return null,
                points = coordinates.chunked(2).map { (east, north) -> east / 10.0 to north / 10.0 },
            )
        } ?: return null
        return JunctionMessage(
            stationId = map[1]?.asLong() ?: return null,
            geometryVersion = map[2]?.asLong() ?: return null,
            latitudeDeg = map.scaled(3, 1e7) ?: return null,
            longitudeDeg = map.scaled(4, 1e7) ?: return null,
            elements = elements,
        )
    }

    private fun decodeTrafficLight(map: Map<Long, CborValue>): TrafficLightInfo? {
        val signals = map[3]?.asList()?.mapNotNull { item ->
            val pair = item.asList()?.takeIf { it.size >= 2 } ?: return@mapNotNull null
            SignalInfo(
                maneuver = pair[0].asInt() ?: return@mapNotNull null,
                phase = pair[1].asInt() ?: return@mapNotNull null,
                remainingSeconds = pair.getOrNull(2)?.asLong()?.takeIf { it >= 0 }?.let { it / 10.0 },
                remainingIsMinimum = pair.getOrNull(3)?.asInt() == 1,
                pedestrians = pair.getOrNull(4)?.asInt() == 1,
            )
        } ?: return null
        return TrafficLightInfo(
            stationId = map[1]?.asLong() ?: return null,
            distanceMeters = map.scaled(2, 10.0),
            signals = signals,
            crosswalk = map[4]?.asInt() == 1,
        )
    }
}
