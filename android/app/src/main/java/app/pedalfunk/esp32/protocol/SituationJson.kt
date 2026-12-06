// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.protocol

import org.json.JSONArray
import org.json.JSONObject

/**
 * Übersetzt das kompakte CBOR-Lagebild in das JSON-Format der Symbol-Anzeige
 * (Protokoll v1, siehe src/public/app.js) – so bleibt die Anzeige unverändert.
 */
object SituationJson {
    /**
     * @param junctionGeometry zuletzt empfangene Geometrie der Kreuzungssicht; gezeichnet wird nur, wenn die
     *        Signale im Lagebild zu genau dieser Geometrie gehören
     */
    fun toJson(situation: SituationMessage, status: StatusMessage?, junctionGeometry: JunctionMessage? = null): String {
        val ego = JSONObject()
            .put("fix", situation.egoFix)
            .put("moving", situation.egoMoving)
            .put("speed", situation.egoSpeedMps ?: 0.0)
            .put("heading", situation.egoHeadingDeg ?: JSONObject.NULL)
            .put("lat", situation.egoLatitudeDeg ?: JSONObject.NULL)
            .put("lon", situation.egoLongitudeDeg ?: JSONObject.NULL)
            .put("cycleTrack", situation.egoOnCycleTrack)
            .put("yawRate", situation.egoYawRateDegPerSec ?: JSONObject.NULL)

        val objects = JSONArray()
        situation.objects.forEach { item ->
            objects.put(
                JSONObject()
                    .put("id", item.stationId)
                    .put("type", StationTypes.key(item.stationType))
                    .put("distance", item.distanceMeters ?: JSONObject.NULL)
                    .put("bearing", item.bearingDeg ?: JSONObject.NULL)
                    .put("relativeBearing", item.relativeBearingDeg ?: JSONObject.NULL)
                    .put("speed", item.speedMps ?: JSONObject.NULL)
                    .put("heading", item.headingDeg ?: JSONObject.NULL)
                    .put("level", item.level.key)
                    .put("timeToConflict", item.timeToConflict ?: JSONObject.NULL)
                    .put("lightBar", item.lightBar)
                    .put("siren", item.siren)
                    .put("acceleration", item.accelerationMps2 ?: JSONObject.NULL)
                    .put("brake", item.brake)
                    .put("gas", item.gas)
                    .put("reversing", item.reversing)
                    .put("indicatorLeft", item.indicatorLeft)
                    .put("indicatorRight", item.indicatorRight)
                    .put("yielding", item.yielding)
                    .put("length", item.lengthMeters ?: JSONObject.NULL)
                    .put("width", item.widthMeters ?: JSONObject.NULL)
                    .put("wideOncoming", item.wideOncoming)
                    .put("path", pathToJson(item.predictedPath))
            )
        }

        val events = JSONArray()
        situation.hazards.forEach { hazard ->
            events.put(
                JSONObject()
                    .put("originatingStationId", hazard.stationId)
                    .put("causeCode", hazard.causeCode ?: JSONObject.NULL)
                    .put("cause", CauseCodes.key(hazard.causeCode) ?: JSONObject.NULL)
                    .put("distance", hazard.distanceMeters ?: JSONObject.NULL)
                    .put("bearing", hazard.bearingDeg ?: JSONObject.NULL)
                    .put("relativeBearing", hazard.relativeBearingDeg ?: JSONObject.NULL)
            )
        }

        val stats = JSONObject()
            .put("frames", status?.frames ?: 0)
            .put("cam", status?.cam ?: 0)
            .put("denm", status?.denm ?: 0)
            .put("spatem", status?.spatem ?: 0)
            .put("mapem", status?.mapem ?: 0)

        val trafficLight = situation.trafficLight?.let { light ->
            val signals = JSONArray()
            light.signals.forEach { signal ->
                // Unbekannte Fahrtrichtung (neuere its-rx-Version) weglassen statt falsch anzeigen
                val maneuver = Maneuvers.key(signal.maneuver) ?: return@forEach
                val entry = JSONObject().put("maneuver", maneuver).put("state", SignalPhases.key(signal.phase))
                signal.remainingSeconds?.let { entry.put("remaining", it).put("minimum", signal.remainingIsMinimum) }
                if (signal.pedestrians) entry.put("pedestrians", true)
                signals.put(entry)
            }
            JSONObject()
                .put("stationId", light.stationId)
                .put("kind", if (light.crosswalk) "crosswalk" else "approach")
                .put("distance", light.distanceMeters ?: JSONObject.NULL)
                .put("signals", signals)
        }

        return JSONObject()
            .put("type", "situation")
            // Die Anzeige kennzeichnet damit die Simulation; der Wert kommt aus dem Status des Pi
            .put("simulation", status?.simulation == true)
            .put("level", situation.level.key)
            .put("ego", ego)
            .put("objects", objects)
            .put("events", events)
            .put("trafficLight", trafficLight ?: JSONObject.NULL)
            .put("junction", junction(situation.junction, junctionGeometry) ?: JSONObject.NULL)
            .put("stats", stats)
            .toString()
    }

    /**
     * Geometrie und Signale zur Kreuzungssicht zusammenführen – im selben Format, das its-rx über den WebSocket schickt
     */
    /**
     * Vorhergesagter Weg als [[ost, nord], …] in Metern, oder null ohne Weg – wie es die Anzeige erwartet.
     */
    private fun pathToJson(points: List<Pair<Double, Double>>): Any {
        if (points.isEmpty()) return JSONObject.NULL
        val result = JSONArray()
        points.forEach { (east, north) -> result.put(JSONArray().put(east).put(north)) }
        return result
    }

    private fun junction(signals: JunctionSignals?, geometry: JunctionMessage?): JSONObject? {
        if (signals == null || geometry == null || signals.geometryVersion != geometry.geometryVersion) return null
        // Passt die Zahl der Phasen nicht, ist die Zuordnung über die Reihenfolge falsch: lieber nichts zeigen
        if (signals.phases.size != geometry.elements.sumOf { it.maneuvers.size }) return null

        val elements = JSONArray()
        var phaseIndex = 0
        geometry.elements.forEachIndexed { elementIndex, element ->
            val points = JSONArray()
            element.points.forEach { (east, north) -> points.put(JSONArray().put(east).put(north)) }
            val signalStates = JSONArray()
            element.maneuvers.forEach { maneuver ->
                val phase = signals.phases[phaseIndex++]
                // Unbekannte Fahrtrichtung (neueres its-rx) weglassen statt falsch anzeigen
                val maneuverKey = Maneuvers.key(maneuver) ?: return@forEach
                signalStates.put(JSONObject().put("maneuver", maneuverKey).put("state", SignalPhases.key(phase)))
            }
            val kind = JunctionKinds.key(element.kind) ?: return@forEachIndexed
            elements.put(
                JSONObject()
                    .put("kind", kind)
                    .put("points", points)
                    .put("signals", signalStates)
                    .put("own", elementIndex in signals.ownElements)
            )
        }
        return JSONObject()
            .put("stationId", geometry.stationId)
            .put("version", geometry.geometryVersion)
            .put("lat", geometry.latitudeDeg)
            .put("lon", geometry.longitudeDeg)
            .put("elements", elements)
    }
}
