// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "traffic_light_tracker.hpp"
#include <gtest/gtest.h>

using namespace citsbike;
using namespace std::chrono_literals;

namespace
{

const GeoPosition crossing { 52.5163, 13.3777 };

/**
 * Zufahrts-Fahrstreifen von Süden: Haltlinie 10 m südlich des Referenzpunkts, Fahrt nach Norden
 */
MapLane northboundLane(int laneId, double east, bool cyclistAllowed, int signalGroup, Maneuver maneuver)
{
    MapLane lane;
    lane.laneId = laneId;
    lane.approachId = 1;
    lane.cyclistAllowed = cyclistAllowed;
    lane.nodes = { { east, -10.0 }, { east, -30.0 } };
    lane.connections = { LaneConnection { signalGroup, maneuverBit(maneuver) } };
    return lane;
}

MapObservation mapWith(std::uint32_t stationId, GeoPosition referencePoint, std::vector<MapLane> lanes)
{
    IntersectionGeometry geometry;
    geometry.intersectionId = 100;
    geometry.revision = 1;
    geometry.referencePoint = referencePoint;
    geometry.ingressLanes = std::move(lanes);
    return MapObservation { stationId, { geometry } };
}

SpatObservation spatWith(std::uint32_t stationId, std::vector<SignalGroupState> groups)
{
    return SpatObservation { stationId, { IntersectionSignalState { 100, std::move(groups) } } };
}

EgoState egoAt(LocalPoint offset, std::optional<double> headingDeg)
{
    EgoState ego;
    ego.hasFix = true;
    ego.position = LocalProjection(crossing).unproject(offset);
    ego.speedMps = 5.0;
    ego.headingDeg = headingDeg;
    return ego;
}

/**
 * Karte, die den eigenen Standort auf Ebene 0 legt und jeden anderen Punkt auf die eingestellte Ebene
 */
class FixedRoadLevel : public RoadLevelCheck
{
public:
    FixedRoadLevel(GeoPosition own, int otherLevel) : own_(own), otherLevel_(otherLevel) {}

    std::optional<int> levelAt(const GeoPosition& position, double) override
    {
        ++calls;
        if (distance(LocalProjection(own_).project(position), LocalPoint {}) < 1.0) {
            return 0;
        }
        lastObject = position;
        return otherLevel_;
    }

    // Diese Karte führt keine Ampeln – geprüft wird über die Zuordnung zum Weg
    std::optional<int> signalLevelNear(const GeoPosition&, double) override { return std::nullopt; }

    int calls = 0;
    GeoPosition lastObject;

private:
    GeoPosition own_;
    int otherLevel_;
};

TrafficLightTracker simpleTracker(TimePoint now, SignalPhase phase = SignalPhase::red)
{
    TrafficLightTracker tracker;
    tracker.updateMap(mapWith(1, crossing, { northboundLane(1, 0.0, true, 5, Maneuver::straight) }), now);
    tracker.updateSpat(spatWith(1, { { 5, phase } }), now);
    return tracker;
}

} // namespace

TEST(TrafficLightTracker, ReportsDistanceToStopLine)
{
    const TimePoint now {};
    auto tracker = simpleTracker(now);
    const auto report = tracker.evaluate(egoAt({ 2.0, -110.0 }, 0.0), now);
    ASSERT_TRUE(report.has_value());
    EXPECT_NEAR(report->distanceMeters, 100.0, 0.5);
    ASSERT_EQ(report->signalReports.size(), 1u);
    EXPECT_EQ(report->signalReports[0].maneuver, Maneuver::straight);
    EXPECT_EQ(report->signalReports[0].phase, SignalPhase::red);
}

TEST(TrafficLightTracker, NeedsFixAndHeading)
{
    const TimePoint now {};
    auto tracker = simpleTracker(now);
    EXPECT_FALSE(tracker.evaluate(egoAt({ 0.0, -50.0 }, std::nullopt), now).has_value());

    EgoState noFix = egoAt({ 0.0, -50.0 }, 0.0);
    noFix.hasFix = false;
    EXPECT_FALSE(tracker.evaluate(noFix, now).has_value());
}

TEST(TrafficLightTracker, IgnoresApproachWithOtherHeading)
{
    const TimePoint now {};
    auto tracker = simpleTracker(now);
    EXPECT_TRUE(tracker.evaluate(egoAt({ 0.0, -50.0 }, 30.0), now).has_value());
    EXPECT_FALSE(tracker.evaluate(egoAt({ 0.0, -50.0 }, 90.0), now).has_value());
    EXPECT_FALSE(tracker.evaluate(egoAt({ 0.0, -50.0 }, 180.0), now).has_value());
}

TEST(TrafficLightTracker, IgnoresFarAndParallelRoads)
{
    const TimePoint now {};
    auto tracker = simpleTracker(now);
    EXPECT_FALSE(tracker.evaluate(egoAt({ 0.0, -400.0 }, 0.0), now).has_value());
    // Parallelstraße 80 m daneben
    EXPECT_FALSE(tracker.evaluate(egoAt({ 80.0, -60.0 }, 0.0), now).has_value());
}

TEST(TrafficLightTracker, KeepsLightWhileWaitingAtStopLineOnly)
{
    const TimePoint now {};
    auto tracker = simpleTracker(now);
    // GNSS-Fehler: scheinbar 5 m hinter der Haltlinie
    const auto waiting = tracker.evaluate(egoAt({ 0.0, -5.0 }, 0.0), now);
    ASSERT_TRUE(waiting.has_value());
    EXPECT_DOUBLE_EQ(waiting->distanceMeters, 0.0);
    // Mitten auf der Kreuzung ist die Ampel passiert
    EXPECT_FALSE(tracker.evaluate(egoAt({ 0.0, 5.0 }, 0.0), now).has_value());
}

TEST(TrafficLightTracker, HidesStaleSignalState)
{
    const TimePoint start {};
    auto tracker = simpleTracker(start);
    EXPECT_TRUE(tracker.evaluate(egoAt({ 0.0, -50.0 }, 0.0), start + 1500ms).has_value());
    EXPECT_FALSE(tracker.evaluate(egoAt({ 0.0, -50.0 }, 0.0), start + 2500ms).has_value());
}

TEST(TrafficLightTracker, NeedsMapAndSpat)
{
    const TimePoint now {};
    TrafficLightTracker onlySpat;
    onlySpat.updateSpat(spatWith(1, { { 5, SignalPhase::green } }), now);
    EXPECT_FALSE(onlySpat.evaluate(egoAt({ 0.0, -50.0 }, 0.0), now).has_value());

    TrafficLightTracker onlyMap;
    onlyMap.updateMap(mapWith(1, crossing, { northboundLane(1, 0.0, true, 5, Maneuver::straight) }), now);
    EXPECT_FALSE(onlyMap.evaluate(egoAt({ 0.0, -50.0 }, 0.0), now).has_value());
}

TEST(TrafficLightTracker, PrefersCyclistLanes)
{
    const TimePoint now {};
    TrafficLightTracker tracker;
    // Linksabbiegen: Busspur (Gruppe 2) und Streifen mit Radverkehr (Gruppe 4)
    tracker.updateMap(mapWith(1, crossing, {
        northboundLane(1, 0.0, false, 2, Maneuver::left),
        northboundLane(2, 3.0, true, 4, Maneuver::left),
    }), now);
    tracker.updateSpat(spatWith(1, { { 2, SignalPhase::green }, { 4, SignalPhase::red } }), now);

    const auto report = tracker.evaluate(egoAt({ 0.0, -50.0 }, 0.0), now);
    ASSERT_TRUE(report.has_value());
    ASSERT_EQ(report->signalReports.size(), 1u);
    EXPECT_EQ(report->signalReports[0].phase, SignalPhase::red);
}

TEST(TrafficLightTracker, UsesAllLanesWithoutCyclistFlag)
{
    const TimePoint now {};
    TrafficLightTracker tracker;
    tracker.updateMap(mapWith(1, crossing, { northboundLane(1, 0.0, false, 2, Maneuver::straight) }), now);
    tracker.updateSpat(spatWith(1, { { 2, SignalPhase::green } }), now);
    EXPECT_TRUE(tracker.evaluate(egoAt({ 0.0, -50.0 }, 0.0), now).has_value());
}

TEST(TrafficLightTracker, MostRestrictiveGroupWinsPerManeuver)
{
    const TimePoint now {};
    TrafficLightTracker tracker;
    tracker.updateMap(mapWith(1, crossing, {
        northboundLane(1, 0.0, true, 2, Maneuver::straight),
        northboundLane(2, 3.0, true, 4, Maneuver::straight),
    }), now);
    tracker.updateSpat(spatWith(1, { { 2, SignalPhase::green }, { 4, SignalPhase::amber } }), now);
    EXPECT_EQ(tracker.evaluate(egoAt({ 0.0, -50.0 }, 0.0), now)->signalReports[0].phase, SignalPhase::amber);

    // Fehlt eine Gruppe in der SPATEM, gibt es kein Grün
    tracker.updateSpat(spatWith(1, { { 2, SignalPhase::green } }), now);
    EXPECT_EQ(tracker.evaluate(egoAt({ 0.0, -50.0 }, 0.0), now)->signalReports[0].phase, SignalPhase::unavailable);
}

TEST(TrafficLightTracker, OrdersManeuversLeftStraightRight)
{
    const TimePoint now {};
    TrafficLightTracker tracker;
    tracker.updateMap(mapWith(1, crossing, {
        northboundLane(1, 0.0, true, 1, Maneuver::right),
        northboundLane(2, 3.0, true, 2, Maneuver::straight),
        northboundLane(3, 6.0, true, 3, Maneuver::left),
    }), now);
    tracker.updateSpat(spatWith(1, { { 1, SignalPhase::green }, { 2, SignalPhase::red }, { 3, SignalPhase::redAmber } }), now);

    const auto report = tracker.evaluate(egoAt({ 3.0, -50.0 }, 0.0), now);
    ASSERT_TRUE(report.has_value());
    ASSERT_EQ(report->signalReports.size(), 3u);
    EXPECT_EQ(report->signalReports[0].maneuver, Maneuver::left);
    EXPECT_EQ(report->signalReports[0].phase, SignalPhase::redAmber);
    EXPECT_EQ(report->signalReports[1].maneuver, Maneuver::straight);
    EXPECT_EQ(report->signalReports[2].maneuver, Maneuver::right);
}

TEST(TrafficLightTracker, SeparatesStationsWithSameIntersectionId)
{
    const TimePoint now {};
    TrafficLightTracker tracker;
    // Zwei Anlagen hintereinander, beide mit IntersectionID 100 (so in der Praxis gesehen)
    const GeoPosition nextCrossing = LocalProjection(crossing).unproject({ 0.0, 200.0 });
    tracker.updateMap(mapWith(1, crossing, { northboundLane(1, 0.0, true, 5, Maneuver::straight) }), now);
    tracker.updateMap(mapWith(2, nextCrossing, { northboundLane(1, 0.0, true, 5, Maneuver::straight) }), now);
    tracker.updateSpat(spatWith(1, { { 5, SignalPhase::red } }), now);
    tracker.updateSpat(spatWith(2, { { 5, SignalPhase::green } }), now);
    EXPECT_EQ(tracker.knownIntersectionCount(), 2u);

    const auto before = tracker.evaluate(egoAt({ 0.0, -40.0 }, 0.0), now);
    ASSERT_TRUE(before.has_value());
    EXPECT_EQ(before->stationId, 1u);
    EXPECT_EQ(before->signalReports[0].phase, SignalPhase::red);

    // Erste Kreuzung passiert: jetzt gilt die nächste
    const auto after = tracker.evaluate(egoAt({ 0.0, 20.0 }, 0.0), now);
    ASSERT_TRUE(after.has_value());
    EXPECT_EQ(after->stationId, 2u);
    EXPECT_NEAR(after->distanceMeters, 170.0, 0.5);
}

TEST(TrafficLightTracker, RebuildsGeometryOnlyOnNewRevision)
{
    const TimePoint now {};
    auto tracker = simpleTracker(now);
    // Gleiche Revision mit anderer Geometrie wird ignoriert
    tracker.updateMap(mapWith(1, crossing, { northboundLane(1, 0.0, true, 6, Maneuver::left) }), now);
    EXPECT_EQ(tracker.evaluate(egoAt({ 0.0, -50.0 }, 0.0), now)->signalReports[0].maneuver, Maneuver::straight);

    MapObservation revised = mapWith(1, crossing, { northboundLane(1, 0.0, true, 5, Maneuver::left) });
    revised.intersections[0].revision = 2;
    tracker.updateMap(revised, now);
    EXPECT_EQ(tracker.evaluate(egoAt({ 0.0, -50.0 }, 0.0), now)->signalReports[0].maneuver, Maneuver::left);
}

TEST(TrafficLightTracker, ForgetsIntersectionsAndLimitsTheirNumber)
{
    const TimePoint start {};
    TrafficLightParameters parameters;
    parameters.maxIntersections = 4;
    parameters.maxMapAgeSeconds = 60.0;
    TrafficLightTracker tracker(parameters);
    for (std::uint32_t iFor1 = 0; iFor1 < 10; ++iFor1) {
        tracker.updateSpat(spatWith(iFor1, { { 5, SignalPhase::red } }), start + std::chrono::seconds(iFor1));
    }
    EXPECT_EQ(tracker.knownIntersectionCount(), 4u);

    tracker.evaluate(egoAt({ 0.0, 0.0 }, 0.0), start + 120s);
    EXPECT_EQ(tracker.knownIntersectionCount(), 0u);
}

TEST(TrafficLightTracker, IgnoresUnusableLanes)
{
    const TimePoint now {};
    TrafficLightTracker tracker;
    MapLane singleNode = northboundLane(1, 0.0, true, 5, Maneuver::straight);
    singleNode.nodes.resize(1);
    MapLane withoutSignal = northboundLane(2, 3.0, true, 5, Maneuver::straight);
    withoutSignal.connections.clear();
    tracker.updateMap(mapWith(1, crossing, { singleNode, withoutSignal }), now);
    tracker.updateSpat(spatWith(1, { { 5, SignalPhase::green } }), now);
    EXPECT_FALSE(tracker.evaluate(egoAt({ 0.0, -50.0 }, 0.0), now).has_value());
}

TEST(TrafficLight, MapsRawPhaseValues)
{
    EXPECT_EQ(toSignalPhase(3), SignalPhase::red);
    EXPECT_EQ(toSignalPhase(6), SignalPhase::green);
    EXPECT_EQ(toSignalPhase(42), SignalPhase::unavailable);
    EXPECT_EQ(toSignalPhase(-1), SignalPhase::unavailable);
    EXPECT_EQ(signalPhaseKey(SignalPhase::redAmber), "red-amber");
    EXPECT_EQ(maneuverKey(Maneuver::left), "left");
}

TEST(TrafficLight, ComputesRemainingTimeFromSenderClock)
{
    // 12:34:56,7 in der Stunde -> Minute 34, 56700 ms; TimeMark = Zehntelsekunden seit Stundenbeginn
    const long minuteOfYear = 60 * 24 * 100 + 34;
    const long nowTenths = 34 * 600 + 567;
    EXPECT_DOUBLE_EQ(secondsUntilTimeMark(nowTenths + 123, minuteOfYear, 56700).value(), 12.3);
    EXPECT_DOUBLE_EQ(secondsUntilTimeMark(nowTenths, minuteOfYear, 56700).value(), 0.0);
    // Knapp abgelaufen: 0 statt "in einer Stunde"
    EXPECT_DOUBLE_EQ(secondsUntilTimeMark(nowTenths - 20, minuteOfYear, 56700).value(), 0.0);
}

TEST(TrafficLight, RemainingTimeWrapsIntoNextHour)
{
    // 59:50,0 -> TimeMark 100 liegt 20 s später in der nächsten Stunde
    EXPECT_DOUBLE_EQ(secondsUntilTimeMark(100, 59, 50000).value(), 20.0);
}

TEST(TrafficLight, RejectsUnknownOrBrokenTimeValues)
{
    EXPECT_FALSE(secondsUntilTimeMark(36000, 10, 0).has_value());
    EXPECT_FALSE(secondsUntilTimeMark(36001, 10, 0).has_value());
    EXPECT_FALSE(secondsUntilTimeMark(-1, 10, 0).has_value());
    EXPECT_FALSE(secondsUntilTimeMark(100, 527040, 0).has_value());
    EXPECT_FALSE(secondsUntilTimeMark(100, 10, 65535).has_value());
    EXPECT_FALSE(secondsUntilTimeMark(100, -1, 0).has_value());
}

TEST(TrafficLightTracker, ReportsRemainingTimeMinusAgeOfSpat)
{
    const TimePoint start {};
    TrafficLightTracker tracker;
    tracker.updateMap(mapWith(1, crossing, { northboundLane(1, 0.0, true, 5, Maneuver::straight) }), start);
    tracker.updateSpat(spatWith(1, { { 5, SignalPhase::red, RemainingTime { 10.0, true } } }), start);

    const auto fresh = tracker.evaluate(egoAt({ 0.0, -50.0 }, 0.0), start);
    ASSERT_TRUE(fresh->signalReports[0].remaining.has_value());
    EXPECT_DOUBLE_EQ(fresh->signalReports[0].remaining->seconds, 10.0);
    EXPECT_TRUE(fresh->signalReports[0].remaining->isMinimum);

    const auto later = tracker.evaluate(egoAt({ 0.0, -50.0 }, 0.0), start + 1500ms);
    EXPECT_DOUBLE_EQ(later->signalReports[0].remaining->seconds, 8.5);
}

TEST(TrafficLightTracker, RemainingTimeNeverGetsNegative)
{
    const TimePoint start {};
    TrafficLightTracker tracker;
    tracker.updateMap(mapWith(1, crossing, { northboundLane(1, 0.0, true, 5, Maneuver::straight) }), start);
    tracker.updateSpat(spatWith(1, { { 5, SignalPhase::amber, RemainingTime { 0.5, false } } }), start);
    EXPECT_DOUBLE_EQ(tracker.evaluate(egoAt({ 0.0, -50.0 }, 0.0), start + 1500ms)->signalReports[0].remaining->seconds, 0.0);
}

TEST(TrafficLightTracker, RemainingTimeComesFromDecisiveGroup)
{
    const TimePoint now {};
    TrafficLightTracker tracker;
    tracker.updateMap(mapWith(1, crossing, {
        northboundLane(1, 0.0, true, 2, Maneuver::straight),
        northboundLane(2, 3.0, true, 4, Maneuver::straight),
    }), now);
    tracker.updateSpat(spatWith(1, {
        { 2, SignalPhase::green, RemainingTime { 20.0, false } },
        { 4, SignalPhase::red, RemainingTime { 7.0, false } },
    }), now);

    const auto report = tracker.evaluate(egoAt({ 0.0, -50.0 }, 0.0), now);
    EXPECT_EQ(report->signalReports[0].phase, SignalPhase::red);
    EXPECT_DOUBLE_EQ(report->signalReports[0].remaining->seconds, 7.0);
}

TEST(TrafficLightTracker, NoRemainingTimeWithoutTiming)
{
    const TimePoint now {};
    auto tracker = simpleTracker(now);
    EXPECT_FALSE(tracker.evaluate(egoAt({ 0.0, -50.0 }, 0.0), now)->signalReports[0].remaining.has_value());
}

namespace
{

// Furt quer zur Straße: von West (-8 | 0) nach Ost (+8 | 0), je Gehrichtung eine eigene Signalgruppe
std::vector<MapLane> crosswalkPair(int westToEastGroup = 21, int eastToWestGroup = 22)
{
    MapLane west;
    west.laneId = 50;
    west.nodes = { { -8.0, 0.0 }, { -9.0, 0.0 } };
    west.connections = { LaneConnection { westToEastGroup, 0, 51 } };
    MapLane east;
    east.laneId = 51;
    east.nodes = { { 8.0, 0.0 }, { 9.0, 0.0 } };
    east.connections = { LaneConnection { eastToWestGroup, 0, 50 } };
    return { west, east };
}

MapObservation mapWithCrosswalk(std::vector<MapLane> ingressLanes = {})
{
    MapObservation map = mapWith(1, crossing, std::move(ingressLanes));
    map.intersections[0].crosswalkLanes = crosswalkPair();
    return map;
}

EgoState pedestrianAt(LocalPoint offset, std::optional<double> headingDeg, double speedMps)
{
    EgoState ego = egoAt(offset, headingDeg);
    ego.speedMps = speedMps;
    return ego;
}

TrafficLightTracker pedestrianTracker(TimePoint now)
{
    TrafficLightTracker tracker;
    tracker.setRole(RoadUserRole::pedestrian);
    tracker.updateMap(mapWithCrosswalk({ northboundLane(1, 0.0, true, 5, Maneuver::straight) }), now);
    tracker.updateSpat(spatWith(1, { { 5, SignalPhase::green }, { 21, SignalPhase::red }, { 22, SignalPhase::greenPermissive } }), now);
    return tracker;
}

} // namespace

TEST(TrafficLightRole, PedestrianWaitingAtCurbGetsCrosswalkSignal)
{
    const TimePoint now {};
    auto tracker = pedestrianTracker(now);
    // Steht 3 m vor dem westlichen Bordstein, ohne Kurs
    const auto report = tracker.evaluate(pedestrianAt({ -11.0, 1.0 }, std::nullopt, 0.0), now);
    ASSERT_TRUE(report.has_value());
    EXPECT_TRUE(report->crosswalk);
    EXPECT_NEAR(report->distanceMeters, 3.0, 0.1);
    ASSERT_EQ(report->signalReports.size(), 1u);
    EXPECT_EQ(report->signalReports[0].phase, SignalPhase::red);

    // Am östlichen Bordstein gilt die Gegenrichtung
    const auto opposite = tracker.evaluate(pedestrianAt({ 9.0, 0.0 }, std::nullopt, 0.0), now);
    ASSERT_TRUE(opposite.has_value());
    EXPECT_EQ(opposite->signalReports[0].phase, SignalPhase::greenPermissive);
}

TEST(TrafficLightRole, WalkingPedestrianKeepsSignalOfWalkingDirection)
{
    const TimePoint now {};
    auto tracker = pedestrianTracker(now);
    // Geht nach Osten und ist schon über die Mitte: weiter das Signal West->Ost, nicht das der Gegenrichtung
    const auto report = tracker.evaluate(pedestrianAt({ 5.0, 0.0 }, 90.0, 1.3), now);
    ASSERT_TRUE(report.has_value());
    EXPECT_EQ(report->signalReports[0].phase, SignalPhase::red);
    EXPECT_DOUBLE_EQ(report->distanceMeters, 0.0);

    // Geht nach Westen an derselben Stelle: Signal Ost->West
    const auto westbound = tracker.evaluate(pedestrianAt({ 5.0, 0.0 }, 270.0, 1.3), now);
    ASSERT_TRUE(westbound.has_value());
    EXPECT_EQ(westbound->signalReports[0].phase, SignalPhase::greenPermissive);
}

TEST(TrafficLightRole, PedestrianFarFromCrosswalkGetsNothing)
{
    const TimePoint now {};
    auto tracker = pedestrianTracker(now);
    EXPECT_FALSE(tracker.evaluate(pedestrianAt({ -40.0, 0.0 }, std::nullopt, 0.0), now).has_value());
    EXPECT_FALSE(tracker.evaluate(pedestrianAt({ -9.0, 30.0 }, std::nullopt, 0.0), now).has_value());
    // Auf der Fahrbahn-Zufahrt: Fußgänger bekommen kein Fahrsignal
    EXPECT_FALSE(tracker.evaluate(pedestrianAt({ 0.0, -50.0 }, 0.0, 1.3), now).has_value());
}

TEST(TrafficLightRole, CyclistDoesNotGetCrosswalkSignals)
{
    const TimePoint now {};
    TrafficLightTracker tracker;
    tracker.updateMap(mapWithCrosswalk(), now);
    tracker.updateSpat(spatWith(1, { { 21, SignalPhase::green } }), now);
    EXPECT_FALSE(tracker.evaluate(egoAt({ -11.0, 0.0 }, 90.0), now).has_value());
}

TEST(TrafficLightRole, CarPrefersMotorLanesAndSkipsBikeLanes)
{
    const TimePoint now {};
    // Radfahrstreifen (Gruppe 7), Busspur mit Radverkehr (Gruppe 8), allgemeiner Fahrstreifen (Gruppe 9)
    MapLane bikeLane = northboundLane(1, 0.0, true, 7, Maneuver::straight);
    bikeLane.isBikeLane = true;
    MapLane busLane = northboundLane(2, 3.0, true, 8, Maneuver::straight);
    MapLane generalLane = northboundLane(3, 6.0, false, 9, Maneuver::straight);
    generalLane.motorAllowed = true;
    const MapObservation map = mapWith(1, crossing, { bikeLane, busLane, generalLane });
    const SpatObservation spat = spatWith(1, { { 7, SignalPhase::green }, { 8, SignalPhase::green }, { 9, SignalPhase::red } });

    TrafficLightTracker carTracker;
    carTracker.setRole(RoadUserRole::car);
    carTracker.updateMap(map, now);
    carTracker.updateSpat(spat, now);
    EXPECT_EQ(carTracker.evaluate(egoAt({ 3.0, -50.0 }, 0.0), now)->signalReports[0].phase, SignalPhase::red);

    // Rad: die beiden Streifen mit Radverkehr, beide Grün
    TrafficLightTracker bikeTracker;
    bikeTracker.updateMap(map, now);
    bikeTracker.updateSpat(spat, now);
    EXPECT_EQ(bikeTracker.evaluate(egoAt({ 3.0, -50.0 }, 0.0), now)->signalReports[0].phase, SignalPhase::green);
}

TEST(TrafficLightRole, ChangingRoleRebuildsKnownIntersections)
{
    const TimePoint now {};
    MapLane busLane = northboundLane(2, 3.0, true, 8, Maneuver::straight);
    MapLane generalLane = northboundLane(3, 6.0, false, 9, Maneuver::straight);
    generalLane.motorAllowed = true;
    TrafficLightTracker tracker;
    tracker.updateMap(mapWith(1, crossing, { busLane, generalLane }), now);
    tracker.updateSpat(spatWith(1, { { 8, SignalPhase::green }, { 9, SignalPhase::red } }), now);
    EXPECT_EQ(tracker.evaluate(egoAt({ 3.0, -50.0 }, 0.0), now)->signalReports[0].phase, SignalPhase::green);

    // Ohne neue MAPEM gilt sofort die Auswahl der neuen Rolle
    tracker.setRole(RoadUserRole::car);
    EXPECT_EQ(tracker.role(), RoadUserRole::car);
    EXPECT_EQ(tracker.evaluate(egoAt({ 3.0, -50.0 }, 0.0), now)->signalReports[0].phase, SignalPhase::red);
}

TEST(TrafficLightRole, RoleKeys)
{
    EXPECT_EQ(roadUserRoleKey(RoadUserRole::pedestrian), "pedestrian");
    EXPECT_EQ(roadUserRoleFromKey("car"), RoadUserRole::car);
    EXPECT_FALSE(roadUserRoleFromKey("tank").has_value());
    EXPECT_EQ(toRoadUserRole(0), RoadUserRole::cyclist);
    EXPECT_FALSE(toRoadUserRole(3).has_value());
    EXPECT_FALSE(toRoadUserRole(-1).has_value());
}

namespace
{

/**
 * Zufahrt von Süden (Haltlinie 0 | -10) mit Linksabbiegen nach Westen (Ausfahrt 30) und Geradeaus (Ausfahrt 31).
 * Über den westlichen Arm führt eine Furt (Gruppen 21/22), über den nördlichen keine.
 */
MapObservation mapWithTurnAcrossCrosswalk()
{
    MapLane lane = northboundLane(1, 0.0, true, 5, Maneuver::left);
    lane.connections = {
        LaneConnection { 5, maneuverBit(Maneuver::left), 30 },
        LaneConnection { 6, maneuverBit(Maneuver::straight), 31 },
    };
    MapObservation map = mapWith(1, crossing, { lane });
    IntersectionGeometry& geometry = map.intersections[0];
    geometry.egressLanes = {
        EgressLane { 30, { -12.0, 3.0 }, 270.0 },
        EgressLane { 31, { 0.0, 12.0 }, 0.0 },
    };
    MapLane south;
    south.laneId = 50;
    south.nodes = { { -8.0, -6.0 }, { -8.0, -7.0 } };
    south.connections = { LaneConnection { 21, 0, 51 } };
    MapLane north;
    north.laneId = 51;
    north.nodes = { { -8.0, 10.0 }, { -8.0, 11.0 } };
    north.connections = { LaneConnection { 22, 0, 50 } };
    geometry.crosswalkLanes = { south, north };
    return map;
}

std::optional<TrafficLightReport> turnReport(SignalPhase leftPhase, SignalPhase pedestrianPhase)
{
    const TimePoint now {};
    TrafficLightTracker tracker;
    tracker.updateMap(mapWithTurnAcrossCrosswalk(), now);
    tracker.updateSpat(spatWith(1, { { 5, leftPhase }, { 6, SignalPhase::green }, { 21, pedestrianPhase }, { 22, SignalPhase::red } }), now);
    return tracker.evaluate(egoAt({ 0.0, -50.0 }, 0.0), now);
}

} // namespace

TEST(TrafficLightPedestrians, TurnAcrossGreenCrosswalkIsFlagged)
{
    const auto report = turnReport(SignalPhase::greenPermissive, SignalPhase::green);
    ASSERT_TRUE(report.has_value());
    ASSERT_EQ(report->signalReports.size(), 2u);
    // Links kreuzt die Furt, geradeaus nicht
    EXPECT_EQ(report->signalReports[0].maneuver, Maneuver::left);
    EXPECT_TRUE(report->signalReports[0].pedestriansCrossing);
    EXPECT_EQ(report->signalReports[1].maneuver, Maneuver::straight);
    EXPECT_FALSE(report->signalReports[1].pedestriansCrossing);
}

TEST(TrafficLightPedestrians, EitherWalkingDirectionCounts)
{
    const TimePoint now {};
    TrafficLightTracker tracker;
    tracker.updateMap(mapWithTurnAcrossCrosswalk(), now);
    // Nur die Gegenrichtung der Furt (Gruppe 22) zeigt Grün
    tracker.updateSpat(spatWith(1, { { 5, SignalPhase::green }, { 6, SignalPhase::green }, { 21, SignalPhase::red }, { 22, SignalPhase::greenPermissive } }), now);
    EXPECT_TRUE(tracker.evaluate(egoAt({ 0.0, -50.0 }, 0.0), now)->signalReports[0].pedestriansCrossing);
}

TEST(TrafficLightPedestrians, NoFlagWhenPedestriansHaveRedOrStateIsUnknown)
{
    EXPECT_FALSE(turnReport(SignalPhase::green, SignalPhase::red)->signalReports[0].pedestriansCrossing);
    // Anforderungsampel ohne Zustand: kein Hinweis – das heißt nicht, dass niemand quert
    EXPECT_FALSE(turnReport(SignalPhase::green, SignalPhase::unavailable)->signalReports[0].pedestriansCrossing);
    EXPECT_FALSE(turnReport(SignalPhase::green, SignalPhase::dark)->signalReports[0].pedestriansCrossing);
}

TEST(TrafficLightPedestrians, NoFlagWhileOwnSignalIsRed)
{
    EXPECT_FALSE(turnReport(SignalPhase::red, SignalPhase::green)->signalReports[0].pedestriansCrossing);
    EXPECT_FALSE(turnReport(SignalPhase::redAmber, SignalPhase::green)->signalReports[0].pedestriansCrossing);
    // Gelb und unbekannt: man könnte noch fahren
    EXPECT_TRUE(turnReport(SignalPhase::amber, SignalPhase::green)->signalReports[0].pedestriansCrossing);
    EXPECT_TRUE(turnReport(SignalPhase::unavailable, SignalPhase::green)->signalReports[0].pedestriansCrossing);
}

TEST(TrafficLightPedestrians, CrosswalkBehindTheCornerIsFoundAlongTheExit)
{
    // Rechtsabbiegen nach Osten: Die Ausfahrt beginnt erst hinter der Furt, der direkte Weg schneidet die Ecke ab
    MapLane lane = northboundLane(1, 0.0, true, 5, Maneuver::right);
    lane.connections = { LaneConnection { 5, maneuverBit(Maneuver::right), 30 } };
    MapObservation map = mapWith(1, crossing, { lane });
    IntersectionGeometry& geometry = map.intersections[0];
    geometry.egressLanes = { EgressLane { 30, { 20.0, 2.0 }, 90.0 } };
    MapLane south;
    south.laneId = 50;
    south.nodes = { { 12.0, -3.0 } };
    south.connections = { LaneConnection { 21, 0, 51 } };
    MapLane north;
    north.laneId = 51;
    north.nodes = { { 12.0, 8.0 } };
    north.connections = { LaneConnection { 21, 0, 50 } };
    geometry.crosswalkLanes = { south, north };

    const TimePoint now {};
    TrafficLightTracker tracker;
    tracker.updateMap(map, now);
    tracker.updateSpat(spatWith(1, { { 5, SignalPhase::greenPermissive }, { 21, SignalPhase::green } }), now);
    EXPECT_TRUE(tracker.evaluate(egoAt({ 0.0, -50.0 }, 0.0), now)->signalReports[0].pedestriansCrossing);
}

TEST(TrafficLightLayers, MergesPartsOfOneIntersection)
{
    const TimePoint now {};
    // Teil 21: Zufahrt von Süden. Teil 22: Zufahrt von Westen und die Furt, mit eigenem Referenzpunkt 20 m weiter östlich.
    MapObservation first = mapWith(1, crossing, { northboundLane(1, 0.0, true, 5, Maneuver::straight) });
    first.intersections[0].layerId = 21;

    MapLane eastbound;
    eastbound.laneId = 2;
    eastbound.approachId = 2;
    eastbound.cyclistAllowed = true;
    eastbound.nodes = { { -30.0, 0.0 }, { -50.0, 0.0 } };
    eastbound.connections = { LaneConnection { 6, maneuverBit(Maneuver::straight) } };
    MapObservation second = mapWith(1, LocalProjection(crossing).unproject({ 20.0, 0.0 }), { eastbound });
    second.intersections[0].layerId = 22;
    second.intersections[0].crosswalkLanes = crosswalkPair();

    TrafficLightTracker tracker;
    tracker.updateMap(first, now);
    tracker.updateMap(second, now);
    // Wiederholungen ändern nichts
    tracker.updateMap(first, now + 1s);
    tracker.updateSpat(spatWith(1, { { 5, SignalPhase::red }, { 6, SignalPhase::green }, { 21, SignalPhase::green }, { 22, SignalPhase::green } }), now + 1s);
    EXPECT_EQ(tracker.knownIntersectionCount(), 1u);

    const auto fromSouth = tracker.evaluate(egoAt({ 0.0, -50.0 }, 0.0), now + 1s);
    ASSERT_TRUE(fromSouth.has_value());
    EXPECT_EQ(fromSouth->signalReports[0].phase, SignalPhase::red);

    // Haltlinie des zweiten Teils: 30 m westlich seines Referenzpunkts, also 10 m westlich des ersten
    const auto fromWest = tracker.evaluate(egoAt({ -40.0, 0.0 }, 90.0), now + 1s);
    ASSERT_TRUE(fromWest.has_value());
    EXPECT_EQ(fromWest->signalReports[0].phase, SignalPhase::green);
    EXPECT_NEAR(fromWest->distanceMeters, 30.0, 0.5);
}

TEST(TrafficLightLayers, SecondPartArrivingFirstStillGivesFullPicture)
{
    const TimePoint now {};
    MapObservation first = mapWith(1, crossing, { northboundLane(1, 0.0, true, 5, Maneuver::straight) });
    first.intersections[0].layerId = 21;
    MapObservation second = mapWith(1, crossing, {});
    second.intersections[0].layerId = 22;
    second.intersections[0].crosswalkLanes = crosswalkPair();

    TrafficLightTracker tracker;
    tracker.updateMap(second, now);
    tracker.updateMap(first, now);
    tracker.updateSpat(spatWith(1, { { 5, SignalPhase::red } }), now);
    EXPECT_TRUE(tracker.evaluate(egoAt({ 0.0, -50.0 }, 0.0), now).has_value());
}

TEST(TrafficLightLayers, DropsPartsThatAreNoLongerSent)
{
    const TimePoint start {};
    MapObservation first = mapWith(1, crossing, { northboundLane(1, 0.0, true, 5, Maneuver::straight) });
    first.intersections[0].layerId = 21;
    MapObservation second = mapWith(1, crossing, {});
    second.intersections[0].layerId = 22;

    TrafficLightTracker tracker;
    tracker.updateMap(first, start);
    tracker.updateMap(second, start);
    // Nur noch Teil 22 kommt: Teil 21 verfällt, die Zufahrt verschwindet
    tracker.updateMap(second, start + 90s);
    tracker.updateSpat(spatWith(1, { { 5, SignalPhase::red } }), start + 90s);
    EXPECT_FALSE(tracker.evaluate(egoAt({ 0.0, -50.0 }, 0.0), start + 90s).has_value());
}

TEST(TrafficLightTracker, DerivesManeuverFromExitWhenMapGivesNone)
{
    const TimePoint now {};
    MapLane lane = northboundLane(1, 0.0, true, 5, Maneuver::straight);
    lane.connections = {
        LaneConnection { 5, 0, 30 },
        LaneConnection { 6, 0, 31 },
        LaneConnection { 7, 0, 32 },
        // Ausfahrt nicht in der MAPEM: gilt als geradeaus
        LaneConnection { 6, 0, 99 },
    };
    MapObservation map = mapWith(1, crossing, { lane });
    map.intersections[0].egressLanes = {
        EgressLane { 30, { -12.0, 3.0 }, 270.0 },
        EgressLane { 31, { 0.0, 12.0 }, 10.0 },
        EgressLane { 32, { 12.0, -3.0 }, 80.0 },
    };

    TrafficLightTracker tracker;
    tracker.updateMap(map, now);
    tracker.updateSpat(spatWith(1, { { 5, SignalPhase::red }, { 6, SignalPhase::green }, { 7, SignalPhase::amber } }), now);
    const auto report = tracker.evaluate(egoAt({ 0.0, -50.0 }, 0.0), now);
    ASSERT_TRUE(report.has_value());
    ASSERT_EQ(report->signalReports.size(), 3u);
    EXPECT_EQ(report->signalReports[0].maneuver, Maneuver::left);
    EXPECT_EQ(report->signalReports[0].phase, SignalPhase::red);
    EXPECT_EQ(report->signalReports[1].maneuver, Maneuver::straight);
    EXPECT_EQ(report->signalReports[1].phase, SignalPhase::green);
    EXPECT_EQ(report->signalReports[2].maneuver, Maneuver::right);
    EXPECT_EQ(report->signalReports[2].phase, SignalPhase::amber);
}

TEST(TrafficLightTracker, RemainingTimeFollowsStationClockThatTicksOncePerSecond)
{
    const TimePoint start {};
    TrafficLightTracker tracker;
    tracker.updateMap(mapWith(1, crossing, { northboundLane(1, 0.0, true, 5, Maneuver::straight) }), start);
    const auto remainingAt = [&tracker](TimePoint now) {
        return tracker.evaluate(egoAt({ 0.0, -50.0 }, 0.0), now)->signalReports[0].remaining->seconds;
    };
    const auto spat = [](std::int64_t stationTimeMs, double remaining) {
        SpatObservation observation = spatWith(1, { { 5, SignalPhase::red, RemainingTime { remaining, true } } });
        observation.intersections[0].stationTimeMs = stationTimeMs;
        return observation;
    };

    // Zehn Nachrichten pro Sekunde mit demselben Zeitstempel und derselben Restzeit
    tracker.updateSpat(spat(4425, 8.5), start);
    tracker.updateSpat(spat(4425, 8.5), start + 900ms);
    EXPECT_NEAR(remainingAt(start + 900ms), 7.6, 1e-9);
    // Der Zeitstempel springt weiter: ab hier zählt die neue Nachricht
    tracker.updateSpat(spat(5425, 7.5), start + 1000ms);
    EXPECT_NEAR(remainingAt(start + 1100ms), 7.4, 1e-9);

    // Steht die Uhr der Anlage, läuft nichts gegen null: es gilt wieder das Alter der letzten SPATEM
    tracker.updateSpat(spat(5425, 7.5), start + 6000ms);
    EXPECT_NEAR(remainingAt(start + 6000ms), 7.5, 1e-9);
}

TEST(TrafficLightTracker, SplitsApproachWhoseLanesComeFromDifferentDirections)
{
    const TimePoint now {};
    // Beobachtet: eine Zufahrts-ID für zwei Fahrstreifengruppen mit eigenen Signalen, 40° auseinander
    MapLane fromSouth = northboundLane(1, 0.0, false, 5, Maneuver::straight);
    MapLane fromSouthWest = northboundLane(2, -10.0, false, 6, Maneuver::straight);
    fromSouthWest.nodes = { { -10.0, -10.0 }, { -22.9, -25.3 } };

    TrafficLightTracker tracker;
    tracker.updateMap(mapWith(1, crossing, { fromSouth, fromSouthWest }), now);
    tracker.updateSpat(spatWith(1, { { 5, SignalPhase::green }, { 6, SignalPhase::red } }), now);

    const auto south = tracker.evaluate(egoAt({ 0.0, -40.0 }, 0.0), now);
    ASSERT_TRUE(south.has_value());
    ASSERT_EQ(south->signalReports.size(), 1u);
    EXPECT_EQ(south->signalReports[0].phase, SignalPhase::green);

    const auto southWest = tracker.evaluate(egoAt({ -29.3, -33.0 }, 40.0), now);
    ASSERT_TRUE(southWest.has_value());
    EXPECT_EQ(southWest->signalReports[0].phase, SignalPhase::red);

    // Zwischen beiden Zufahrten: es gilt die, deren Richtung besser zum Kurs passt – nicht die mit der näheren Haltlinie
    const auto headingNorth = tracker.evaluate(egoAt({ -12.0, -40.0 }, 15.0), now);
    ASSERT_TRUE(headingNorth.has_value());
    EXPECT_EQ(headingNorth->signalReports[0].phase, SignalPhase::green);
    const auto headingNorthEast = tracker.evaluate(egoAt({ -12.0, -40.0 }, 25.0), now);
    ASSERT_TRUE(headingNorthEast.has_value());
    EXPECT_EQ(headingNorthEast->signalReports[0].phase, SignalPhase::red);
}

namespace
{

/**
 * Zufahrts-Fahrstreifen von Westen: Haltlinie 10 m westlich des Referenzpunkts, Fahrt nach Osten
 */
MapLane eastboundLane(int laneId, int signalGroup)
{
    MapLane lane;
    lane.laneId = laneId;
    lane.approachId = 2;
    lane.motorAllowed = true;
    lane.nodes = { { -10.0, -3.0 }, { -30.0, -3.0 } };
    lane.connections = { LaneConnection { signalGroup, maneuverBit(Maneuver::straight) } };
    return lane;
}

/**
 * Kreuzung mit Rad-Zufahrt von Süden (Gruppe 5), Kfz-Zufahrt von Westen (Gruppe 6) und einer Furt (21/22)
 */
TrafficLightTracker junctionTracker(TimePoint now)
{
    TrafficLightTracker tracker;
    tracker.updateMap(mapWithCrosswalk({ northboundLane(1, 0.0, true, 5, Maneuver::straight), eastboundLane(2, 6) }), now);
    tracker.updateSpat(spatWith(1, { { 5, SignalPhase::green }, { 6, SignalPhase::red }, { 21, SignalPhase::red }, { 22, SignalPhase::red } }), now);
    return tracker;
}

} // namespace

TEST(TrafficLightJunction, ListsAllApproachesAndCrosswalksWithoutHeading)
{
    const TimePoint now {};
    const auto tracker = junctionTracker(now);
    const auto junction = tracker.evaluateJunction(egoAt({ 30.0, 40.0 }, std::nullopt), now);
    ASSERT_TRUE(junction.has_value());
    EXPECT_EQ(junction->stationId, 1u);
    EXPECT_EQ(junction->intersectionId, 100u);
    EXPECT_NEAR(junction->distanceMeters, 50.0, 0.5);
    EXPECT_NEAR(junction->referencePoint.latitudeDeg, crossing.latitudeDeg, 1e-9);

    ASSERT_EQ(junction->elements.size(), 3u);
    const JunctionElement& fromSouth = junction->elements[0];
    EXPECT_EQ(fromSouth.kind, JunctionElementKind::cycle);
    ASSERT_EQ(fromSouth.points.size(), 2u);
    // Der erste Punkt liegt an der Haltlinie
    EXPECT_DOUBLE_EQ(fromSouth.points[0].north, -10.0);
    ASSERT_EQ(fromSouth.signalStates.size(), 1u);
    EXPECT_EQ(fromSouth.signalStates[0].phase, SignalPhase::green);

    const JunctionElement& fromWest = junction->elements[1];
    EXPECT_EQ(fromWest.kind, JunctionElementKind::motor);
    EXPECT_EQ(fromWest.signalStates[0].phase, SignalPhase::red);

    // Beide Gehrichtungen der Furt ergeben ein Element von Bordstein zu Bordstein
    const JunctionElement& crosswalk = junction->elements[2];
    EXPECT_EQ(crosswalk.kind, JunctionElementKind::crosswalk);
    ASSERT_EQ(crosswalk.points.size(), 2u);
    EXPECT_DOUBLE_EQ(crosswalk.points[0].east, -8.0);
    EXPECT_DOUBLE_EQ(crosswalk.points[1].east, 8.0);
    ASSERT_EQ(crosswalk.signalStates.size(), 1u);
    EXPECT_EQ(crosswalk.signalStates[0].phase, SignalPhase::red);
}

TEST(TrafficLightJunction, DoesNotDependOnRole)
{
    const TimePoint now {};
    auto tracker = junctionTracker(now);
    const EgoState ego = egoAt({ 0.0, -40.0 }, 0.0);
    tracker.setRole(RoadUserRole::car);
    const auto asCar = tracker.evaluateJunction(ego, now);
    tracker.setRole(RoadUserRole::pedestrian);
    const auto asPedestrian = tracker.evaluateJunction(ego, now);
    ASSERT_TRUE(asCar.has_value());
    ASSERT_TRUE(asPedestrian.has_value());
    EXPECT_EQ(asCar->elements.size(), 3u);
    EXPECT_EQ(asPedestrian->elements.size(), 3u);
    EXPECT_EQ(asCar->geometryVersion, asPedestrian->geometryVersion);
}

TEST(TrafficLightJunction, MarksOwnApproachOrCrosswalk)
{
    const TimePoint now {};
    auto tracker = junctionTracker(now);

    const EgoState cyclist = egoAt({ 0.0, -40.0 }, 0.0);
    const auto cyclistJunction = tracker.evaluateJunction(cyclist, now, tracker.evaluate(cyclist, now));
    ASSERT_TRUE(cyclistJunction.has_value());
    EXPECT_TRUE(cyclistJunction->elements[0].own);
    EXPECT_FALSE(cyclistJunction->elements[1].own);
    EXPECT_FALSE(cyclistJunction->elements[2].own);

    // Ohne das Ergebnis von evaluate() ist nichts markiert
    EXPECT_FALSE(tracker.evaluateJunction(cyclist, now)->elements[0].own);

    tracker.setRole(RoadUserRole::pedestrian);
    const EgoState pedestrian = pedestrianAt({ -10.0, 1.0 }, std::nullopt, 0.0);
    const auto pedestrianJunction = tracker.evaluateJunction(pedestrian, now, tracker.evaluate(pedestrian, now));
    ASSERT_TRUE(pedestrianJunction.has_value());
    EXPECT_FALSE(pedestrianJunction->elements[0].own);
    EXPECT_TRUE(pedestrianJunction->elements[2].own);
}

TEST(TrafficLightJunction, NeedsFixRangeAndFreshSignals)
{
    const TimePoint now {};
    const auto tracker = junctionTracker(now);

    EgoState noFix = egoAt({ 0.0, -40.0 }, 0.0);
    noFix.hasFix = false;
    EXPECT_FALSE(tracker.evaluateJunction(noFix, now).has_value());

    EXPECT_TRUE(tracker.evaluateJunction(egoAt({ 0.0, -149.0 }, 0.0), now).has_value());
    EXPECT_FALSE(tracker.evaluateJunction(egoAt({ 0.0, -151.0 }, 0.0), now).has_value());

    // Ein veralteter Zustand wäre gefährlicher als keiner
    EXPECT_FALSE(tracker.evaluateJunction(egoAt({ 0.0, -40.0 }, 0.0), now + 3s).has_value());
}

TEST(TrafficLightJunction, PicksNearestIntersection)
{
    const TimePoint now {};
    auto tracker = junctionTracker(now);
    const GeoPosition northern = LocalProjection(crossing).unproject({ 0.0, 120.0 });
    tracker.updateMap(mapWith(2, northern, { northboundLane(1, 0.0, true, 5, Maneuver::straight) }), now);
    tracker.updateSpat(spatWith(2, { { 5, SignalPhase::amber } }), now);

    EXPECT_EQ(tracker.evaluateJunction(egoAt({ 0.0, 40.0 }, 0.0), now)->stationId, 1u);
    const auto near = tracker.evaluateJunction(egoAt({ 0.0, 80.0 }, 0.0), now);
    ASSERT_TRUE(near.has_value());
    EXPECT_EQ(near->stationId, 2u);
    EXPECT_EQ(near->elements[0].signalStates[0].phase, SignalPhase::amber);
}

TEST(TrafficLightJunction, OneSignalPerManeuverOnALane)
{
    const TimePoint now {};
    MapLane lane = northboundLane(1, 0.0, true, 5, Maneuver::straight);
    lane.connections.push_back(LaneConnection { 7, maneuverBit(Maneuver::left) });
    // Zwei Gruppen für dieselbe Fahrtrichtung: die einschränkendste gilt
    lane.connections.push_back(LaneConnection { 8, maneuverBit(Maneuver::straight) });

    TrafficLightTracker tracker;
    tracker.updateMap(mapWith(1, crossing, { lane }), now);
    // Gruppe 8 fehlt in der SPATEM und zählt als unbekannt
    tracker.updateSpat(spatWith(1, { { 5, SignalPhase::green }, { 7, SignalPhase::red } }), now);

    const auto junction = tracker.evaluateJunction(egoAt({ 0.0, -40.0 }, 0.0), now);
    ASSERT_TRUE(junction.has_value());
    ASSERT_EQ(junction->elements.size(), 1u);
    const auto& signalStates = junction->elements[0].signalStates;
    ASSERT_EQ(signalStates.size(), 2u);
    EXPECT_EQ(signalStates[0].maneuver, Maneuver::left);
    EXPECT_EQ(signalStates[0].phase, SignalPhase::red);
    EXPECT_EQ(signalStates[1].maneuver, Maneuver::straight);
    EXPECT_EQ(signalStates[1].phase, SignalPhase::unavailable);
}

TEST(TrafficLightJunction, ClassifiesLanesByUsage)
{
    const TimePoint now {};
    MapLane bikeLane = northboundLane(1, 0.0, true, 5, Maneuver::straight);
    bikeLane.isBikeLane = true;
    MapLane shared = northboundLane(2, 3.0, true, 5, Maneuver::straight);
    shared.motorAllowed = true;
    MapLane busOnly = northboundLane(3, 6.0, false, 5, Maneuver::straight);

    TrafficLightTracker tracker;
    tracker.updateMap(mapWith(1, crossing, { bikeLane, shared, busOnly }), now);
    tracker.updateSpat(spatWith(1, { { 5, SignalPhase::green } }), now);
    const auto junction = tracker.evaluateJunction(egoAt({ 0.0, -40.0 }, 0.0), now);
    ASSERT_TRUE(junction.has_value());
    ASSERT_EQ(junction->elements.size(), 3u);
    EXPECT_EQ(junction->elements[0].kind, JunctionElementKind::cycle);
    EXPECT_EQ(junction->elements[1].kind, JunctionElementKind::motor);
    EXPECT_EQ(junction->elements[2].kind, JunctionElementKind::other);

    // Beobachtet: eine Anlage, deren MAPEM zur Nutzung gar nichts sagt – dann ist alles allgemeiner Verkehr
    TrafficLightTracker silent;
    silent.updateMap(mapWith(1, crossing, { northboundLane(1, 0.0, false, 5, Maneuver::straight) }), now);
    silent.updateSpat(spatWith(1, { { 5, SignalPhase::green } }), now);
    EXPECT_EQ(silent.evaluateJunction(egoAt({ 0.0, -40.0 }, 0.0), now)->elements[0].kind, JunctionElementKind::motor);
}

TEST(TrafficLightJunction, GeometryVersionChangesOnlyWithGeometry)
{
    const TimePoint now {};
    auto tracker = junctionTracker(now);
    const EgoState ego = egoAt({ 0.0, -40.0 }, 0.0);
    const std::uint32_t initial = tracker.evaluateJunction(ego, now)->geometryVersion;

    // Dieselbe MAPEM noch einmal und ein Phasenwechsel: Geometrie unverändert
    tracker.updateMap(mapWithCrosswalk({ northboundLane(1, 0.0, true, 5, Maneuver::straight), eastboundLane(2, 6) }), now);
    tracker.updateSpat(spatWith(1, { { 5, SignalPhase::red }, { 6, SignalPhase::green } }), now);
    const auto unchanged = tracker.evaluateJunction(ego, now);
    EXPECT_EQ(unchanged->geometryVersion, initial);
    EXPECT_EQ(unchanged->elements[0].signalStates[0].phase, SignalPhase::red);

    MapObservation revised = mapWithCrosswalk({ northboundLane(1, 0.0, true, 5, Maneuver::straight) });
    revised.intersections[0].revision = 2;
    tracker.updateMap(revised, now);
    const auto changed = tracker.evaluateJunction(ego, now);
    EXPECT_NE(changed->geometryVersion, initial);
    EXPECT_EQ(changed->elements.size(), 2u);
}

TEST(TrafficLightJunction, LimitsElementsAndPoints)
{
    const TimePoint now {};
    TrafficLightParameters parameters;
    parameters.maxJunctionElements = 3;
    parameters.maxJunctionPoints = 2;

    std::vector<MapLane> lanes;
    for (int iFor1 = 0; iFor1 < 5; ++iFor1) {
        MapLane lane = northboundLane(iFor1 + 1, 3.0 * iFor1, true, 5, Maneuver::straight);
        lane.nodes.push_back({ 3.0 * iFor1, -60.0 });
        lanes.push_back(lane);
    }
    TrafficLightTracker tracker(parameters);
    tracker.updateMap(mapWithCrosswalk(lanes), now);
    tracker.updateSpat(spatWith(1, { { 5, SignalPhase::green } }), now);

    const auto junction = tracker.evaluateJunction(egoAt({ 0.0, -40.0 }, 0.0), now);
    ASSERT_TRUE(junction.has_value());
    EXPECT_EQ(junction->elements.size(), 3u);
    // Von langen Fahrstreifen bleibt das Stück an der Haltlinie
    ASSERT_EQ(junction->elements[0].points.size(), 2u);
    EXPECT_DOUBLE_EQ(junction->elements[0].points[0].north, -10.0);
}

TEST(TrafficLightJunction, ElementKindKeys)
{
    EXPECT_EQ(junctionElementKindKey(JunctionElementKind::motor), "motor");
    EXPECT_EQ(junctionElementKindKey(JunctionElementKind::cycle), "cycle");
    EXPECT_EQ(junctionElementKindKey(JunctionElementKind::other), "other");
    EXPECT_EQ(junctionElementKindKey(JunctionElementKind::crosswalk), "crosswalk");
}

TEST(TrafficLightTracker, DiagnosisPassesWhereLightIsShown)
{
    const TimePoint now {};
    auto tracker = simpleTracker(now);
    const EgoState ego = egoAt({ 2.0, -110.0 }, 0.0);
    ASSERT_TRUE(tracker.evaluate(ego, now).has_value());

    const auto diagnoses = tracker.diagnose(ego, now);
    ASSERT_EQ(diagnoses.size(), 1u);
    const IntersectionDiagnosis& diagnosis = diagnoses[0];
    EXPECT_EQ(diagnosis.failed, ApproachCheck::passed);
    EXPECT_EQ(diagnosis.stationId, 1u);
    EXPECT_EQ(diagnosis.intersectionId, 100u);
    EXPECT_TRUE(diagnosis.hasGeometry);
    EXPECT_NEAR(*diagnosis.referenceDistanceMeters, 110.0, 0.5);
    EXPECT_NEAR(*diagnosis.alongMeters, 100.0, 0.5);
    EXPECT_NEAR(std::abs(*diagnosis.acrossMeters), 2.0, 0.1);
    EXPECT_NEAR(*diagnosis.headingDifferenceDeg, 0.0, 1e-9);
    EXPECT_EQ(diagnosis.approachLaneIds, std::vector<int> { 1 });
}

TEST(TrafficLightTracker, DiagnosisNamesFirstFailedCheck)
{
    const TimePoint now {};
    auto tracker = simpleTracker(now);

    EgoState noFix = egoAt({ 0.0, -50.0 }, 0.0);
    noFix.hasFix = false;
    EXPECT_EQ(tracker.diagnose(noFix, now)[0].failed, ApproachCheck::noFix);
    EXPECT_EQ(tracker.diagnose(egoAt({ 0.0, -50.0 }, 90.0), now)[0].failed, ApproachCheck::heading);
    EXPECT_EQ(tracker.diagnose(egoAt({ 0.0, -400.0 }, 0.0), now)[0].failed, ApproachCheck::distance);
    EXPECT_EQ(tracker.diagnose(egoAt({ 80.0, -60.0 }, 0.0), now)[0].failed, ApproachCheck::lateral);

    // Ohne Kurs: Grund ist der fehlende Kurs, die Abstände gibt es trotzdem
    const auto noHeading = tracker.diagnose(egoAt({ 0.0, -50.0 }, std::nullopt), now)[0];
    EXPECT_EQ(noHeading.failed, ApproachCheck::noHeading);
    EXPECT_FALSE(noHeading.headingDifferenceDeg.has_value());
    EXPECT_NEAR(*noHeading.alongMeters, 40.0, 0.5);
}

TEST(TrafficLightTracker, DiagnosisReportsStaleOrMissingMessages)
{
    const TimePoint start {};
    auto tracker = simpleTracker(start);
    const TimePoint later = start + 3s;
    const auto stale = tracker.diagnose(egoAt({ 0.0, -50.0 }, 0.0), later)[0];
    EXPECT_EQ(stale.failed, ApproachCheck::staleSignals);
    EXPECT_NEAR(*stale.signalAgeSeconds, 3.0, 1e-9);

    TrafficLightTracker spatOnly;
    spatOnly.updateSpat(spatWith(1, { { 5, SignalPhase::green } }), start);
    const auto withoutMap = spatOnly.diagnose(egoAt({ 0.0, -50.0 }, 0.0), start)[0];
    EXPECT_EQ(withoutMap.failed, ApproachCheck::noGeometry);
    EXPECT_FALSE(withoutMap.referenceDistanceMeters.has_value());
}

TEST(TrafficLightTracker, DiagnosisMatchesEvaluateAtBoundaries)
{
    const TimePoint now {};
    auto tracker = simpleTracker(now);
    // Entlang der Zufahrt und quer dazu abtasten: Diagnose und Anzeige müssen sich immer einig sein
    for (double north = -300.0; north <= 20.0; north += 7.5) {
        for (double east = -90.0; east <= 90.0; east += 6.0) {
            for (const double heading : { 0.0, 44.0, 46.0, 180.0 }) {
                const EgoState ego = egoAt({ east, north }, heading);
                const bool shown = tracker.evaluate(ego, now).has_value();
                const bool passed = tracker.diagnose(ego, now)[0].failed == ApproachCheck::passed;
                EXPECT_EQ(shown, passed) << "east=" << east << " north=" << north << " heading=" << heading;
            }
        }
    }
}

TEST(TrafficLightTracker, SkipsApproachOnAnotherLevel)
{
    const TimePoint now = SteadyClock::now();
    TrafficLightTracker tracker = simpleTracker(now);
    const EgoState ego = egoAt({ 2.0, -110.0 }, 0.0);
    ASSERT_TRUE(tracker.evaluate(ego, now).has_value());

    // Dieselbe Lage, aber die Kreuzung liegt auf einer Brücke darüber
    FixedRoadLevel otherLevel(ego.position, 1);
    tracker.setRoadLevelCheck(&otherLevel);
    EXPECT_FALSE(tracker.evaluate(ego, now).has_value());
    EXPECT_GT(otherLevel.calls, 0);
    // Gefragt wird nach der Haltlinie, nicht nach dem Referenzpunkt: sie liegt auf der Fahrbahn
    EXPECT_NEAR(LocalProjection(crossing).project(otherLevel.lastObject).north, -10.0, 0.5);
}

TEST(TrafficLightTracker, KeepsApproachOnTheSameLevel)
{
    const TimePoint now = SteadyClock::now();
    TrafficLightTracker tracker = simpleTracker(now);
    FixedRoadLevel sameLevel(egoAt({ 2.0, -110.0 }, 0.0).position, 0);
    tracker.setRoadLevelCheck(&sameLevel);
    EXPECT_TRUE(tracker.evaluate(egoAt({ 2.0, -110.0 }, 0.0), now).has_value());
    EXPECT_GT(sameLevel.calls, 0);
}

TEST(TrafficLightTracker, AsksTheMapOnlyForApproachesThatOtherwiseFit)
{
    const TimePoint now = SteadyClock::now();
    TrafficLightTracker tracker = simpleTracker(now);
    FixedRoadLevel otherLevel(egoAt({ 0.0, -50.0 }, 180.0).position, 1);
    tracker.setRoadLevelCheck(&otherLevel);
    // Kurs passt nicht – die Karte muss dafür nicht befragt werden
    EXPECT_FALSE(tracker.evaluate(egoAt({ 0.0, -50.0 }, 180.0), now).has_value());
    EXPECT_EQ(otherLevel.calls, 0);
}

TEST(TrafficLightTracker, HidesJunctionViewOnAnotherLevel)
{
    const TimePoint now = SteadyClock::now();
    TrafficLightTracker tracker = simpleTracker(now);
    const EgoState ego = egoAt({ 2.0, -40.0 }, 0.0);
    ASSERT_TRUE(tracker.evaluateJunction(ego, now).has_value());

    FixedRoadLevel otherLevel(ego.position, 1);
    tracker.setRoadLevelCheck(&otherLevel);
    EXPECT_FALSE(tracker.evaluateJunction(ego, now).has_value());
}

/**
 * Karte, die nur einen bestimmten Punkt auf eine andere Ebene legt – für die Rampe, die ebenerdig
 * beginnt, während das Kreuzungszentrum oben liegt
 */
class LevelAtPoint : public RoadLevelCheck
{
public:
    LevelAtPoint(GeoPosition raised, int level) : raised_(raised), level_(level) {}

    std::optional<int> levelAt(const GeoPosition& position, double) override
    {
        return distance(LocalProjection(raised_).project(position), LocalPoint {}) < 3.0 ? level_ : 0;
    }

    std::optional<int> signalLevelNear(const GeoPosition&, double) override { return std::nullopt; }

private:
    GeoPosition raised_;
    int level_;
};

TEST(TrafficLightTracker, HidesJunctionViewWhenOnlyTheCentreIsRaised)
{
    const TimePoint now = SteadyClock::now();
    TrafficLightTracker tracker = simpleTracker(now);
    const EgoState ego = egoAt({ 2.0, -40.0 }, 0.0);
    // Nur das Kreuzungszentrum liegt oben; die Haltlinie der Zufahrt ist ebenerdig wie eine Rampe
    LevelAtPoint raisedCentre(crossing, 1);
    tracker.setRoadLevelCheck(&raisedCentre);
    EXPECT_FALSE(tracker.evaluateJunction(ego, now).has_value());
    // Die Ampel dieser Zufahrt bleibt: Auf der Rampe steht man wirklich davor
    EXPECT_TRUE(tracker.evaluate(egoAt({ 2.0, -110.0 }, 0.0), now).has_value());
}

/**
 * Karte mit eingetragenen Ampeln: Der eigene Weg liegt unten, die Ampeln der Kreuzung oben – und die
 * Zuordnung des Referenzpunkts zu einem Weg sagt etwas anderes (so wie an einer Brücke mit Rampen)
 */
class MapWithSignals : public RoadLevelCheck
{
public:
    MapWithSignals(GeoPosition own, int signalLevel, int lineLevel) :
        own_(own), signalLevel_(signalLevel), lineLevel_(lineLevel)
    {
    }

    // Der eigene Weg liegt ebenerdig, jeder andere Punkt auf der Ebene, die die Linien melden
    std::optional<int> levelAt(const GeoPosition& position, double) override
    {
        return distance(LocalProjection(own_).project(position), LocalPoint {}) < 1.0 ? 0 : lineLevel_;
    }

    std::optional<int> signalLevelNear(const GeoPosition&, double radiusMeters) override
    {
        lastRadius = radiusMeters;
        return signalLevel_;
    }

    double lastRadius = 0.0;

private:
    GeoPosition own_;
    int signalLevel_;
    int lineLevel_;
};

TEST(TrafficLightTracker, PrefersMappedSignalsOverTheLineLevel)
{
    const TimePoint now = SteadyClock::now();
    TrafficLightTracker tracker = simpleTracker(now);
    const EgoState ego = egoAt({ 2.0, -110.0 }, 0.0);

    // Die Linie an der Haltlinie sagt "ebenerdig", die Ampeln dort stehen aber auf der Brücke
    MapWithSignals raisedSignals(ego.position, 1, 0);
    tracker.setRoadLevelCheck(&raisedSignals);
    EXPECT_FALSE(tracker.evaluate(ego, now).has_value());
    EXPECT_GT(raisedSignals.lastRadius, 0.0);

    // Umgekehrt: Die Ampeln stehen auf meiner Ebene, die Linienzuordnung irrt
    MapWithSignals groundSignals(ego.position, 0, 1);
    tracker.setRoadLevelCheck(&groundSignals);
    EXPECT_TRUE(tracker.evaluate(ego, now).has_value());
}

TEST(TrafficLightTracker, DiagnosisNamesTheOtherLevel)
{
    const TimePoint now = SteadyClock::now();
    TrafficLightTracker tracker = simpleTracker(now);
    const EgoState ego = egoAt({ 2.0, -110.0 }, 0.0);
    FixedRoadLevel otherLevel(ego.position, 1);
    tracker.setRoadLevelCheck(&otherLevel);
    tracker.evaluate(ego, now);

    const std::vector<IntersectionDiagnosis> diagnoses = tracker.diagnose(ego, now);
    ASSERT_EQ(diagnoses.size(), 1u);
    EXPECT_EQ(diagnoses.front().failed, ApproachCheck::differentLevel);
    EXPECT_EQ(approachCheckKey(diagnoses.front().failed), "different-level");
}
