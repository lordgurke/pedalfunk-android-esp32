// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.alert

import app.pedalfunk.esp32.protocol.CauseCodes
import app.pedalfunk.esp32.settings.DirectionStyle
import kotlin.math.roundToInt

/**
 * Deutsche Ansagetexte – kurz, damit sie beim Fahren schnell durch sind
 */
object Phrases {
    // Gesprochene Bezeichnungen je ETSI StationType (Abkürzungen wie "PKW" klingen per TTS holprig)
    private val spokenStationTypes = mapOf(
        1 to "Fußgänger", 2 to "Radfahrer", 3 to "Mofa", 4 to "Motorrad", 5 to "Auto", 6 to "Bus",
        7 to "Transporter", 8 to "Lkw", 9 to "Anhänger", 10 to "Sonderfahrzeug", 11 to "Straßenbahn",
        12 to "E-Roller", 13 to "Tier", 14 to "Traktor",
    )

    // Die Richtung steht am Satzanfang – das Wichtigste zuerst
    private val relativeDirections = listOf(
        "Vorne", "Vorne rechts", "Rechts", "Hinten rechts", "Hinten", "Hinten links", "Links", "Vorne links",
    )

    private val feminineStationTypes = setOf(11)
    // Für das Adjektiv: "breites Auto", "breiter Lkw"
    private val neuterStationTypes = setOf(5, 10)

    private val clockHours = listOf(
        "ein", "zwei", "drei", "vier", "fünf", "sechs", "sieben", "acht", "neun", "zehn", "elf", "zwölf",
    )

    private val compassDirections = listOf(
        "Norden", "Nordosten", "Osten", "Südosten", "Süden", "Südwesten", "Westen", "Nordwesten",
    )

    private val spokenCauses = mapOf(
        "trafficCondition" to "Stau", "accident" to "Unfall", "roadworks" to "Baustelle",
        "detectedRoadworks" to "Baustelle", "impassability" to "Straße gesperrt", "adverseWeatherAdhesion" to "Glätte",
        "aquaplaning" to "Aquaplaning", "hazardousSurfaceCondition" to "Fahrbahnschaden",
        "obstacleOnTheRoad" to "Hindernis", "animalOnTheRoad" to "Tier auf der Fahrbahn",
        "humanPresenceOnTheRoad" to "Personen auf der Fahrbahn", "wrongWayDriving" to "Falschfahrer",
        "rescueAndRecoveryWorkInProgress" to "Rettungseinsatz", "adverseWeatherExtremeWeather" to "Unwetter",
        "adverseWeatherVisibility" to "Sichtbehinderung", "adverseWeatherPrecipitation" to "Starkregen",
        "slowVehicle" to "Langsames Fahrzeug", "dangerousEndOfQueue" to "Stauende",
        "publicTransportVehicleApproaching" to "Bus oder Bahn nähert sich", "vehicleBreakdown" to "Pannenfahrzeug",
        "postCrash" to "Unfallstelle", "humanProblem" to "Notfall", "stationaryVehicle" to "Stehendes Fahrzeug",
        "emergencyVehicleApproaching" to "Einsatzfahrzeug", "dangerousCurve" to "Gefährliche Kurve",
        "collisionRisk" to "Kollisionsgefahr", "signalViolation" to "Rotlichtverstoß", "dangerousSituation" to "Gefahr",
    )

    fun stationType(code: Int, emergency: Boolean = false): String =
        if (emergency) "Einsatzfahrzeug" else spokenStationTypes[code] ?: "Fahrzeug"

    /**
     * "Links", "Auf sieben Uhr" bzw. "Aus Nordwesten"; leer, wenn unbekannt.
     * Die Uhrzeit gibt es nur relativ zur Fahrtrichtung – sonst bleibt es bei der Himmelsrichtung.
     */
    fun direction(sector: Int?, relative: Boolean, clock: Int? = null, style: DirectionStyle = DirectionStyle.RELATIVE): String = when {
        relative && style == DirectionStyle.CLOCK && clock != null && clock in 1..12 -> "Auf ${clockHours[clock - 1]} Uhr"
        sector == null -> ""
        relative -> relativeDirections[sector]
        else -> "Aus ${compassDirections[sector]}"
    }

    /**
     * Richtung zuerst: "Links ein Lkw". Die Dringlichkeit trägt der Ton davor, nicht der Text.
     */
    private fun located(where: String, noun: String, feminine: Boolean): String {
        val article = if (feminine) "eine" else "ein"
        return if (where.isEmpty()) "${article.replaceFirstChar(Char::uppercase)} $noun" else "$where $article $noun"
    }

    fun warning(stationType: Int, sector: Int?, relative: Boolean, clock: Int? = null,
                style: DirectionStyle = DirectionStyle.RELATIVE, junction: Int? = null): String =
        located(direction(sector, relative, clock, style), stationType(stationType), stationType in feminineStationTypes) +
            junctionSuffix(junction)

    /**
     * Kurzansage, nur die Richtung: "Neun Uhr!", "Links!", "Aus Nordwesten!" – ohne bekannte Richtung "Achtung!"
     */
    fun shortWarning(sector: Int?, relative: Boolean, clock: Int? = null, style: DirectionStyle = DirectionStyle.RELATIVE): String {
        val where = direction(sector, relative, clock, style).removePrefix("Auf ")
        return if (where.isEmpty()) "Achtung!" else "${where.replaceFirstChar(Char::uppercase)}!"
    }

    private val spokenNumbers = listOf("null", "eine", "zwei", "drei", "vier", "fünf", "sechs", "sieben", "acht", "neun", "zehn")

    /**
     * "Noch fünf Sekunden bis Grün für Linksabbieger". Ohne Fahrtrichtungen gilt die Ansage für die ganze Zufahrt.
     * Gemeint ist das Ende der laufenden Phase, wie die Ampel es meldet – nach Grün kann erst Gelb kommen.
     */
    fun signalChange(toGreen: Boolean, seconds: Double?, maneuvers: Int = 0): String {
        val count = (seconds ?: 5.0).roundToInt().coerceIn(1, 10)
        val unit = if (count == 1) "Sekunde" else "Sekunden"
        val who = buildList {
            if (maneuvers and app.pedalfunk.esp32.protocol.SignalManeuvers.LEFT != 0) add("Linksabbieger")
            if (maneuvers and app.pedalfunk.esp32.protocol.SignalManeuvers.STRAIGHT != 0) add("Geradeausfahrer")
            if (maneuvers and app.pedalfunk.esp32.protocol.SignalManeuvers.RIGHT != 0) add("Rechtsabbieger")
        }
        val suffix = if (who.isEmpty()) "" else " für " + who.joinToString(" und ")
        return "Noch ${spokenNumbers[count]} $unit bis ${if (toGreen) "Grün" else "Rot"}$suffix"
    }

    /**
     * "Fußgänger kreuzen beim Rechtsabbiegen". Ohne Fahrtrichtungen gilt der Hinweis für jeden Weg über die Kreuzung.
     *
     * @return null, wenn das Ereignis niemanden nennt, den diese Version kennt
     */
    fun crossing(pedestrians: Boolean, maneuvers: Int = 0): String? {
        if (!pedestrians) return null
        val left = maneuvers and app.pedalfunk.esp32.protocol.SignalManeuvers.LEFT != 0
        val straight = maneuvers and app.pedalfunk.esp32.protocol.SignalManeuvers.STRAIGHT != 0
        val right = maneuvers and app.pedalfunk.esp32.protocol.SignalManeuvers.RIGHT != 0
        val where = when {
            left && right && !straight -> listOf("beim Abbiegen")
            else -> buildList {
                if (left) add("beim Linksabbiegen")
                if (straight) add("geradeaus")
                if (right) add("beim Rechtsabbiegen")
            }
        }
        return if (where.isEmpty()) "Fußgänger kreuzen" else "Fußgänger kreuzen ${where.joinToString(" und ")}"
    }

    /**
     * Hinweis statt Warnung, wenn ein Fahrzeug für das Rad bremst: "Aufmerksamkeit links", "Aufmerksamkeit auf neun Uhr"
     */
    fun attention(sector: Int?, relative: Boolean, clock: Int? = null, style: DirectionStyle = DirectionStyle.RELATIVE): String {
        val where = direction(sector, relative, clock, style)
        return if (where.isEmpty()) "Aufmerksamkeit" else "Aufmerksamkeit ${where.replaceFirstChar(Char::lowercase)}"
    }

    /**
     * "Breiter Transporter kommt entgegen" – ohne Richtung, das Fahrzeug ist auf der eigenen Straße voraus
     */
    fun wideOncoming(stationType: Int): String {
        val noun = spokenStationTypes[stationType] ?: "Fahrzeug"
        val adjective = when {
            stationType in feminineStationTypes -> "Breite"
            stationType in neuterStationTypes || noun == "Fahrzeug" -> "Breites"
            else -> "Breiter"
        }
        return "$adjective $noun kommt entgegen"
    }

    /**
     * Zusatz, wenn its-rx das Fahrzeug eindeutig einer Straße zuordnen konnte, die voraus auf die eigene trifft
     */
    private fun junctionSuffix(junction: Int?): String = when (junction) {
        JUNCTION_MERGE -> " an der nächsten Einmündung"
        JUNCTION_CROSSING -> " an der nächsten Kreuzung"
        else -> ""
    }

    private const val JUNCTION_MERGE = 1
    private const val JUNCTION_CROSSING = 2

    fun emergency(sector: Int?, relative: Boolean, clock: Int? = null, style: DirectionStyle = DirectionStyle.RELATIVE): String =
        located(direction(sector, relative, clock, style), "Einsatzfahrzeug", feminine = false)

    fun hazard(causeCode: Int?, distanceMeters: Double?): String {
        val cause = CauseCodes.key(causeCode)?.let { spokenCauses[it] } ?: "Gefahrenstelle"
        return if (distanceMeters == null) cause else "$cause in ${distance(distanceMeters)}"
    }

    /**
     * Grob gerundet: genaue Meter helfen beim Fahren nicht
     */
    fun distance(meters: Double): String = when {
        meters < 100 -> "${(meters / 10).roundToInt() * 10} Metern"
        meters < 1000 -> "${(meters / 50).roundToInt() * 50} Metern"
        else -> "%.1f Kilometern".format(java.util.Locale.GERMAN, meters / 1000)
    }

    const val CONNECTED = "Warner verbunden"
    const val CONNECTION_LOST = "Verbindung zum Warner verloren"
    const val RADIO_MISSING = "Funkempfänger nicht bereit"
    const val RADIO_READY = "Funkempfänger bereit"
}
