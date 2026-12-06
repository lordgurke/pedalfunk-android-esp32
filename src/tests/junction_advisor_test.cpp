// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "junction_advisor.hpp"
#include <gtest/gtest.h>
#include <cmath>
#include <memory>

using namespace citsbike;

namespace
{

constexpr int zoom = 14;
constexpr int tileX = 8800;
constexpr int tileY = 5373;
// Mitte der Testkachel: hier steht das Rad (Ursprung der Meterangaben)
const MapPoint origin { tileX * double(roadMapExtent) + 2048.0, tileY * double(roadMapExtent) + 2048.0 };

double unitsPerMeter()
{
    return 1.0 / metersPerMapUnit(unprojectFromMap(origin, zoom).latitudeDeg, zoom);
}

/** Punkt in Metern östlich/nördlich des Ursprungs */
MapPoint at(double east, double north)
{
    return MapPoint { origin.x + east * unitsPerMeter(), origin.y - north * unitsPerMeter() };
}

GeoPosition geo(double east, double north)
{
    return unprojectFromMap(at(east, north), zoom);
}

RoadLine road(std::vector<MapPoint> points, int kind = 2, unsigned flags = 0)
{
    RoadLine line;
    line.kind = kind;
    line.flags = flags;
    line.points = std::move(points);
    return line;
}

class MemorySource : public RoadTileSource
{
public:
    explicit MemorySource(RoadTile lines) : tile_(std::make_shared<const RoadTile>(std::move(lines))) {}

    int zoom() const override { return ::zoom; }

    std::shared_ptr<const RoadTile> tile(int x, int y) override
    {
        return x == tileX && y == tileY ? tile_ : nullptr;
    }

private:
    std::shared_ptr<const RoadTile> tile_;
};

// Eigene Straße: von Süden nach Norden durch den Ursprung
RoadLine mainRoad()
{
    return road({ at(0, -100), at(0, 200) }, 1);
}

/**
 * Rad im Ursprung mit Kurs Nord; Fahrzeug an der angegebenen Stelle
 */
std::optional<JunctionKind> assess(RoadTile lines, double objectEast, double objectNorth, double objectHeading)
{
    MemorySource source(std::move(lines));
    JunctionAdvisor advisor(source);
    return advisor.assess(geo(0, 0), 0.0, geo(objectEast, objectNorth), objectHeading);
}

} // namespace

TEST(JunctionAdvisor, SideRoadEndingAtOwnRoadIsAMerge)
{
    const auto kind = assess({ mainRoad(), road({ at(-150, 60), at(0, 60) }) }, -80, 60, 90);
    ASSERT_TRUE(kind.has_value());
    EXPECT_EQ(*kind, JunctionKind::merge);
}

TEST(JunctionAdvisor, RoadContinuingAcrossIsACrossing)
{
    const auto oneWay = assess({ mainRoad(), road({ at(-150, 60), at(150, 60) }) }, -80, 60, 90);
    ASSERT_TRUE(oneWay.has_value());
    EXPECT_EQ(*oneWay, JunctionKind::crossing);

    // Dieselbe Kreuzung, in der Karte aus zwei Wegen, die sich am Knoten treffen
    const auto twoWays = assess({ mainRoad(), road({ at(-150, 60), at(0, 60) }), road({ at(0, 60), at(150, 60) }) }, -80, 60, 90);
    ASSERT_TRUE(twoWays.has_value());
    EXPECT_EQ(*twoWays, JunctionKind::crossing);
}

TEST(JunctionAdvisor, WorksWhenOwnRoadIsSplitIntoSeveralWays)
{
    const auto kind = assess({ road({ at(0, -100), at(0, 40) }, 1), road({ at(0, 40), at(0, 200) }, 1), road({ at(-150, 60), at(0, 60) }) },
                             -80, 60, 90);
    ASSERT_TRUE(kind.has_value());
    EXPECT_EQ(*kind, JunctionKind::merge);
}

TEST(JunctionAdvisor, VehicleLinesWithEitherPointOrderWork)
{
    // Seitenstraße in der Karte von der Einmündung weg gezeichnet
    const auto kind = assess({ mainRoad(), road({ at(0, 60), at(-150, 60) }) }, -80, 60, 90);
    ASSERT_TRUE(kind.has_value());
    EXPECT_EQ(*kind, JunctionKind::merge);
}

TEST(JunctionAdvisor, NotTheNextJunctionGivesNoHint)
{
    // Vor der Einmündung des Fahrzeugs (60 m) liegt bei 30 m eine andere
    EXPECT_FALSE(assess({ mainRoad(), road({ at(-150, 60), at(0, 60) }), road({ at(100, 30), at(0, 30) }) }, -80, 60, 90).has_value());
    // Eine Einmündung dahinter stört nicht
    EXPECT_TRUE(assess({ mainRoad(), road({ at(-150, 60), at(0, 60) }), road({ at(100, 90), at(0, 90) }) }, -80, 60, 90).has_value());
}

TEST(JunctionAdvisor, VehicleOnOwnRoadGivesNoHint)
{
    EXPECT_FALSE(assess({ mainRoad(), road({ at(-150, 60), at(0, 60) }) }, 0, 120, 180).has_value());
    EXPECT_FALSE(assess({ mainRoad(), road({ at(-150, 60), at(0, 60) }) }, 0, -50, 0).has_value());
}

TEST(JunctionAdvisor, ParallelRoadGivesNoHint)
{
    EXPECT_FALSE(assess({ mainRoad(), road({ at(-60, -100), at(-60, 200) }) }, -60, 50, 0).has_value());
}

TEST(JunctionAdvisor, JunctionBehindOrTooFarGivesNoHint)
{
    EXPECT_FALSE(assess({ mainRoad(), road({ at(-150, -40), at(0, -40) }) }, -80, -40, 90).has_value());
    EXPECT_FALSE(assess({ mainRoad(), road({ at(-150, 160), at(0, 160) }) }, -80, 160, 90).has_value());
}

TEST(JunctionAdvisor, VehicleDrivingAwayGivesNoHint)
{
    EXPECT_FALSE(assess({ mainRoad(), road({ at(-150, 60), at(0, 60) }) }, -80, 60, 270).has_value());
}

TEST(JunctionAdvisor, UnclearPositionsGiveNoHint)
{
    // Fahrzeug 30 m neben jeder Straße
    EXPECT_FALSE(assess({ mainRoad(), road({ at(-150, 60), at(0, 60) }) }, -80, 90, 90).has_value());
    // Fahrzeug quer zur Straße unterwegs
    EXPECT_FALSE(assess({ mainRoad(), road({ at(-150, 60), at(0, 60) }) }, -80, 60, 0).has_value());

    // Rad 40 m neben der eigenen Straße
    MemorySource source({ mainRoad(), road({ at(-150, 60), at(0, 60) }) });
    JunctionAdvisor advisor(source);
    EXPECT_FALSE(advisor.assess(geo(40, 0), 0.0, geo(-80, 60), 90.0).has_value());
}

TEST(JunctionAdvisor, CyclewaysAreNotJunctions)
{
    // Der einmündende Weg ist ein Radweg (Klasse 3): das Fahrzeug liegt damit auf keiner Straße
    EXPECT_FALSE(assess({ mainRoad(), road({ at(-150, 60), at(0, 60) }, 3) }, -80, 60, 90).has_value());
    // Ein Radweg vor der Einmündung zählt nicht als "andere Einmündung"
    EXPECT_TRUE(assess({ mainRoad(), road({ at(-150, 60), at(0, 60) }), road({ at(100, 30), at(0, 30) }, 3) }, -80, 60, 90).has_value());
}

TEST(JunctionAdvisor, PrefersCarriagewayInAllowedDirection)
{
    // Eigene Straße mit getrennten Fahrbahnen: nach Norden bei x = 0, nach Süden bei x = -8.
    // Das Rad liegt laut GNSS näher an der Gegenfahrbahn. Die Seitenstraße mündet von Osten ein.
    const RoadLine northbound = road({ at(0, -100), at(0, 200) }, 1, roadOnewayForward);
    const RoadLine southbound = road({ at(-8, 200), at(-8, -100) }, 1, roadOnewayForward);
    MemorySource source({ northbound, southbound, road({ at(150, 60), at(0, 60) }) });
    JunctionAdvisor advisor(source);
    const auto kind = advisor.assess(geo(-5, 0), 0.0, geo(80, 60), 270.0);
    ASSERT_TRUE(kind.has_value());
    EXPECT_EQ(*kind, JunctionKind::merge);
}

TEST(JunctionAdvisor, SideRoadOntoDualCarriageway)
{
    // Das Rad kommt aus der Seitenstraße von Westen. Die Hauptstraße hat getrennte Fahrbahnen:
    // nach Süden bei x = 60, nach Norden bei x = 70. Die Seitenstraße führt bis zur zweiten Fahrbahn.
    const RoadLine southbound = road({ at(60, 200), at(60, -200) }, 1, roadOnewayForward);
    const RoadLine northbound = road({ at(70, -200), at(70, 200) }, 1, roadOnewayForward);
    MemorySource source({ road({ at(-100, 0), at(70, 0) }), southbound, northbound });
    JunctionAdvisor advisor(source);
    // Rad im Ursprung mit Kurs Ost; Auto auf der hinteren Fahrbahn von Süden: die vordere Fahrbahn
    // zählt nicht als eigene, frühere Einmündung
    const auto kind = advisor.assess(geo(0, 0), 90.0, geo(70, -80), 0.0);
    ASSERT_TRUE(kind.has_value());
    EXPECT_EQ(*kind, JunctionKind::crossing);
}

TEST(JunctionAdvisor, NoMapNoHint)
{
    EXPECT_FALSE(assess({}, -80, 60, 90).has_value());
    EXPECT_EQ(junctionKindKey(JunctionKind::merge), "merge");
    EXPECT_EQ(junctionKindKey(JunctionKind::crossing), "crossing");
}

namespace
{

RoadLine roadOnLayer(std::vector<MapPoint> points, int layer, int kind = 2)
{
    RoadLine line = road(std::move(points), kind);
    line.layer = layer;
    return line;
}

/**
 * Eigene Straße von Süden nach Norden mit einer Brücke zwischen `bridgeFrom` und `bridgeTo` (Meter nördlich des Rads)
 */
RoadTile roadWithBridge(double bridgeFrom, double bridgeTo, int kind = 1)
{
    return {
        roadOnLayer({ at(0, -100), at(0, bridgeFrom) }, 0, kind),
        roadOnLayer({ at(0, bridgeFrom), at(0, bridgeTo) }, 1, kind),
        roadOnLayer({ at(0, bridgeTo), at(0, 200) }, 0, kind),
    };
}

RoadLine crossRoad(double north, int layer = 0)
{
    return roadOnLayer({ at(-150, north), at(150, north) }, layer);
}

/**
 * Rad im Ursprung mit Kurs Nord; Fahrzeug an der angegebenen Stelle
 */
bool separated(RoadTile lines, double objectEast, double objectNorth, double objectHeading)
{
    MemorySource source(std::move(lines));
    JunctionAdvisor advisor(source);
    return advisor.gradeSeparated(geo(0, 0), 0.0, geo(objectEast, objectNorth), objectHeading);
}

} // namespace

TEST(GradeSeparation, CarPassingUnderBridgeAhead)
{
    RoadTile lines = roadWithBridge(20, 60);
    lines.push_back(crossRoad(40));
    EXPECT_TRUE(separated(lines, -60, 40, 90.0));
    EXPECT_TRUE(separated(lines, 60, 40, 270.0));
}

TEST(GradeSeparation, SameLevelCrossingIsNotSeparated)
{
    RoadTile lines = { mainRoad(), crossRoad(40) };
    EXPECT_FALSE(separated(lines, -60, 40, 90.0));

    // Brücke voraus, die Querstraße liegt aber davor auf gleicher Ebene
    RoadTile bridgeLater = roadWithBridge(60, 100);
    bridgeLater.push_back(crossRoad(40));
    EXPECT_FALSE(separated(bridgeLater, -60, 40, 90.0));
}

TEST(GradeSeparation, StandingOnTheBridgeAboveTheCar)
{
    // Die Querstraße liegt 10 m hinter dem Rad, das Auto fährt gerade darunter durch
    RoadTile lines = roadWithBridge(-30, 20);
    lines.push_back(crossRoad(-10));
    EXPECT_TRUE(separated(lines, -5, -10, 90.0));
}

TEST(GradeSeparation, ShortBridgeWithOwnRoadContinuingOnGroundLevel)
{
    // Brücke nur 12 m lang: Die ebenerdigen Teile der eigenen Straße liegen in Reichweite der Zuordnung,
    // sind aber die Fortsetzung in Längsrichtung und keine zweite Straße daneben
    RoadTile lines = roadWithBridge(4, 16);
    lines.push_back(crossRoad(10));
    EXPECT_TRUE(separated(lines, -60, 10, 90.0));

    // Rad schon auf der Brücke, Auto direkt darunter
    RoadTile onBridge = roadWithBridge(-6, 6);
    onBridge.push_back(crossRoad(1));
    EXPECT_TRUE(separated(onBridge, -8, 1, 90.0));
}

TEST(GradeSeparation, UnderpassBelowOwnRoad)
{
    // Eigene Straße ebenerdig, die Querstraße im Tunnel
    RoadTile lines = { mainRoad(), crossRoad(40, -1) };
    EXPECT_TRUE(separated(lines, -60, 40, 90.0));
}

TEST(GradeSeparation, CyclewayBridgeCountsForTheBike)
{
    RoadTile lines = roadWithBridge(20, 60, 3);
    lines.push_back(crossRoad(40));
    EXPECT_TRUE(separated(lines, -60, 40, 90.0));
}

TEST(GradeSeparation, CarIsNeverMatchedToACycleway)
{
    // Das "Fahrzeug" läge nur auf einem Radweg im Tunnel: keine Zuordnung, also keine Aussage
    RoadTile lines = { mainRoad(), roadOnLayer({ at(-150, 40), at(150, 40) }, -1, 3) };
    EXPECT_FALSE(separated(lines, -60, 40, 90.0));
}

TEST(GradeSeparation, StackedRoadsInSameDirectionAreAmbiguous)
{
    // Hochstraße genau über der eigenen Straße: unklar, auf welcher man fährt
    RoadTile lines = { mainRoad(), roadOnLayer({ at(2, -100), at(2, 200) }, 1), crossRoad(40) };
    EXPECT_FALSE(separated(lines, -60, 40, 90.0));

    // Dasselbe beim Fahrzeug
    RoadTile stackedCross = roadWithBridge(20, 60);
    stackedCross.push_back(crossRoad(40));
    stackedCross.push_back(roadOnLayer({ at(-150, 42), at(150, 42) }, 1));
    EXPECT_FALSE(separated(stackedCross, -60, 40, 90.0));
}

TEST(GradeSeparation, RoadEndingAtBridgeIsAJunctionNotACrossing)
{
    // Seitenstraße endet auf der Brücke (berührt nur): das ist eine Einmündung, auch wenn die Ebenen-Angabe abweicht
    RoadTile lines = roadWithBridge(20, 60);
    lines.push_back(roadOnLayer({ at(-150, 40), at(0, 40) }, 0));
    EXPECT_FALSE(separated(lines, -60, 40, 90.0));
}

TEST(GradeSeparation, LevelJunctionBeforeTheBridgeStillWarns)
{
    /*
     * Die Querstraße kreuzt die eigene Straße ebenerdig in einem gemeinsamen Punkt (30 m voraus), macht dahinter
     * eine Schleife und führt weiter vorn unter der Brücke durch. Die ebenerdige Kreuzung zählt.
     */
    RoadTile lines = {
        roadOnLayer({ at(0, -100), at(0, 30) }, 0, 1),
        roadOnLayer({ at(0, 30), at(0, 60) }, 0, 1),
        roadOnLayer({ at(0, 60), at(0, 100) }, 1, 1),
        roadOnLayer({ at(0, 100), at(0, 200) }, 0, 1),
        roadOnLayer({ at(-80, 30), at(0, 30), at(40, 30), at(40, 80), at(-80, 80) }, 0),
    };
    EXPECT_FALSE(separated(lines, -60, 30, 90.0));
}

TEST(GradeSeparation, CarOnOwnRoadIsNeverSeparated)
{
    RoadTile lines = roadWithBridge(20, 60);
    lines.push_back(crossRoad(40));
    // Gegenverkehr auf der Brücke
    EXPECT_FALSE(separated(lines, 0, 50, 180.0));
}

TEST(GradeSeparation, NoStatementWithoutMapOrOffRoad)
{
    EXPECT_FALSE(separated({}, -60, 40, 90.0));
    RoadTile lines = roadWithBridge(20, 60);
    lines.push_back(crossRoad(40));
    // Fahrzeug abseits jeder Straße, und eines, das parallel zur eigenen Straße fährt (kreuzt nie)
    EXPECT_FALSE(separated(lines, -60, 80, 90.0));
    EXPECT_FALSE(separated(lines, 0, 100, 180.0));
}

TEST(GradeSeparation, LayerComesFromFlagBits)
{
    EXPECT_EQ(roadLayerFromFlags(0x00), 0);
    EXPECT_EQ(roadLayerFromFlags(0x10 | roadOnewayForward), 1);
    EXPECT_EQ(roadLayerFromFlags(0x70), 7);
    EXPECT_EQ(roadLayerFromFlags(0xF0), -1);
    EXPECT_EQ(roadLayerFromFlags(0x80 | roadBicycleBothWays), -8);
}

namespace
{

constexpr double ringRadius = 15.0;

/**
 * Kreisverkehr um den Ursprung, gegen den Uhrzeigersinn befahren (Rechtsverkehr), 16 Ecken, geschlossen.
 * Ecke 0 liegt im Osten, 4 im Norden, 8 im Westen, 12 im Süden.
 */
MapPoint ringPoint(int corner)
{
    const double angle = 2.0 * std::acos(-1.0) * corner / 16.0;
    return at(ringRadius * std::cos(angle), ringRadius * std::sin(angle));
}

RoadTile roundabout()
{
    RoadLine ring;
    ring.kind = 1;
    ring.flags = roadOnewayForward | roadRoundabout;
    for (int iFor1 = 0; iFor1 <= 16; ++iFor1) {
        ring.points.push_back(ringPoint(iFor1 % 16));
    }
    return {
        ring,
        // Arm Nord: beginnt 2 m neben dem Ring (vereinfachte Karte), führt weg
        road({ at(0, ringRadius + 2), at(0, 120) }, 1),
        // Arm West: Ausfahrt als Einbahn, daneben die Zufahrt als Einbahn zum Ring hin
        road({ at(-ringRadius, 2), at(-120, 6) }, 1, roadOnewayForward),
        road({ at(-120, -6), at(-ringRadius, -2) }, 1, roadOnewayForward),
        // Arm Süd in der Karte "verkehrt herum" gezeichnet: endet am Ring, in beide Richtungen befahrbar
        road({ at(0, -120), at(0, -ringRadius) }, 1),
    };
}

/** Weg in Metern (Ost, Nord) relativ zum Ursprung */
std::vector<std::pair<double, double>> predicted(RoadTile lines, double east, double north, double heading,
                                                 bool left, bool right, double lengthMeters = 80.0)
{
    MemorySource source(std::move(lines));
    JunctionAdvisor advisor(source);
    std::vector<std::pair<double, double>> result;
    const auto path = advisor.predictedPath(geo(east, north), heading, left, right, lengthMeters);
    if (!path) {
        return result;
    }
    const double upm = unitsPerMeter();
    for (const GeoPosition& position : *path) {
        const MapPoint point = projectToMap(position, zoom);
        result.emplace_back((point.x - origin.x) / upm, -(point.y - origin.y) / upm);
    }
    return result;
}

double radiusOf(const std::pair<double, double>& point)
{
    return std::hypot(point.first, point.second);
}

} // namespace

TEST(RoundaboutPath, WithoutIndicatorTheCarStaysInTheRing)
{
    // Im Osten des Rings, fährt nach Norden (gegen den Uhrzeigersinn)
    const auto path = predicted(roundabout(), ringRadius, 1.0, 0.0, false, false);
    ASSERT_GE(path.size(), 8u);
    for (const auto& point : path) {
        EXPECT_NEAR(radiusOf(point), ringRadius, 1.0);
    }
    // 80 m sind fast eine ganze Runde (Umfang 94 m): an allen Ausfahrten vorbei
    EXPECT_LT(path.back().second, 3.0);
    EXPECT_GT(path.back().first, 5.0);
}

TEST(RoundaboutPath, RightIndicatorMeansNextExit)
{
    // Im Osten des Rings: die nächste Ausfahrt ist der Arm Nord
    const auto path = predicted(roundabout(), ringRadius, 1.0, 0.0, false, true);
    ASSERT_GE(path.size(), 3u);
    EXPECT_NEAR(path.back().first, 0.0, 1.0);
    EXPECT_GT(path.back().second, 60.0);

    // Schon am Arm Nord vorbei (Nordwesten des Rings): jetzt ist es der Arm West – die Ausfahrt, nicht die Zufahrt
    const auto west = predicted(roundabout(), -10.6, 10.6, 225.0, false, true);
    ASSERT_GE(west.size(), 3u);
    EXPECT_LT(west.back().first, -60.0);
    EXPECT_GT(west.back().second, 0.0);

    // Im Südwesten: Arm Süd, der in der Karte zum Ring hin gezeichnet ist
    const auto south = predicted(roundabout(), -10.6, -10.6, 135.0, false, true);
    ASSERT_GE(south.size(), 3u);
    EXPECT_NEAR(south.back().first, 0.0, 1.0);
    EXPECT_LT(south.back().second, -60.0);
}

TEST(RoundaboutPath, HazardLightsAndLeftIndicatorAreNoExit)
{
    for (const auto& [left, right] : { std::pair { true, true }, std::pair { true, false } }) {
        const auto path = predicted(roundabout(), ringRadius, 1.0, 0.0, left, right, 30.0);
        ASSERT_GE(path.size(), 3u);
        for (const auto& point : path) {
            EXPECT_NEAR(radiusOf(point), ringRadius, 1.0);
        }
    }
}

TEST(RoundaboutPath, CarOnAnEntryArmGoesIntoTheRing)
{
    // Auf der Zufahrt West (Einbahn zum Ring), 40 m vor dem Ring, fährt nach Osten
    const auto circling = predicted(roundabout(), -55.0, -4.0, 88.0, false, false, 100.0);
    ASSERT_GE(circling.size(), 6u);
    // Erst die Zufahrt entlang, dann im Ring gegen den Uhrzeigersinn: nach Süden, nicht über die Mittelinsel
    EXPECT_NEAR(circling.front().first, -55.0, 1.0);
    bool inRing = false;
    for (const auto& point : circling) {
        if (radiusOf(point) < ringRadius + 1.5) {
            inRing = true;
            EXPECT_GT(radiusOf(point), ringRadius - 1.5);
        }
    }
    EXPECT_TRUE(inRing);
    EXPECT_LT(circling[circling.size() / 2].second, 0.0);

    // Mit Blinker rechts: erste Ausfahrt nach der Einfahrt ist der Arm Süd – nicht die Ausfahrt West direkt daneben
    const auto firstExit = predicted(roundabout(), -55.0, -4.0, 88.0, false, true, 120.0);
    ASSERT_GE(firstExit.size(), 4u);
    EXPECT_NEAR(firstExit.back().first, 0.0, 1.0);
    EXPECT_LT(firstExit.back().second, -40.0);

    // Über den zweispurigen Arm Süd hinein und mit Blinker: nicht gleich wieder denselben Arm hinaus
    const auto notBack = predicted(roundabout(), 0.0, -60.0, 0.0, false, true, 120.0);
    ASSERT_GE(notBack.size(), 4u);
    EXPECT_GT(notBack.back().second, 60.0);

    // Zu weit vom Kreisverkehr entfernt: die Karte sagt nichts
    EXPECT_TRUE(predicted(roundabout(), -110.0, -6.0, 88.0, false, false, 40.0).empty());
    // Auf der Ausfahrt West vom Ring weg
    EXPECT_TRUE(predicted(roundabout(), -60.0, 4.0, 272.0, false, false, 100.0).empty());
}

TEST(RoundaboutPath, OnlyInsideRoundabouts)
{
    // Auf einem Arm vom Ring weg, auf gewöhnlicher Straße, gegen die Fahrtrichtung des Rings, ohne Karte
    EXPECT_TRUE(predicted(roundabout(), 0.0, 60.0, 0.0, false, true).empty());
    EXPECT_TRUE(predicted({ mainRoad() }, 0.0, 10.0, 0.0, false, true).empty());
    EXPECT_TRUE(predicted(roundabout(), ringRadius, 1.0, 180.0, false, false).empty());
    EXPECT_TRUE(predicted({}, ringRadius, 1.0, 0.0, false, false).empty());

    // Ältere Karten kennen das Kennzeichen nicht: dort bleibt alles beim Alten
    RoadTile unmarked = roundabout();
    unmarked[0].flags = roadOnewayForward;
    EXPECT_TRUE(predicted(unmarked, ringRadius, 1.0, 0.0, false, false).empty());
}

namespace
{

/**
 * Straße nach Norden mit Radweg rechts (Eigenschaft der Straße), 30 m weiter östlich eine zweite Straße mit
 * eigenem Radweg 6 m rechts daneben, der bei Nord 150 die Fahrbahn kreuzt. Dazu eine Querstraße bei Nord 80.
 */
RoadTile cycleTracks()
{
    return {
        road({ at(0, -200), at(0, 300) }, 1, roadCycleTrackRight),
        road({ at(30, -200), at(30, 300) }, 1),
        road({ at(36, -200), at(36, 140), at(24, 160), at(24, 300) }, 3, roadCycleway),
        road({ at(-150, 80), at(150, 80) }, 2),
        // Feldweg ohne Radweg-Kennzeichen
        road({ at(-60, -200), at(-60, 300) }, 3),
    };
}

bool onTrack(double east, double north, double heading)
{
    MemorySource source(cycleTracks());
    JunctionAdvisor advisor(source);
    return advisor.onCycleTrack(geo(east, north), heading);
}

bool passes(double egoEast, double egoNorth, double objectEast, double objectNorth, double objectHeading = 0.0, RoadTile lines = cycleTracks())
{
    MemorySource source(std::move(lines));
    JunctionAdvisor advisor(source);
    return advisor.passesOnCarriageway(geo(egoEast, egoNorth), 0.0, geo(objectEast, objectNorth), objectHeading);
}

} // namespace

TEST(CycleTrack, RecognisedBesideTheRoadAndOnItsOwnLine)
{
    // Radweg als Eigenschaft der Straße: klar rechts der Mitte ja, auf der Fahrbahn nein
    EXPECT_TRUE(onTrack(5.0, 0.0, 0.0));
    EXPECT_FALSE(onTrack(2.0, 0.0, 0.0));
    // Links der Straße bzw. in Gegenrichtung (dort wäre der Radweg links in Linienrichtung): nein
    EXPECT_FALSE(onTrack(-5.0, 0.0, 0.0));
    EXPECT_FALSE(onTrack(-5.0, 0.0, 180.0));
    // Eigener Radweg der Karte: in beiden Richtungen, solange man näher an ihm ist als an der Straße
    EXPECT_TRUE(onTrack(35.0, 0.0, 0.0));
    EXPECT_TRUE(onTrack(37.0, 0.0, 180.0));
    EXPECT_FALSE(onTrack(31.0, 0.0, 0.0));
    // Feldweg, Straße ohne Radweg, keine Karte
    EXPECT_FALSE(onTrack(-60.0, 0.0, 0.0));
    EXPECT_FALSE(onTrack(84.0, 80.0, 90.0));
    MemorySource empty({});
    JunctionAdvisor advisor(empty);
    EXPECT_FALSE(advisor.onCycleTrack(geo(5.0, 0.0), 0.0));
}

TEST(CycleTrack, CarOnTheCarriagewayBesideTheTrackPasses)
{
    // Auto dahinter, daneben und voraus auf der Fahrbahn
    EXPECT_TRUE(passes(5.0, 0.0, 1.5, -40.0));
    EXPECT_TRUE(passes(5.0, 0.0, 1.5, 2.0));
    EXPECT_TRUE(passes(5.0, 0.0, 1.5, 30.0));
    // Rad auf der Fahrbahn: keine Aussage
    EXPECT_FALSE(passes(2.0, 0.0, 1.5, -40.0));
    // Auto auf der Querstraße bzw. auf der anderen Straße
    EXPECT_FALSE(passes(5.0, 60.0, -40.0, 80.0, 90.0));
    EXPECT_FALSE(passes(5.0, 0.0, 30.0, -40.0));
    // Auto keiner Straße zuzuordnen (schräg zur Fahrbahn: biegt ab)
    EXPECT_FALSE(passes(5.0, 0.0, 1.5, -10.0, 50.0));
}

TEST(CycleTrack, SeparateCyclewayNeedsACarriagewayThatItDoesNotCross)
{
    // Eigener Radweg neben der zweiten Straße, weit vor der Furt
    EXPECT_TRUE(passes(36.0, 0.0, 31.0, -40.0));
    // Kurz vor der Stelle, an der der Radweg die Fahrbahn kreuzt
    EXPECT_FALSE(passes(36.0, 110.0, 31.0, 70.0));

    // Radweg abseits jeder Straße: nichts zu unterdrücken
    EXPECT_FALSE(passes(0.0, 0.0, 1.5, -40.0, 0.0, { road({ at(0, -200), at(0, 300) }, 3, roadCycleway) }));
    // Kreisverkehr: nie
    EXPECT_FALSE(passes(5.0, 0.0, 1.5, -40.0, 0.0, { road({ at(0, -200), at(0, 300) }, 1, roadCycleTrackRight | roadRoundabout) }));
}

TEST(MapPosition, DescribesRoadLayerAndCycleTrack)
{
    RoadTile lines = cycleTracks();
    // Brücke über die erste Straße, 60 m nördlich
    RoadLine bridge = road({ at(-150, 60), at(150, 60) }, 2);
    bridge.layer = 1;
    lines.push_back(bridge);
    // Hochstraße neben dem Feldweg, in gleicher Richtung
    RoadLine elevated = road({ at(-66, -200), at(-66, -100) }, 2);
    elevated.layer = 1;
    lines.push_back(elevated);
    MemorySource source(std::move(lines));
    JunctionAdvisor advisor(source);

    const MapPositionInfo beside = advisor.describe(geo(5.0, 0.0), 0.0);
    EXPECT_TRUE(beside.matched);
    EXPECT_EQ(beside.kind, 1);
    EXPECT_EQ(beside.layer, 0);
    EXPECT_NEAR(beside.distanceMeters, 5.0, 0.3);
    EXPECT_TRUE(beside.cycleTrack);
    EXPECT_FALSE(beside.separateCycleway);

    const MapPositionInfo separate = advisor.describe(geo(36.0, 0.0), 0.0);
    EXPECT_EQ(separate.kind, 3);
    EXPECT_TRUE(separate.cycleTrack);
    EXPECT_TRUE(separate.separateCycleway);

    const MapPositionInfo onBridge = advisor.describe(geo(-80.0, 61.0), 90.0);
    EXPECT_TRUE(onBridge.matched);
    EXPECT_EQ(onBridge.layer, 1);
    EXPECT_FALSE(onBridge.cycleTrack);
    // Die erste Straße liegt hier 80 m entfernt
    EXPECT_FALSE(onBridge.layerBelow);

    // Auf der ersten Straße unter der Brücke durch: Der eigene Weg bleibt ebenerdig, die Brücke quert darüber
    const MapPositionInfo underBridge = advisor.describe(geo(1.0, 55.0), 0.0);
    EXPECT_EQ(underBridge.layer, 0);
    EXPECT_TRUE(underBridge.layerAbove);
    EXPECT_FALSE(underBridge.layerBelow);
    EXPECT_FALSE(beside.layerAbove);

    // Auf der Brücke über der ersten Straße
    const MapPositionInfo overRoad = advisor.describe(geo(3.0, 61.0), 90.0);
    EXPECT_EQ(overRoad.layer, 1);
    EXPECT_TRUE(overRoad.layerBelow);
    EXPECT_FALSE(overRoad.layerAbove);

    // Ein Weg anderer Ebene in gleicher Richtung quert nicht: Die Ebene ist dort nur nicht eindeutig
    const MapPositionInfo besideElevated = advisor.describe(geo(-60.0, -150.0), 0.0);
    EXPECT_EQ(besideElevated.layer, 0);
    EXPECT_TRUE(besideElevated.layerAmbiguous);
    EXPECT_FALSE(besideElevated.layerAbove);

    const MapPositionInfo nowhere = advisor.describe(geo(-100.0, -150.0), 90.0);
    EXPECT_FALSE(nowhere.matched);
    EXPECT_FALSE(nowhere.cycleTrack);
}


namespace
{

/**
 * Einbahnstraße nach Süden (Linienrichtung Nord -> Süd) durch den Ursprung, bei Nord 80 eine Querstraße
 * mit Gegenverkehr. 25 m östlich eine Straße mit Gegenverkehr parallel dazu.
 */
RoadTile onewayStreets()
{
    return {
        road({ at(0, 200), at(0, -200) }, 2, roadOnewayForward | roadBicycleBothWays),
        road({ at(-150, 80), at(150, 80) }, 2),
        road({ at(25, -200), at(25, 200) }, 2),
    };
}

bool againstOneway(double east, double north, double heading)
{
    MemorySource source(onewayStreets());
    JunctionAdvisor advisor(source);
    return advisor.againstOneway(geo(east, north), heading);
}

bool oncoming(double objectEast, double objectNorth, double objectHeading, double egoHeading = 0.0)
{
    MemorySource source(onewayStreets());
    JunctionAdvisor advisor(source);
    return advisor.oncomingOnSameOneway(geo(0, 0), egoHeading, geo(objectEast, objectNorth), objectHeading);
}

} // namespace

TEST(Contraflow, CyclistAgainstOnewayIsRecognised)
{
    // Nach Norden gegen die Einbahnrichtung, nach Süden mit ihr
    EXPECT_TRUE(againstOneway(1.5, 0.0, 0.0));
    EXPECT_FALSE(againstOneway(1.5, 0.0, 180.0));
    // Straße mit Gegenverkehr
    EXPECT_FALSE(againstOneway(26.0, 0.0, 0.0));
    // Kreisverkehr zählt nicht
    MemorySource roundabout({ road({ at(0, 200), at(0, -200) }, 2, roadOnewayForward | roadRoundabout) });
    JunctionAdvisor advisor(roundabout);
    EXPECT_FALSE(advisor.againstOneway(geo(1.5, 0.0), 0.0));
}

TEST(Contraflow, OncomingVehicleOnTheSameOnewayOnly)
{
    // Kommt auf derselben Einbahnstraße entgegen, auch hinter der Querstraße
    EXPECT_TRUE(oncoming(-1.0, 50.0, 180.0));
    EXPECT_TRUE(oncoming(-1.0, 110.0, 180.0));
    // Auf der parallelen Straße mit Gegenverkehr bzw. auf der Querstraße
    EXPECT_FALSE(oncoming(24.0, 50.0, 180.0));
    EXPECT_FALSE(oncoming(-40.0, 80.0, 90.0));
    // Das Rad fährt mit der Einbahnrichtung: kein Gegenverkehr
    EXPECT_FALSE(oncoming(-1.0, -50.0, 0.0, 180.0));
    // Hinter dem Rad liegt die Straße nicht auf seinem Weg voraus – das gilt auch für Falschfahrer dort
    EXPECT_FALSE(oncoming(-1.0, -50.0, 180.0));
}
