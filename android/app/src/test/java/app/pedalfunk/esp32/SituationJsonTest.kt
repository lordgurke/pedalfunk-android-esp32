// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.protocol.JunctionMessage
import app.pedalfunk.esp32.protocol.Level
import app.pedalfunk.esp32.protocol.Messages
import app.pedalfunk.esp32.protocol.ObjectInfo
import app.pedalfunk.esp32.protocol.SituationJson
import app.pedalfunk.esp32.protocol.SituationMessage
import app.pedalfunk.esp32.protocol.StatusMessage
import app.pedalfunk.esp32.protocol.hexToBytes
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class SituationJsonTest {
    @Test
    fun matchesWebDisplayFormat() {
        val vectors = JSONObject(javaClass.classLoader!!.getResourceAsStream("protocol-vectors.json")!!.bufferedReader().readText())
        val situation = Messages.decode(vectors.getString("situation").hexToBytes()) as SituationMessage
        val status = Messages.decode(vectors.getString("status").hexToBytes()) as StatusMessage

        val json = JSONObject(SituationJson.toJson(situation, status))
        assertEquals("situation", json.getString("type"))
        assertEquals("caution", json.getString("level"))
        assertTrue(json.getJSONObject("ego").getBoolean("fix"))
        assertEquals(52.5163, json.getJSONObject("ego").getDouble("lat"), 1e-9)
        assertEquals(13.3777, json.getJSONObject("ego").getDouble("lon"), 1e-9)
        val item = json.getJSONArray("objects").getJSONObject(0)
        assertEquals("passengerCar", item.getString("type"))
        assertEquals(-90.0, item.getDouble("relativeBearing"), 1e-9)
        assertTrue(item.getBoolean("lightBar"))
        assertTrue(item.getBoolean("brake"))
        assertTrue(item.getBoolean("indicatorRight"))
        assertTrue(!item.getBoolean("indicatorLeft"))
        assertEquals(-1.5, item.getDouble("acceleration"), 1e-9)
        // Der vorhergesagte Weg kommt als [[ost, nord], …] in Metern bei der Anzeige an
        val path = item.getJSONArray("path")
        assertEquals(3, path.length())
        assertEquals(0.0, path.getJSONArray(0).getDouble(0), 1e-9)
        assertEquals(4.5, path.getJSONArray(1).getDouble(0), 1e-9)
        assertEquals(12.2, path.getJSONArray(1).getDouble(1), 1e-9)
        assertEquals(23.8, path.getJSONArray(2).getDouble(1), 1e-9)
        val hazard = json.getJSONArray("events").getJSONObject(0)
        assertEquals("roadworks", hazard.getString("cause"))
        assertEquals(2, json.getJSONObject("stats").getInt("cam"))
    }

    /** Die meisten Fahrzeuge haben keinen vorhergesagten Weg – die Anzeige erwartet dann null, nicht [] */
    @Test
    fun reportsNoPathAsNull() {
        val situation = SituationMessage(
            level = Level.NONE, egoFix = true, egoMoving = false, egoSpeedMps = 0.0, egoHeadingDeg = null,
            objects = listOf(
                ObjectInfo(
                    stationId = 7, stationType = 5, distanceMeters = 20.0, bearingDeg = 90.0,
                    relativeBearingDeg = null, speedMps = 0.0, headingDeg = null, level = Level.NONE,
                    timeToConflict = null, lightBar = false, siren = false,
                ),
            ),
            hazards = emptyList(),
        )

        val item = JSONObject(SituationJson.toJson(situation, null)).getJSONArray("objects").getJSONObject(0)
        assertTrue(item.isNull("path"))
    }

    @Test
    fun passesTrafficLightToWebDisplay() {
        val vectors = JSONObject(javaClass.classLoader!!.getResourceAsStream("protocol-vectors.json")!!.bufferedReader().readText())
        val situation = Messages.decode(vectors.getString("situationTrafficLight").hexToBytes()) as SituationMessage

        val json = JSONObject(SituationJson.toJson(situation, null))
        val light = json.getJSONObject("trafficLight")
        assertEquals("approach", light.getString("kind"))
        assertEquals(57.3, light.getDouble("distance"), 1e-9)

        val crosswalk = Messages.decode(vectors.getString("situationCrosswalk").hexToBytes()) as SituationMessage
        assertEquals("crosswalk", JSONObject(SituationJson.toJson(crosswalk, null)).getJSONObject("trafficLight").getString("kind"))
        val signals = light.getJSONArray("signals")
        assertEquals(3, signals.length())
        assertEquals("left", signals.getJSONObject(0).getString("maneuver"))
        assertEquals("red", signals.getJSONObject(0).getString("state"))
        assertEquals(12.3, signals.getJSONObject(0).getDouble("remaining"), 1e-9)
        assertTrue(signals.getJSONObject(0).getBoolean("minimum"))
        assertEquals("straight", signals.getJSONObject(1).getString("maneuver"))
        assertEquals("green", signals.getJSONObject(1).getString("state"))
        // Ohne Restzeit fehlen die Felder
        assertTrue(!signals.getJSONObject(1).has("remaining"))
        // Fußgänger queren nur bei "geradeaus"
        assertTrue(signals.getJSONObject(1).getBoolean("pedestrians"))
        assertTrue(!signals.getJSONObject(0).has("pedestrians"))
        assertEquals(2.0, signals.getJSONObject(2).getDouble("remaining"), 1e-9)
        assertTrue(!signals.getJSONObject(2).getBoolean("minimum"))

        val withoutLight = Messages.decode(vectors.getString("situation").hexToBytes()) as SituationMessage
        assertTrue(JSONObject(SituationJson.toJson(withoutLight, null)).isNull("trafficLight"))
    }

    @Test
    fun mergesJunctionGeometryAndSignalsForWebDisplay() {
        val vectors = JSONObject(javaClass.classLoader!!.getResourceAsStream("protocol-vectors.json")!!.bufferedReader().readText())
        val situation = Messages.decode(vectors.getString("situationJunction").hexToBytes()) as SituationMessage
        val geometry = Messages.decode(vectors.getString("junction").hexToBytes()) as JunctionMessage

        val junction = JSONObject(SituationJson.toJson(situation, null, geometry)).getJSONObject("junction")
        assertEquals(1001, junction.getInt("stationId"))
        assertEquals(7, junction.getInt("version"))
        assertEquals(52.5163, junction.getDouble("lat"), 1e-9)
        val elements = junction.getJSONArray("elements")
        assertEquals(3, elements.length())

        val cycleLane = elements.getJSONObject(0)
        assertEquals("cycle", cycleLane.getString("kind"))
        assertTrue(cycleLane.getBoolean("own"))
        assertEquals(-30.0, cycleLane.getJSONArray("points").getJSONArray(1).getDouble(1), 1e-9)
        assertEquals("left", cycleLane.getJSONArray("signals").getJSONObject(0).getString("maneuver"))
        assertEquals("red", cycleLane.getJSONArray("signals").getJSONObject(0).getString("state"))
        assertEquals("green", cycleLane.getJSONArray("signals").getJSONObject(1).getString("state"))

        // Die Phasen laufen über die Elemente hinweg weiter
        assertEquals("red", elements.getJSONObject(1).getJSONArray("signals").getJSONObject(0).getString("state"))
        val crosswalk = elements.getJSONObject(2)
        assertEquals("crosswalk", crosswalk.getString("kind"))
        assertTrue(!crosswalk.getBoolean("own"))
        assertEquals("green-permissive", crosswalk.getJSONArray("signals").getJSONObject(0).getString("state"))
    }

    @Test
    fun showsNoJunctionWithoutMatchingGeometry() {
        val vectors = JSONObject(javaClass.classLoader!!.getResourceAsStream("protocol-vectors.json")!!.bufferedReader().readText())
        val situation = Messages.decode(vectors.getString("situationJunction").hexToBytes()) as SituationMessage
        val geometry = Messages.decode(vectors.getString("junction").hexToBytes()) as JunctionMessage

        // Geometrie noch nicht da, veraltet oder mit anderer Zahl von Signalen: lieber nichts als falsch zugeordnet
        assertTrue(JSONObject(SituationJson.toJson(situation, null, null)).isNull("junction"))
        assertTrue(JSONObject(SituationJson.toJson(situation, null, geometry.copy(geometryVersion = 8))).isNull("junction"))
        assertTrue(JSONObject(SituationJson.toJson(situation, null, geometry.copy(elements = geometry.elements.drop(1)))).isNull("junction"))
        // Lagebild ohne Kreuzungssicht (nicht bestellt)
        val plain = Messages.decode(vectors.getString("situation").hexToBytes()) as SituationMessage
        assertTrue(JSONObject(SituationJson.toJson(plain, null, geometry)).isNull("junction"))
    }
}
