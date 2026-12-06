// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.protocol.ChallengeResponse
import app.pedalfunk.esp32.protocol.ConfigMessage
import app.pedalfunk.esp32.protocol.EgoMessage
import app.pedalfunk.esp32.protocol.JunctionKinds
import app.pedalfunk.esp32.protocol.JunctionMessage
import app.pedalfunk.esp32.map.MapRegion
import app.pedalfunk.esp32.protocol.Maneuvers
import app.pedalfunk.esp32.protocol.MapOrderMessage
import app.pedalfunk.esp32.protocol.SignalPhases
import app.pedalfunk.esp32.protocol.EgoSource
import app.pedalfunk.esp32.protocol.SignalManeuvers
import app.pedalfunk.esp32.protocol.EventKind
import app.pedalfunk.esp32.protocol.EventMessage
import app.pedalfunk.esp32.protocol.Level
import app.pedalfunk.esp32.protocol.Messages
import app.pedalfunk.esp32.protocol.SignalInfo
import app.pedalfunk.esp32.protocol.SituationMessage
import app.pedalfunk.esp32.protocol.StatusMessage
import app.pedalfunk.esp32.protocol.hexToBytes
import app.pedalfunk.esp32.protocol.toHex
import app.pedalfunk.esp32.settings.RoadUserRole
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * Prüft gegen src/tests/fixtures/protocol-vectors.json – dieselbe Datei prüft its-rx (C++).
 */
class ProtocolVectorsTest {
    private val vectors: JSONObject by lazy {
        val stream = javaClass.classLoader!!.getResourceAsStream("protocol-vectors.json")
        assertNotNull("Fixture protocol-vectors.json fehlt im Test-Classpath", stream)
        JSONObject(stream!!.bufferedReader().readText())
    }

    @Test
    fun decodesStatusFromPi() {
        val status = Messages.decode(vectors.getString("status").hexToBytes()) as StatusMessage
        assertEquals(2, status.version)
        assertEquals(EgoSource.PHONE, status.egoSource)
        assertTrue(status.egoFix)
        assertTrue(status.radioUp)
        assertEquals(listOf(1L, 2L, 3L, 4L, 5L, 6L, 7L),
            listOf(status.frames, status.cam, status.denm, status.undecodable, status.routerDrops, status.suppressedTx, status.egoRejected))
        assertEquals(8L, status.spatem)
        assertEquals(9L, status.mapem)
        assertTrue(status.supportsEgoExtensions)
        assertTrue(status.supportsConfig)
        assertTrue(status.supportsEgoSimulated)
        assertTrue(status.supportsJunction)
        assertEquals(RoadUserRole.PEDESTRIAN.code, status.role)
        // Ohne ESP am USB (Pi mit Funkkarte) steht die Angabe nicht im Status
        assertNull(status.espFirmware)
    }

    @Test
    fun decodesEspFirmwareFromStatus() {
        val status = Messages.decode(vectors.getString("statusFirmware").hexToBytes()) as StatusMessage
        val firmware = status.espFirmware!!
        assertEquals("0.3.0", firmware.version)
        assertEquals(1, firmware.protocolVersion)
        assertEquals(42, firmware.minimumAppVersionCode)
    }

    @Test
    fun decodesEspFirmwareWithoutMinimumAppVersion() {
        val status = Messages.decode(vectors.getString("statusFirmwareLegacy").hexToBytes()) as StatusMessage
        val firmware = status.espFirmware!!
        assertEquals("0.2.0", firmware.version)
        // Firmware vor 0.3 sagt über die App nichts
        assertNull(firmware.minimumAppVersionCode)
    }

    @Test
    fun decodesWideOncomingEvent() {
        val event = Messages.decode(vectors.getString("eventWideOncoming").hexToBytes()) as EventMessage
        assertEquals(EventKind.WIDE_ONCOMING, event.kind)
        assertEquals(1001L, event.stationId)
        assertEquals(7, event.stationType)
        assertEquals(Level.NONE, event.level)
        assertEquals(2.4, event.widthMeters!!, 1e-9)
        assertEquals(12, event.clock)
    }

    @Test
    fun decodesCrossingEvent() {
        val event = Messages.decode(vectors.getString("eventCrossing").hexToBytes()) as EventMessage
        assertEquals(EventKind.CROSSING, event.kind)
        assertEquals(910001L, event.stationId)
        assertTrue(event.crossingPedestrians)
        assertEquals(SignalManeuvers.RIGHT, event.signalManeuvers)
        // Kein Ampelwechsel
        assertEquals(null, event.signalToGreen)
        assertFalse((Messages.decode(vectors.getString("eventSignalChange").hexToBytes()) as EventMessage).crossingPedestrians)
    }

    @Test
    fun decodesSignalChangeEvent() {
        val event = Messages.decode(vectors.getString("eventSignalChange").hexToBytes()) as EventMessage
        assertEquals(EventKind.SIGNAL_CHANGE, event.kind)
        assertEquals(910001L, event.stationId)
        assertEquals(true, event.signalToGreen)
        assertEquals(5.0, event.signalSeconds!!, 0.001)
        assertEquals(SignalManeuvers.LEFT, event.signalManeuvers)
        // Andere Ereignisse tragen diese Felder nicht
        assertEquals(null, (Messages.decode(vectors.getString("eventWarning").hexToBytes()) as EventMessage).signalToGreen)
    }

    @Test
    fun decodesYieldingFlagInEvent() {
        assertFalse((Messages.decode(vectors.getString("eventWarning").hexToBytes()) as EventMessage).yielding)
        val yielding = Messages.decode(vectors.getString("eventYielding").hexToBytes()) as EventMessage
        assertTrue(yielding.yielding)
        assertEquals(Level.CAUTION, yielding.level)
    }

    @Test
    fun decodesSimulationFlagInStatus() {
        assertFalse((Messages.decode(vectors.getString("status").hexToBytes()) as StatusMessage).simulation)
        assertTrue((Messages.decode(vectors.getString("statusSimulation").hexToBytes()) as StatusMessage).simulation)
    }

    @Test
    fun decodesWarningEvent() {
        val event = Messages.decode(vectors.getString("eventWarning").hexToBytes()) as EventMessage
        assertEquals(EventKind.WARNING_UPDATE, event.kind)
        assertEquals(Level.DANGER, event.level)
        assertEquals(1004L, event.stationId)
        assertEquals(8, event.stationType)
        assertEquals(23.5, event.distanceMeters!!, 1e-9)
        assertEquals(2.9, event.timeToConflict!!, 1e-9)
        assertEquals(2, event.sector)
        assertTrue(event.relativeSector)
        assertEquals(3, event.clock)
        assertEquals(1, event.junction)
        assertEquals(null, event.causeCode)
    }

    @Test
    fun decodesHazardEvent() {
        val event = Messages.decode(vectors.getString("eventHazard").hexToBytes()) as EventMessage
        assertEquals(EventKind.HAZARD_START, event.kind)
        assertEquals(2001L, event.stationId)
        assertEquals(3, event.sequenceNumber)
        assertEquals(3, event.causeCode)
        assertEquals(150.0, event.distanceMeters!!, 1e-9)
    }

    @Test
    fun decodesSituation() {
        val situation = Messages.decode(vectors.getString("situation").hexToBytes()) as SituationMessage
        assertEquals(Level.CAUTION, situation.level)
        assertTrue(situation.egoFix)
        assertTrue(situation.egoMoving)
        assertEquals(5.0, situation.egoSpeedMps!!, 1e-9)
        assertEquals(12.3, situation.egoHeadingDeg!!, 1e-9)
        assertEquals(52.5163, situation.egoLatitudeDeg!!, 1e-9)
        assertEquals(13.3777, situation.egoLongitudeDeg!!, 1e-9)
        val item = situation.objects.single()
        assertEquals(1001L, item.stationId)
        assertEquals(-90.0, item.relativeBearingDeg!!, 1e-9)
        assertEquals(13.9, item.speedMps!!, 1e-9)
        assertEquals(5.1, item.timeToConflict!!, 1e-9)
        assertTrue(item.lightBar)
        // Zusatzinfos aus der CAM: bremst, verzögert, Blinker rechts
        assertTrue(item.brake)
        assertTrue(item.indicatorRight)
        assertTrue(!item.gas && !item.reversing && !item.indicatorLeft)
        assertEquals(-1.5, item.accelerationMps2!!, 1e-9)
        // Vorhergesagter Weg als Versatz ab der Position des Fahrzeugs, in Metern
        assertEquals(3, item.predictedPath.size)
        assertEquals(0.0, item.predictedPath[0].first, 1e-9)
        assertEquals(0.0, item.predictedPath[0].second, 1e-9)
        assertEquals(4.5, item.predictedPath[1].first, 1e-9)
        assertEquals(12.2, item.predictedPath[1].second, 1e-9)
        assertEquals(9.1, item.predictedPath[2].first, 1e-9)
        assertEquals(23.8, item.predictedPath[2].second, 1e-9)
        // Gemeldete Maße und der Hinweis "breites Fahrzeug kommt entgegen"
        assertEquals(6.5, item.lengthMeters!!, 1e-9)
        assertEquals(2.3, item.widthMeters!!, 1e-9)
        assertTrue(item.wideOncoming)
        val hazard = situation.hazards.single()
        assertEquals(3, hazard.causeCode)
        assertEquals(0.0, hazard.relativeBearingDeg!!, 1e-9)
    }

    @Test
    fun decodesSituationWithTrafficLight() {
        val situation = Messages.decode(vectors.getString("situationTrafficLight").hexToBytes()) as SituationMessage
        val light = situation.trafficLight!!
        assertEquals(1001001L, light.stationId)
        assertEquals(57.3, light.distanceMeters!!, 1e-9)
        // links Rot mit Untergrenze, geradeaus Grün ohne Restzeit aber mit querenden Fußgängern, rechts Gelb mit exakter Restzeit
        assertEquals(
            listOf(SignalInfo(1, 3, 12.3, true), SignalInfo(0, 6, pedestrians = true), SignalInfo(2, 8, 2.0, false)),
            light.signals,
        )

        // Lagebild ohne Ampel
        assertNull((Messages.decode(vectors.getString("situation").hexToBytes()) as SituationMessage).trafficLight)
    }

    @Test
    fun decodesCrosswalkSignal() {
        val situation = Messages.decode(vectors.getString("situationCrosswalk").hexToBytes()) as SituationMessage
        val light = situation.trafficLight!!
        assertTrue(light.crosswalk)
        assertEquals(4.0, light.distanceMeters!!, 1e-9)
        assertEquals(listOf(SignalInfo(0, 3)), light.signals)
        // Eine Zufahrt ist keine Furt
        assertTrue(!(Messages.decode(vectors.getString("situationTrafficLight").hexToBytes()) as SituationMessage).trafficLight!!.crosswalk)
    }

    @Test
    fun configEncodingMatchesPiExpectation() {
        assertEquals(vectors.getString("config"), ConfigMessage(RoadUserRole.PEDESTRIAN.code).encode().toHex())
    }

    @Test
    fun decodesJunctionGeometry() {
        val junction = Messages.decode(vectors.getString("junction").hexToBytes()) as JunctionMessage
        assertEquals(1001L, junction.stationId)
        assertEquals(7L, junction.geometryVersion)
        assertEquals(52.5163, junction.latitudeDeg, 1e-9)
        assertEquals(13.3777, junction.longitudeDeg, 1e-9)
        assertEquals(3, junction.elements.size)

        val cycleLane = junction.elements[0]
        assertEquals("cycle", JunctionKinds.key(cycleLane.kind))
        assertEquals(listOf("left", "straight"), cycleLane.maneuvers.map(Maneuvers::key))
        // Meter nach Osten und Norden, der erste Punkt liegt an der Haltlinie
        assertEquals(listOf(0.0 to -10.0, 0.5 to -30.0), cycleLane.points)
        assertEquals("motor", JunctionKinds.key(junction.elements[1].kind))
        assertEquals("crosswalk", JunctionKinds.key(junction.elements[2].kind))
        assertEquals(listOf(-8.0 to 12.0, 8.0 to 12.0), junction.elements[2].points)
    }

    @Test
    fun decodesJunctionSignalsInSituation() {
        val situation = Messages.decode(vectors.getString("situationJunction").hexToBytes()) as SituationMessage
        val signals = situation.junction!!
        assertEquals(7L, signals.geometryVersion)
        assertEquals(listOf("red", "green", "red", "green-permissive"), signals.phases.map(SignalPhases::key))
        assertEquals(setOf(0), signals.ownElements)
        // Ohne Kreuzungssicht fehlt das Feld
        assertNull((Messages.decode(vectors.getString("situation").hexToBytes()) as SituationMessage).junction)
    }

    @Test
    fun configOrdersJunctionViewOnlyWhenAsked() {
        assertEquals(vectors.getString("configJunction"), ConfigMessage(RoadUserRole.CYCLIST.code, junctionView = true).encode().toHex())
        // Ohne Angabe bleibt die Nachricht, wie ein älteres its-rx sie kennt
        assertEquals(vectors.getString("config"), ConfigMessage(RoadUserRole.PEDESTRIAN.code, junctionView = null).encode().toHex())
        assertEquals(0x00.toByte(), ConfigMessage(RoadUserRole.CYCLIST.code, junctionView = false).encode().last())
    }

    @Test
    fun mapOrderEncodingMatchesPiExpectation() {
        fun region(id: String, size: Long, sha256: String) =
            MapRegion(id, "", "", "$id-${sha256.take(16)}.cbrm", size, sha256, 1, "")
        val order = MapOrderMessage(listOf(
            region("DE-NW", 30239086, "5ca3a173d37965430123456789abcdef0123456789abcdef0123456789abcdef"),
            region("LI", 228511, "550b5f443745553924421b8f75b81215569d236fc6c5f4846da2a8a3e9d375e2"),
        ))
        assertEquals(vectors.getString("mapOrder"), order.encode().toHex())
        // Leere Bestellung: keine Region mehr
        assertEquals("a200120180", MapOrderMessage(emptyList()).encode().toHex())
    }

    @Test
    fun decodesLoadedMapsFromStatus() {
        val status = Messages.decode(vectors.getString("statusMaps").hexToBytes()) as StatusMessage
        assertTrue(status.supportsMapOrder)
        assertEquals(listOf("DE-NW-5ca3a173d3796543", "LI-550b5f4437455539"), status.loadedMaps)
        // Ohne Lade-Dienst: weder Bit noch Liste
        val plain = Messages.decode(vectors.getString("status").hexToBytes()) as StatusMessage
        assertFalse(plain.supportsMapOrder)
        assertTrue(plain.loadedMaps.isEmpty())
    }

    @Test
    fun egoEncodingMatchesPiExpectation() {
        val ego = EgoMessage(52.5163, 13.3777, 4.2, 87.5, 3.5, 250, yawRateDegPerSec = -12.5, headingTrusted = true)
        assertEquals(vectors.getString("ego"), ego.encode().toHex())
        // Für ein älteres its-rx fallen die Zusatzfelder weg (zwei Einträge weniger)
        val plain = ego.withoutExtensions().encode()
        assertEquals(0xa7.toByte(), plain[0])
        assertEquals(0xa9.toByte(), ego.encode()[0])
        // Fest eingestellte Position: ein Eintrag mehr, fällt für ein älteres its-rx ebenfalls weg
        val simulated = ego.copy(simulated = true)
        assertEquals(vectors.getString("egoSimulated"), simulated.encode().toHex())
        assertEquals(plain.toHex(), simulated.withoutExtensions().encode().toHex())
        // Mit Längsbeschleunigung (bremst mit 2,3 m/s²); fällt für ein älteres its-rx ebenfalls weg
        val braking = ego.copy(accelerationMps2 = -2.3)
        assertEquals(vectors.getString("egoAcceleration"), braking.encode().toHex())
        assertEquals(plain.toHex(), braking.withoutExtensions().encode().toHex())
    }

    @Test
    fun hmacMatchesPi() {
        val hmac = vectors.getJSONObject("hmac")
        val response = ChallengeResponse.respond(hmac.getString("psk").hexToBytes(), hmac.getString("challenge").hexToBytes())
        assertEquals(hmac.getString("response"), response.toHex())
    }
}
