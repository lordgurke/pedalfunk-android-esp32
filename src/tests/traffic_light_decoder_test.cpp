// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

/*
 * SPATEM/MAPEM-Dekodierung und Ampelzuordnung gegen echte (anonymisierte) Nachrichten
 */
#include "fixtures/hex.hpp"
#include "fixtures/traffic_light_messages.hpp"
#include "message_cbor.hpp"
#include "message_decoder.hpp"
#include "traffic_light_tracker.hpp"
#include <vanetza/asn1/spatem.hpp>
#include <vanetza/asn1/its/IntersectionState.h>
#include <vanetza/asn1/its/MovementEvent.h>
#include <vanetza/asn1/its/MovementState.h>
#include <vanetza/asn1/its/TimeChangeDetails.h>
#include <gtest/gtest.h>
#include <iostream>
#include <algorithm>
#include <string>
#include <vector>

using namespace citsbike;
using citsbike::fixtures::fromHex;

namespace
{

MapObservation decodeFixtureMap()
{
    const auto bytes = fromHex(fixtures::mapemHex);
    return decodeMapem(bytes.data(), bytes.size()).value();
}

SpatObservation decodeFixtureSpat(const char* hex)
{
    const auto bytes = fromHex(hex);
    return decodeSpatem(bytes.data(), bytes.size()).value();
}

const MapLane& laneById(const IntersectionGeometry& geometry, int laneId)
{
    const auto found = std::find_if(geometry.ingressLanes.begin(), geometry.ingressLanes.end(),
                                    [laneId](const MapLane& lane) { return lane.laneId == laneId; });
    EXPECT_NE(found, geometry.ingressLanes.end()) << "Fahrstreifen " << laneId;
    return *found;
}

SignalPhase phaseOf(const IntersectionSignalState& state, int signalGroup)
{
    for (const auto& group : state.groups) {
        if (group.signalGroup == signalGroup) {
            return group.phase;
        }
    }
    ADD_FAILURE() << "Signalgruppe " << signalGroup << " fehlt";
    return SignalPhase::unavailable;
}

// Rad relativ zum Referenzpunkt der Fixture-Kreuzung
EgoState egoAt(const IntersectionGeometry& geometry, LocalPoint offset, double headingDeg)
{
    EgoState ego;
    ego.hasFix = true;
    ego.position = LocalProjection(geometry.referencePoint).unproject(offset);
    ego.speedMps = 5.0;
    ego.headingDeg = headingDeg;
    return ego;
}

SignalPhase phaseFor(const TrafficLightReport& report, Maneuver maneuver)
{
    for (const auto& signalReport : report.signalReports) {
        if (signalReport.maneuver == maneuver) {
            return signalReport.phase;
        }
    }
    ADD_FAILURE() << "Fahrtrichtung " << maneuverKey(maneuver) << " fehlt";
    return SignalPhase::unavailable;
}

struct TimingFields
{
    long minEndTime = 0;
    std::optional<long> maxEndTime;
    std::optional<long> likelyTime;
};

/**
 * Selbst erzeugte SPATEM mit einer Signalgruppe (5, Rot) und Restzeit-Angaben –
 * die mitgeschnittenen Anlagen senden keine.
 */
vanetza::ByteBuffer encodeSpatemWithTiming(const TimingFields& fields, bool withSenderClock)
{
    vanetza::asn1::Spatem message;
    message->header.protocolVersion = 2;
    message->header.messageID = 4;
    message->header.stationID = 4711;

    auto* intersection = vanetza::asn1::allocate<IntersectionState_t>();
    intersection->id.id = 100;
    intersection->revision = 1;
    // IntersectionStatusObject: 16 Bit, alle 0
    intersection->status.buf = static_cast<std::uint8_t*>(vanetza::asn1::allocate(2));
    intersection->status.size = 2;
    intersection->status.bits_unused = 0;
    if (withSenderClock) {
        // Minute 34 der Stunde, 56,7 s
        intersection->moy = vanetza::asn1::allocate<MinuteOfTheYear_t>();
        *intersection->moy = 60 * 24 * 100 + 34;
        intersection->timeStamp = vanetza::asn1::allocate<DSecond_t>();
        *intersection->timeStamp = 56700;
    }

    auto* movement = vanetza::asn1::allocate<MovementState_t>();
    movement->signalGroup = 5;
    auto* event = vanetza::asn1::allocate<MovementEvent_t>();
    event->eventState = MovementPhaseState_stop_And_Remain;
    event->timing = vanetza::asn1::allocate<TimeChangeDetails_t>();
    event->timing->minEndTime = fields.minEndTime;
    if (fields.maxEndTime) {
        event->timing->maxEndTime = vanetza::asn1::allocate<TimeMark_t>();
        *event->timing->maxEndTime = *fields.maxEndTime;
    }
    if (fields.likelyTime) {
        event->timing->likelyTime = vanetza::asn1::allocate<TimeMark_t>();
        *event->timing->likelyTime = *fields.likelyTime;
    }
    EXPECT_EQ(ASN_SEQUENCE_ADD(&movement->state_time_speed, event), 0);
    EXPECT_EQ(ASN_SEQUENCE_ADD(&intersection->states, movement), 0);
    EXPECT_EQ(ASN_SEQUENCE_ADD(&message->spat.intersections, intersection), 0);

    EXPECT_TRUE(message.validate());
    return message.encode();
}

// Zeitstempel der selbst erzeugten SPATEM in Zehntelsekunden seit Stundenbeginn
constexpr long senderTenths = 34 * 600 + 567;

std::optional<RemainingTime> remainingFrom(const TimingFields& fields, bool withSenderClock = true)
{
    const auto bytes = encodeSpatemWithTiming(fields, withSenderClock);
    const auto spat = decodeSpatem(bytes.data(), bytes.size());
    EXPECT_TRUE(spat.has_value());
    if (!spat || spat->intersections.empty() || spat->intersections[0].groups.empty()) {
        ADD_FAILURE() << "SPATEM nicht dekodierbar";
        return std::nullopt;
    }
    EXPECT_EQ(spat->intersections[0].groups[0].signalGroup, 5);
    EXPECT_EQ(spat->intersections[0].groups[0].phase, SignalPhase::red);
    return spat->intersections[0].groups[0].remaining;
}

} // namespace

TEST(TrafficLightDecoder, MinEndTimeAloneIsOnlyALowerBound)
{
    const auto remaining = remainingFrom({ senderTenths + 123, std::nullopt, std::nullopt });
    ASSERT_TRUE(remaining.has_value());
    EXPECT_DOUBLE_EQ(remaining->seconds, 12.3);
    EXPECT_TRUE(remaining->isMinimum);

    // Spätestes Ende später als frühestes: weiterhin nur Untergrenze
    EXPECT_TRUE(remainingFrom({ senderTenths + 123, senderTenths + 300, std::nullopt })->isMinimum);
}

TEST(TrafficLightDecoder, EqualMinAndMaxEndTimeIsExact)
{
    const auto remaining = remainingFrom({ senderTenths + 80, senderTenths + 80, std::nullopt });
    ASSERT_TRUE(remaining.has_value());
    EXPECT_DOUBLE_EQ(remaining->seconds, 8.0);
    EXPECT_FALSE(remaining->isMinimum);
}

TEST(TrafficLightDecoder, LikelyTimeWinsOverMinEndTime)
{
    const auto remaining = remainingFrom({ senderTenths + 50, senderTenths + 400, senderTenths + 210 });
    ASSERT_TRUE(remaining.has_value());
    EXPECT_DOUBLE_EQ(remaining->seconds, 21.0);
    EXPECT_FALSE(remaining->isMinimum);

    // Unbekannter likelyTime (36001): zurück auf das früheste Ende
    const auto fallback = remainingFrom({ senderTenths + 50, std::nullopt, 36001 });
    ASSERT_TRUE(fallback.has_value());
    EXPECT_DOUBLE_EQ(fallback->seconds, 5.0);
    EXPECT_TRUE(fallback->isMinimum);
}

TEST(TrafficLightDecoder, LikelyTimeEqualToLatestEndIsOnlyAHorizon)
{
    // Beobachtet: Anlage ruht in Grün und meldet "wahrscheinlich = spätestens = in 60 s", frühestes Ende in 25 s
    const auto remaining = remainingFrom({ senderTenths + 250, senderTenths + 600, senderTenths + 600 });
    ASSERT_TRUE(remaining.has_value());
    EXPECT_DOUBLE_EQ(remaining->seconds, 25.0);
    EXPECT_TRUE(remaining->isMinimum);

    // Alle drei gleich: fester Umschaltzeitpunkt
    const auto fixed = remainingFrom({ senderTenths + 90, senderTenths + 90, senderTenths + 90 });
    ASSERT_TRUE(fixed.has_value());
    EXPECT_DOUBLE_EQ(fixed->seconds, 9.0);
    EXPECT_FALSE(fixed->isMinimum);
}

TEST(TrafficLightDecoder, ReportsStationClock)
{
    const auto withClock = encodeSpatemWithTiming({ senderTenths + 50, std::nullopt, std::nullopt }, true);
    const auto spat = decodeSpatem(withClock.data(), withClock.size());
    ASSERT_TRUE(spat.has_value());
    EXPECT_EQ(spat->intersections[0].stationTimeMs, (60LL * 24 * 100 + 34) * 60000 + 56700);

    const auto withoutClock = encodeSpatemWithTiming({ senderTenths + 50, std::nullopt, std::nullopt }, false);
    EXPECT_FALSE(decodeSpatem(withoutClock.data(), withoutClock.size())->intersections[0].stationTimeMs.has_value());
}

TEST(TrafficLightDecoder, RealMapemHasNoLayer)
{
    EXPECT_EQ(decodeFixtureMap().intersections.front().layerId, 0);
}

TEST(TrafficLightDecoder, NoRemainingTimeWithoutSenderClockOrWithUnknownMark)
{
    EXPECT_FALSE(remainingFrom({ senderTenths + 123, std::nullopt, std::nullopt }, false).has_value());
    EXPECT_FALSE(remainingFrom({ 36001, std::nullopt, std::nullopt }).has_value());
}

TEST(TrafficLightDecoder, RealSpatemHasNoRemainingTime)
{
    const SpatObservation spat = decodeFixtureSpat(fixtures::spatemStraightGreenHex);
    for (const auto& group : spat.intersections.front().groups) {
        EXPECT_FALSE(group.remaining.has_value());
    }
}

TEST(TrafficLightDecoder, DecodesRealMapem)
{
    const MapObservation map = decodeFixtureMap();
    EXPECT_EQ(map.stationId, 1001001u);
    ASSERT_EQ(map.intersections.size(), 1u);

    const IntersectionGeometry& geometry = map.intersections.front();
    EXPECT_EQ(geometry.intersectionId, 100u);
    EXPECT_NEAR(geometry.referencePoint.latitudeDeg, 52.5163, 1e-7);
    EXPECT_NEAR(geometry.referencePoint.longitudeDeg, 13.3777, 1e-7);
    // Ausfahrten sind nicht dabei, Fußgängerfurten stehen getrennt (drei Furten, je zwei Enden)
    EXPECT_EQ(geometry.ingressLanes.size(), 10u);
    ASSERT_EQ(geometry.crosswalkLanes.size(), 6u);
    const MapLane& curb = geometry.crosswalkLanes.front();
    EXPECT_EQ(curb.laneId, 18);
    ASSERT_EQ(curb.connections.size(), 1u);
    EXPECT_EQ(curb.connections[0].connectingLaneId, 19);
    EXPECT_EQ(curb.connections[0].signalGroup, 6);

    const MapLane& leftTurnLane = laneById(geometry, 13);
    EXPECT_EQ(leftTurnLane.approachId, 3);
    EXPECT_TRUE(leftTurnLane.cyclistAllowed);
    ASSERT_EQ(leftTurnLane.nodes.size(), 2u);
    EXPECT_NEAR(leftTurnLane.nodes[0].east, 11.2, 0.1);
    EXPECT_NEAR(leftTurnLane.nodes[0].north, -23.0, 0.1);
    EXPECT_LT(leftTurnLane.nodes[1].north, leftTurnLane.nodes[0].north);
    ASSERT_EQ(leftTurnLane.connections.size(), 1u);
    EXPECT_EQ(leftTurnLane.connections[0].signalGroup, 1);
    EXPECT_EQ(leftTurnLane.connections[0].maneuvers, maneuverBit(Maneuver::left));

    EXPECT_FALSE(laneById(geometry, 14).cyclistAllowed);
    EXPECT_FALSE(laneById(geometry, 2).cyclistAllowed);
    // Sieben Ausfahrt-Fahrstreifen; Nr. 4 führt nach Westen
    ASSERT_EQ(geometry.egressLanes.size(), 7u);
    const auto westExit = std::find_if(geometry.egressLanes.begin(), geometry.egressLanes.end(),
                                       [](const EgressLane& lane) { return lane.laneId == 4; });
    ASSERT_NE(westExit, geometry.egressLanes.end());
    EXPECT_NEAR(westExit->start.east, -12.0, 0.1);
    EXPECT_NEAR(*westExit->headingDeg, 264.0, 2.0);

    // Fahrstreifen 14: nur Kfz, Fahrstreifen 2: reine Busspur
    EXPECT_TRUE(laneById(geometry, 14).motorAllowed);
    EXPECT_FALSE(laneById(geometry, 2).motorAllowed);
    EXPECT_EQ(laneById(geometry, 1).connections.size(), 3u);
}

TEST(TrafficLightDecoder, DecodesRealSpatem)
{
    const SpatObservation spat = decodeFixtureSpat(fixtures::spatemStraightGreenHex);
    EXPECT_EQ(spat.stationId, 1001001u);
    ASSERT_EQ(spat.intersections.size(), 1u);
    const IntersectionSignalState& state = spat.intersections.front();
    EXPECT_EQ(state.intersectionId, 100u);
    EXPECT_EQ(state.groups.size(), 12u);
    EXPECT_EQ(phaseOf(state, 9), SignalPhase::green);
    EXPECT_EQ(phaseOf(state, 1), SignalPhase::red);
    EXPECT_EQ(phaseOf(state, 12), SignalPhase::unavailable);
}

TEST(TrafficLightDecoder, RejectsWrongAndBrokenMessages)
{
    const auto mapem = fromHex(fixtures::mapemHex);
    const auto spatem = fromHex(fixtures::spatemStraightGreenHex);
    EXPECT_FALSE(decodeSpatem(mapem.data(), mapem.size()).has_value());
    EXPECT_FALSE(decodeMapem(spatem.data(), spatem.size()).has_value());
    EXPECT_FALSE(decodeMapem(nullptr, 0).has_value());

    // Abgeschnittene Nachrichten jeder Länge dürfen nichts umwerfen
    for (std::size_t iFor1 = 0; iFor1 < mapem.size(); ++iFor1) {
        decodeMapem(mapem.data(), iFor1);
    }
    for (std::size_t iFor1 = 0; iFor1 < spatem.size(); ++iFor1) {
        decodeSpatem(spatem.data(), iFor1);
    }
}

TEST(TrafficLightRealIntersection, ApproachFromSouthShowsLeftAndStraight)
{
    const MapObservation map = decodeFixtureMap();
    const IntersectionGeometry& geometry = map.intersections.front();
    TrafficLightTracker tracker;
    const TimePoint now {};
    tracker.updateMap(map, now);
    tracker.updateSpat(decodeFixtureSpat(fixtures::spatemStraightGreenHex), now);

    // Haltlinie der Süd-Zufahrt liegt etwa bei (+14 | -23)
    const auto report = tracker.evaluate(egoAt(geometry, { 14.0, -80.0 }, 0.0), now);
    ASSERT_TRUE(report.has_value());
    EXPECT_EQ(report->stationId, 1001001u);
    EXPECT_NEAR(report->distanceMeters, 57.0, 2.0);
    ASSERT_EQ(report->signalReports.size(), 2u);
    EXPECT_EQ(report->signalReports[0].maneuver, Maneuver::left);
    EXPECT_EQ(report->signalReports[1].maneuver, Maneuver::straight);
    EXPECT_EQ(phaseFor(*report, Maneuver::left), SignalPhase::red);
    EXPECT_EQ(phaseFor(*report, Maneuver::straight), SignalPhase::green);

    tracker.updateSpat(decodeFixtureSpat(fixtures::spatemLeftPermissiveHex), now);
    const auto later = tracker.evaluate(egoAt(geometry, { 14.0, -80.0 }, 0.0), now);
    ASSERT_TRUE(later.has_value());
    EXPECT_EQ(phaseFor(*later, Maneuver::left), SignalPhase::greenPermissive);
    EXPECT_EQ(phaseFor(*later, Maneuver::straight), SignalPhase::green);
}

TEST(TrafficLightRealIntersection, ApproachFromWestShowsLeftAndRight)
{
    const MapObservation map = decodeFixtureMap();
    const IntersectionGeometry& geometry = map.intersections.front();
    TrafficLightTracker tracker;
    const TimePoint now {};
    tracker.updateMap(map, now);
    tracker.updateSpat(decodeFixtureSpat(fixtures::spatemCrossTrafficHex), now);

    // West-Zufahrt läuft Richtung Osten (ca. 84°), Haltlinie etwa bei (-10 | -18)
    const auto report = tracker.evaluate(egoAt(geometry, { -60.0, -23.0 }, 84.0), now);
    ASSERT_TRUE(report.has_value());
    ASSERT_EQ(report->signalReports.size(), 2u);
    EXPECT_EQ(phaseFor(*report, Maneuver::left), SignalPhase::greenPermissive);
    EXPECT_EQ(phaseFor(*report, Maneuver::right), SignalPhase::greenPermissive);

    // Gleichzeitig hat die Süd-Zufahrt Rot
    const auto south = tracker.evaluate(egoAt(geometry, { 14.0, -80.0 }, 0.0), now);
    ASSERT_TRUE(south.has_value());
    EXPECT_EQ(phaseFor(*south, Maneuver::straight), SignalPhase::red);
}

TEST(TrafficLightRealIntersection, NoLightWhenDrivingAway)
{
    const MapObservation map = decodeFixtureMap();
    const IntersectionGeometry& geometry = map.intersections.front();
    TrafficLightTracker tracker;
    const TimePoint now {};
    tracker.updateMap(map, now);
    tracker.updateSpat(decodeFixtureSpat(fixtures::spatemStraightGreenHex), now);

    // Südlich der Kreuzung, Fahrt nach Süden
    EXPECT_FALSE(tracker.evaluate(egoAt(geometry, { 5.0, -80.0 }, 180.0), now).has_value());
}

TEST(TrafficLightRealIntersection, PedestrianAtRealCrosswalk)
{
    const MapObservation map = decodeFixtureMap();
    const IntersectionGeometry& geometry = map.intersections.front();
    TrafficLightTracker tracker;
    tracker.setRole(RoadUserRole::pedestrian);
    const TimePoint now {};
    tracker.updateMap(map, now);
    tracker.updateSpat(decodeFixtureSpat(fixtures::spatemStraightGreenHex), now);

    // Furt zwischen Fahrstreifen 18 (-1,9 | -18,1) und 19 (-0,6 | -2,8), Signalgruppe 6 in beiden Richtungen.
    // Wartend 1,8 m nördlich des nördlichen Endes (am südlichen Ende läge direkt daneben eine zweite Furt).
    EgoState waiting = egoAt(geometry, { -0.5, -1.0 }, 0.0);
    waiting.speedMps = 0.0;
    waiting.headingDeg.reset();
    const auto report = tracker.evaluate(waiting, now);
    ASSERT_TRUE(report.has_value());
    EXPECT_TRUE(report->crosswalk);
    ASSERT_EQ(report->signalReports.size(), 1u);
    EXPECT_EQ(report->signalReports[0].phase, SignalPhase::greenPermissive);
    EXPECT_NEAR(report->distanceMeters, 1.8, 0.3);
}

TEST(TrafficLightRealIntersection, CarUsesGeneralLanesAtRealIntersection)
{
    const MapObservation map = decodeFixtureMap();
    const IntersectionGeometry& geometry = map.intersections.front();
    TrafficLightTracker tracker;
    tracker.setRole(RoadUserRole::car);
    const TimePoint now {};
    tracker.updateMap(map, now);
    tracker.updateSpat(decodeFixtureSpat(fixtures::spatemStraightGreenHex), now);

    // Süd-Zufahrt: für Kfz dieselben Signalgruppen wie fürs Rad (links 1, geradeaus 9)
    const auto report = tracker.evaluate(egoAt(geometry, { 14.0, -80.0 }, 0.0), now);
    ASSERT_TRUE(report.has_value());
    EXPECT_FALSE(report->crosswalk);
    EXPECT_EQ(phaseFor(*report, Maneuver::left), SignalPhase::red);
    EXPECT_EQ(phaseFor(*report, Maneuver::straight), SignalPhase::green);
}

TEST(TrafficLightRealIntersection, RightTurnAcrossCrosswalkWithPedestrianGreen)
{
    const MapObservation map = decodeFixtureMap();
    const IntersectionGeometry& geometry = map.intersections.front();
    TrafficLightTracker tracker;
    const TimePoint now {};
    tracker.updateMap(map, now);

    // West-Zufahrt: Rechtsabbiegen (bedingt Grün) kreuzt die Furt über den südlichen Arm, die gleichzeitig Grün hat.
    // Linksabbiegen führt in den nördlichen Arm – dort beschreibt die MAPEM keine Furt.
    tracker.updateSpat(decodeFixtureSpat(fixtures::spatemCrossTrafficHex), now);
    const auto west = tracker.evaluate(egoAt(geometry, { -60.0, -23.0 }, 84.0), now);
    ASSERT_TRUE(west.has_value());
    ASSERT_EQ(west->signalReports.size(), 2u);
    EXPECT_EQ(west->signalReports[0].maneuver, Maneuver::left);
    EXPECT_FALSE(west->signalReports[0].pedestriansCrossing);
    EXPECT_EQ(west->signalReports[1].maneuver, Maneuver::right);
    EXPECT_TRUE(west->signalReports[1].pedestriansCrossing);

    // Nord-Zufahrt zu einem anderen Zeitpunkt: Rechtsabbiegen in den westlichen Arm über dessen Furt (Grün),
    // geradeaus über die südliche Furt (Rot)
    tracker.updateSpat(decodeFixtureSpat(fixtures::spatemStraightGreenHex), now);
    const auto north = tracker.evaluate(egoAt(geometry, { 7.0, 45.0 }, 188.0), now);
    ASSERT_TRUE(north.has_value());
    ASSERT_EQ(north->signalReports.size(), 2u);
    EXPECT_EQ(north->signalReports[0].maneuver, Maneuver::straight);
    EXPECT_FALSE(north->signalReports[0].pedestriansCrossing);
    EXPECT_EQ(north->signalReports[1].maneuver, Maneuver::right);
    EXPECT_TRUE(north->signalReports[1].pedestriansCrossing);
}

TEST(TrafficLightRealIntersection, JunctionViewOfRealIntersection)
{
    const TimePoint now {};
    const MapObservation map = decodeFixtureMap();
    TrafficLightTracker tracker;
    tracker.updateMap(map, now);
    tracker.updateSpat(decodeFixtureSpat(fixtures::spatemCrossTrafficHex), now);

    EgoState ego;
    ego.hasFix = true;
    ego.position = map.intersections[0].referencePoint;
    const auto junction = tracker.evaluateJunction(ego, now);
    ASSERT_TRUE(junction.has_value());

    // Alle zehn Zufahrts-Fahrstreifen und mindestens eine Furt, jedes Element mit Linie und Signal
    const auto count = [&junction](JunctionElementKind kind) {
        return std::count_if(junction->elements.begin(), junction->elements.end(),
                             [kind](const JunctionElement& element) { return element.kind == kind; });
    };
    EXPECT_EQ(junction->elements.size() - static_cast<std::size_t>(count(JunctionElementKind::crosswalk)), 10u);
    EXPECT_GE(count(JunctionElementKind::crosswalk), 1);
    bool anyGreen = false;
    bool anyRed = false;
    for (const JunctionElement& element : junction->elements) {
        EXPECT_GE(element.points.size(), 2u);
        ASSERT_FALSE(element.signalStates.empty());
        for (const JunctionSignal& signalState : element.signalStates) {
            anyGreen |= signalState.phase == SignalPhase::green || signalState.phase == SignalPhase::greenPermissive;
            anyRed |= signalState.phase == SignalPhase::red;
        }
    }
    // Querverkehr hat Grün, die Zufahrt Süd Rot
    EXPECT_TRUE(anyGreen);
    EXPECT_TRUE(anyRed);

    // Die Geometrie muss bequem in eine fragmentierte BLE-Nachricht passen (Grenze der App: 4096 Byte)
    SituationSnapshot snapshot;
    snapshot.junction = junction;
    const std::size_t geometryBytes = junctionToCbor(*junction).size();
    const std::size_t signalBytes = situationToCbor(snapshot).size() - situationToCbor(snapshot, false).size();
    RecordProperty("junctionGeometryBytes", static_cast<int>(geometryBytes));
    RecordProperty("junctionSignalBytes", static_cast<int>(signalBytes));
    std::cout << "Kreuzungssicht: " << junction->elements.size() << " Elemente, Geometrie " << geometryBytes
              << " Byte, Signale je Lagebild " << signalBytes << " Byte\n";
    EXPECT_LT(geometryBytes, 1000u);
    EXPECT_LT(signalBytes, 64u);
}
