// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "message_cbor.hpp"
#include <gtest/gtest.h>

using namespace citsbike;

namespace
{

cbor::Map decodeMap(const cbor::Bytes& bytes)
{
    const auto decoded = cbor::decode(bytes, cbor::DecodeLimits { 8, 4096, 256 });
    EXPECT_TRUE(decoded.has_value());
    return decoded && decoded->map() ? *decoded->map() : cbor::Map {};
}

} // namespace

TEST(MessageCbor, WarningEventIsCompact)
{
    SituationEvent event;
    event.kind = SituationEventKind::warningUpdate;
    event.level = ThreatLevel::danger;
    event.stationId = 1004;
    event.stationType = StationType::heavyTruck;
    event.distanceMeters = 23.46;
    event.timeToConflict = 2.94;
    event.sector = 2;
    event.relativeSector = true;

    const auto bytes = eventToCbor(event);
    EXPECT_LT(bytes.size(), 40u); // passt sicher in ein BLE-Paket
    const auto map = decodeMap(bytes);
    EXPECT_EQ(cbor::find(map, 0)->integer(), cborprotocol::event);
    EXPECT_EQ(cbor::find(map, 1)->integer(), 1);
    EXPECT_EQ(cbor::find(map, 2)->integer(), 2);
    EXPECT_EQ(cbor::find(map, 3)->integer(), 1004);
    EXPECT_EQ(cbor::find(map, 4)->integer(), 8);
    EXPECT_EQ(cbor::find(map, 7)->integer(), 235);
    EXPECT_EQ(cbor::find(map, 8)->integer(), 29);
    EXPECT_EQ(cbor::find(map, 9)->integer(), 2);
    EXPECT_EQ(cbor::find(map, 10)->boolean(), true);
    // Nur bei Gefahrenmeldungen
    EXPECT_EQ(cbor::find(map, 5), nullptr);
}

TEST(MessageCbor, StatusCarriesStatistics)
{
    ReceiverStatus status;
    status.egoSource = EgoSourceKind::phone;
    status.egoFix = true;
    status.statistics.camCount = 70000;
    status.statistics.egoRejected = 3;
    status.statistics.mapemCount = 12;

    const auto map = decodeMap(statusToCbor(status));
    EXPECT_EQ(cbor::find(map, 0)->integer(), cborprotocol::status);
    EXPECT_EQ(cbor::find(map, 2)->integer(), 2);
    EXPECT_EQ(cbor::find(map, 3)->boolean(), true);
    const cbor::Array* statistics = cbor::find(map, 4)->array();
    ASSERT_NE(statistics, nullptr);
    ASSERT_EQ(statistics->size(), 9u);
    EXPECT_EQ((*statistics)[1].integer(), 70000);
    EXPECT_EQ((*statistics)[6].integer(), 3);
    EXPECT_EQ((*statistics)[8].integer(), 12);
    EXPECT_NE(*cbor::find(map, 6)->integer() & cborprotocol::featureEgoExtensions, 0);
}

TEST(MessageCbor, SituationWithObjectsAndHazards)
{
    SituationSnapshot snapshot;
    snapshot.highestLevel = ThreatLevel::caution;
    snapshot.ego.hasFix = true;
    snapshot.ego.position = { 52.5163, 13.3777 };
    snapshot.ego.speedMps = 5.0;
    snapshot.ego.headingDeg = 12.3;
    ObjectReport object;
    object.stationId = 1001;
    object.stationType = StationType::passengerCar;
    object.level = ThreatLevel::caution;
    object.relativeBearingDeg = -90.0;
    object.distanceMeters = 42.0;
    snapshot.objects.push_back(object);
    ObjectReport braking;
    braking.stationId = 1002;
    braking.brakePedal = true;
    braking.reversing = true;
    braking.leftIndicator = true;
    braking.accelerationMps2 = -2.34;
    snapshot.objects.push_back(braking);
    EventReport hazard;
    hazard.originatingStationId = 2001;
    hazard.causeCode = 3;
    snapshot.events.push_back(hazard);

    const auto bytes = situationToCbor(snapshot);
    const auto map = decodeMap(bytes);
    EXPECT_EQ(cbor::find(map, 1)->integer(), 1);
    const cbor::Map* ego = cbor::find(map, 2)->map();
    ASSERT_NE(ego, nullptr);
    EXPECT_EQ(cbor::find(*ego, 3)->integer(), 500);
    EXPECT_EQ(cbor::find(*ego, 4)->integer(), 123);
    // Position nur mit Fix, in 1e-7 Grad
    EXPECT_EQ(cbor::find(*ego, 5)->integer(), 525163000);
    EXPECT_EQ(cbor::find(*ego, 6)->integer(), 133777000);
    const cbor::Array* objects = cbor::find(map, 3)->array();
    ASSERT_EQ(objects->size(), 2u);
    const cbor::Map* first = (*objects)[0].map();
    EXPECT_EQ(cbor::find(*first, 5)->integer(), -900);
    EXPECT_EQ(cbor::find(*first, 6), nullptr); // Geschwindigkeit unbekannt -> weggelassen
    // Ohne Pedale/Blinker und ohne Beschleunigung fehlen die Zusatzfelder
    EXPECT_EQ(cbor::find(*first, 12), nullptr);
    EXPECT_EQ(cbor::find(*first, 13), nullptr);
    // Ohne vorhergesagten Weg fehlt der Schlüssel
    EXPECT_EQ(cbor::find(*first, 14), nullptr);
    const cbor::Map* second = (*objects)[1].map();
    // Bremse (1) + rückwärts (4) + Blinker links (8)
    EXPECT_EQ(cbor::find(*second, 12)->integer(), 13);
    EXPECT_EQ(cbor::find(*second, 13)->integer(), -23);
    const cbor::Array* hazards = cbor::find(map, 4)->array();
    ASSERT_EQ(hazards->size(), 1u);
    EXPECT_EQ(cbor::find(*(*hazards)[0].map(), 2)->integer(), 3);
    // Ohne Ampel voraus fehlt der Schlüssel ganz
    EXPECT_EQ(cbor::find(map, 5), nullptr);
}

TEST(MessageCbor, SituationCarriesTrafficLight)
{
    SituationSnapshot snapshot;
    TrafficLightReport trafficLight;
    trafficLight.stationId = 1001001;
    trafficLight.distanceMeters = 57.26;
    trafficLight.signalReports = {
        { Maneuver::left, SignalPhase::red },
        { Maneuver::straight, SignalPhase::green, RemainingTime { 4.26, false } },
        { Maneuver::right, SignalPhase::red, RemainingTime { 30.0, true } },
    };
    snapshot.trafficLight = trafficLight;

    const auto map = decodeMap(situationToCbor(snapshot));
    const cbor::Map* light = cbor::find(map, 5)->map();
    ASSERT_NE(light, nullptr);
    EXPECT_EQ(cbor::find(*light, 1)->integer(), 1001001);
    EXPECT_EQ(cbor::find(*light, 2)->integer(), 573);
    const cbor::Array* signalReports = cbor::find(*light, 3)->array();
    ASSERT_EQ(signalReports->size(), 3u);
    const cbor::Array* left = (*signalReports)[0].array();
    ASSERT_EQ(left->size(), 2u);
    EXPECT_EQ((*left)[0].integer(), 1);
    EXPECT_EQ((*left)[1].integer(), 3);
    const cbor::Array* straight = (*signalReports)[1].array();
    EXPECT_EQ((*straight)[0].integer(), 0);
    EXPECT_EQ((*straight)[1].integer(), 6);
    // Restzeit in Zehntelsekunden; das Untergrenzen-Kennzeichen nur wenn nötig
    ASSERT_EQ(straight->size(), 3u);
    EXPECT_EQ((*straight)[2].integer(), 43);
    const cbor::Array* right = (*signalReports)[2].array();
    ASSERT_EQ(right->size(), 4u);
    EXPECT_EQ((*right)[2].integer(), 300);
    EXPECT_EQ((*right)[3].integer(), 1);
}

TEST(MessageCbor, ParsesEgoFromApp)
{
    cbor::Writer writer;
    writer.beginMap(7);
    writer.signedInteger(0); writer.signedInteger(cborprotocol::ego);
    writer.signedInteger(1); writer.signedInteger(525163000);
    writer.signedInteger(2); writer.signedInteger(133777000);
    writer.signedInteger(3); writer.signedInteger(420);
    writer.signedInteger(4); writer.signedInteger(875);
    writer.signedInteger(5); writer.signedInteger(35);
    writer.signedInteger(6); writer.signedInteger(250);

    const auto report = parseEgoCbor(writer.bytes());
    ASSERT_TRUE(report.has_value());
    EXPECT_DOUBLE_EQ(report->position.latitudeDeg, 52.5163);
    EXPECT_DOUBLE_EQ(report->position.longitudeDeg, 13.3777);
    EXPECT_DOUBLE_EQ(*report->speedMps, 4.2);
    EXPECT_DOUBLE_EQ(*report->headingDeg, 87.5);
    EXPECT_DOUBLE_EQ(*report->accuracyMeters, 3.5);
    EXPECT_DOUBLE_EQ(report->ageSeconds, 0.25);
    EXPECT_FALSE(validateEgoReport(*report, {}).has_value());
}

TEST(MessageCbor, RejectsInvalidEgo)
{
    // falscher Typ
    cbor::Writer wrongType;
    wrongType.beginMap(1);
    wrongType.signedInteger(0); wrongType.signedInteger(cborprotocol::status);
    EXPECT_FALSE(parseEgoCbor(wrongType.bytes()).has_value());

    // Pflichtfeld fehlt
    cbor::Writer missing;
    missing.beginMap(2);
    missing.signedInteger(0); missing.signedInteger(cborprotocol::ego);
    missing.signedInteger(1); missing.signedInteger(525163000);
    EXPECT_FALSE(parseEgoCbor(missing.bytes()).has_value());

    // Text statt Zahl bei optionalem Feld -> NaN -> Validierung lehnt ab
    cbor::Writer textSpeed;
    textSpeed.beginMap(5);
    textSpeed.signedInteger(0); textSpeed.signedInteger(cborprotocol::ego);
    textSpeed.signedInteger(1); textSpeed.signedInteger(525163000);
    textSpeed.signedInteger(2); textSpeed.signedInteger(133777000);
    textSpeed.signedInteger(3); textSpeed.boolean(true);
    textSpeed.signedInteger(6); textSpeed.signedInteger(0);
    const auto report = parseEgoCbor(textSpeed.bytes());
    ASSERT_TRUE(report.has_value());
    EXPECT_EQ(validateEgoReport(*report, {}), "speed");

    EXPECT_FALSE(parseEgoCbor(cbor::Bytes { 0xFF }).has_value());
}

namespace
{

cbor::Bytes configMessage(std::int64_t type, std::int64_t role)
{
    cbor::Writer writer;
    writer.beginMap(2);
    writer.signedInteger(0); writer.signedInteger(type);
    writer.signedInteger(1); writer.signedInteger(role);
    return writer.release();
}

} // namespace

TEST(MessageCbor, ParsesClientConfig)
{
    const auto message = parseClientCbor(configMessage(cborprotocol::config, 1));
    ASSERT_TRUE(message.has_value());
    EXPECT_EQ(std::get<ClientConfig>(*message).role, RoadUserRole::car);
}

TEST(MessageCbor, RejectsInvalidClientMessages)
{
    // Unbekannte Rolle, unbekannter Nachrichtentyp, Müll
    EXPECT_FALSE(parseClientCbor(configMessage(cborprotocol::config, 7)).has_value());
    EXPECT_FALSE(parseClientCbor(configMessage(cborprotocol::config, -1)).has_value());
    EXPECT_FALSE(parseClientCbor(configMessage(99, 0)).has_value());
    const cbor::Bytes garbage { 0xFF, 0x00, 0x13 };
    EXPECT_FALSE(parseClientCbor(garbage).has_value());
    EXPECT_FALSE(parseClientCbor({}).has_value());
}

TEST(MessageCbor, StatusCarriesRoleAndFeatures)
{
    ReceiverStatus status;
    status.role = RoadUserRole::car;
    const auto map = decodeMap(statusToCbor(status));
    EXPECT_EQ(cbor::find(map, 7)->integer(), 1);
    EXPECT_EQ(cbor::find(map, 6)->integer(), cborprotocol::featureEgoExtensions | cborprotocol::featureClientConfig | cborprotocol::featureEgoSimulated
                  | cborprotocol::featureJunction);
}

TEST(MessageCbor, CrosswalkIsMarkedInTrafficLight)
{
    SituationSnapshot snapshot;
    TrafficLightReport trafficLight;
    trafficLight.crosswalk = true;
    trafficLight.signalReports = { { Maneuver::straight, SignalPhase::greenPermissive } };
    snapshot.trafficLight = trafficLight;
    const cbor::Map* light = cbor::find(decodeMap(situationToCbor(snapshot)), 5)->map();
    EXPECT_EQ(cbor::find(*light, 4)->integer(), 1);

    // Bei einer Zufahrt fehlt das Kennzeichen
    snapshot.trafficLight->crosswalk = false;
    const auto approachMap = decodeMap(situationToCbor(snapshot));
    EXPECT_EQ(cbor::find(*cbor::find(approachMap, 5)->map(), 4), nullptr);
}

TEST(MessageCbor, PredictedPathIsFlatTenthsOfMeters)
{
    SituationSnapshot snapshot;
    ObjectReport object;
    object.stationId = 1001;
    object.predictedPath = { { 0.0, 0.0 }, { 4.52, 12.24 }, { -9.06, 23.81 } };
    snapshot.objects.push_back(object);

    // Die Map muss leben, solange die Zeiger hinein benutzt werden – decodeMap gibt sie als Wert zurück
    const cbor::Map map = decodeMap(situationToCbor(snapshot));
    const cbor::Array* objects = cbor::find(map, 3)->array();
    ASSERT_EQ(objects->size(), 1u);
    const cbor::Array* path = cbor::find(*(*objects)[0].map(), 14)->array();
    ASSERT_NE(path, nullptr);
    // Ost und Nord abwechselnd, gerundet auf 1/10 m
    ASSERT_EQ(path->size(), 6u);
    EXPECT_EQ((*path)[0].integer(), 0);
    EXPECT_EQ((*path)[1].integer(), 0);
    EXPECT_EQ((*path)[2].integer(), 45);
    EXPECT_EQ((*path)[3].integer(), 122);
    EXPECT_EQ((*path)[4].integer(), -91);
    EXPECT_EQ((*path)[5].integer(), 238);
}

TEST(MessageCbor, NoPositionWithoutFix)
{
    SituationSnapshot snapshot;
    snapshot.ego.position = { 52.5163, 13.3777 };
    const cbor::Map* ego = cbor::find(decodeMap(situationToCbor(snapshot)), 2)->map();
    EXPECT_EQ(cbor::find(*ego, 5), nullptr);
    EXPECT_EQ(cbor::find(*ego, 6), nullptr);
}

TEST(MessageCbor, PedestrianFlagIsFifthSignalElement)
{
    SituationSnapshot snapshot;
    TrafficLightReport trafficLight;
    trafficLight.signalReports = {
        { Maneuver::left, SignalPhase::greenPermissive, std::nullopt, true },
        { Maneuver::right, SignalPhase::green, RemainingTime { 8.0, true }, true },
        { Maneuver::straight, SignalPhase::green },
    };
    snapshot.trafficLight = trafficLight;
    const auto map = decodeMap(situationToCbor(snapshot));
    const cbor::Array* signalReports = cbor::find(*cbor::find(map, 5)->map(), 3)->array();

    // Ohne Restzeit steht -1 auf deren Platz
    const cbor::Array* left = (*signalReports)[0].array();
    ASSERT_EQ(left->size(), 5u);
    EXPECT_EQ((*left)[2].integer(), -1);
    EXPECT_EQ((*left)[3].integer(), 0);
    EXPECT_EQ((*left)[4].integer(), 1);

    const cbor::Array* right = (*signalReports)[1].array();
    ASSERT_EQ(right->size(), 5u);
    EXPECT_EQ((*right)[2].integer(), 80);
    EXPECT_EQ((*right)[3].integer(), 1);

    // Ohne Hinweis bleibt es bei der kurzen Form
    EXPECT_EQ((*signalReports)[2].array()->size(), 2u);
}

TEST(MessageCbor, EventCarriesJunctionOnlyWhenKnown)
{
    SituationEvent event;
    event.kind = SituationEventKind::warningStart;
    EXPECT_EQ(cbor::find(decodeMap(eventToCbor(event)), 12), nullptr);
    event.junction = 2;
    EXPECT_EQ(cbor::find(decodeMap(eventToCbor(event)), 12)->integer(), 2);
}

namespace
{

JunctionReport sampleJunction()
{
    JunctionReport junction;
    junction.stationId = 1001;
    junction.geometryVersion = 7;
    junction.referencePoint = { 52.5163, 13.3777 };
    junction.elements = {
        JunctionElement { JunctionElementKind::cycle, { { 0.0, -10.0 }, { 0.5, -30.0 } },
                          { { Maneuver::left, SignalPhase::red }, { Maneuver::straight, SignalPhase::green } }, true },
        JunctionElement { JunctionElementKind::crosswalk, { { -8.0, 12.0 }, { 8.0, 12.0 } },
                          { { Maneuver::straight, SignalPhase::greenPermissive } }, false },
    };
    return junction;
}

} // namespace

TEST(MessageCbor, JunctionCarriesGeometryWithoutSignals)
{
    const auto map = decodeMap(junctionToCbor(sampleJunction()));
    EXPECT_EQ(cbor::find(map, 0)->integer(), cborprotocol::junction);
    EXPECT_EQ(cbor::find(map, 1)->integer(), 1001);
    EXPECT_EQ(cbor::find(map, 2)->integer(), 7);
    EXPECT_EQ(cbor::find(map, 3)->integer(), 525163000);
    EXPECT_EQ(cbor::find(map, 4)->integer(), 133777000);

    const cbor::Array* elements = cbor::find(map, 5)->array();
    ASSERT_NE(elements, nullptr);
    ASSERT_EQ(elements->size(), 2u);
    const cbor::Array* first = (*elements)[0].array();
    ASSERT_NE(first, nullptr);
    ASSERT_EQ(first->size(), 3u);
    EXPECT_EQ((*first)[0].integer(), static_cast<std::int64_t>(JunctionElementKind::cycle));
    const cbor::Array* maneuvers = (*first)[1].array();
    ASSERT_EQ(maneuvers->size(), 2u);
    EXPECT_EQ((*maneuvers)[0].integer(), static_cast<std::int64_t>(Maneuver::left));
    // Punkte in Dezimetern, Ost vor Nord
    const cbor::Array* points = (*first)[2].array();
    ASSERT_EQ(points->size(), 4u);
    EXPECT_EQ((*points)[0].integer(), 0);
    EXPECT_EQ((*points)[1].integer(), -100);
    EXPECT_EQ((*points)[2].integer(), 5);
    EXPECT_EQ((*points)[3].integer(), -300);
}

TEST(MessageCbor, SituationCarriesJunctionSignalsOnlyOnRequest)
{
    SituationSnapshot snapshot;
    snapshot.junction = sampleJunction();

    const auto map = decodeMap(situationToCbor(snapshot));
    const cbor::Map* junction = cbor::find(map, 6)->map();
    ASSERT_NE(junction, nullptr);
    EXPECT_EQ(cbor::find(*junction, 1)->integer(), 7);
    // Je Element und Fahrtrichtung eine Phase, in der Reihenfolge der Geometrie
    const cbor::Array* phases = cbor::find(*junction, 2)->array();
    ASSERT_EQ(phases->size(), 3u);
    EXPECT_EQ((*phases)[0].integer(), static_cast<std::int64_t>(SignalPhase::red));
    EXPECT_EQ((*phases)[1].integer(), static_cast<std::int64_t>(SignalPhase::green));
    EXPECT_EQ((*phases)[2].integer(), static_cast<std::int64_t>(SignalPhase::greenPermissive));
    const cbor::Array* own = cbor::find(*junction, 3)->array();
    ASSERT_EQ(own->size(), 1u);
    EXPECT_EQ((*own)[0].integer(), 0);

    // Nicht bestellt oder keine Kreuzung in Reichweite: das Feld fehlt
    EXPECT_EQ(cbor::find(decodeMap(situationToCbor(snapshot, false)), 6), nullptr);
    EXPECT_EQ(cbor::find(decodeMap(situationToCbor(SituationSnapshot {})), 6), nullptr);

    // Ohne eigene Zufahrt fehlt die Liste
    snapshot.junction->elements[0].own = false;
    const auto withoutOwn = decodeMap(situationToCbor(snapshot));
    EXPECT_EQ(cbor::find(*cbor::find(withoutOwn, 6)->map(), 3), nullptr);
}

TEST(MessageCbor, ConfigMayOrderJunctionView)
{
    const auto configWith = [](std::optional<std::int64_t> junction) {
        cbor::Writer writer;
        writer.beginMap(junction ? 3 : 2);
        writer.signedInteger(0); writer.signedInteger(cborprotocol::config);
        writer.signedInteger(1); writer.signedInteger(static_cast<std::int64_t>(RoadUserRole::car));
        if (junction) {
            writer.signedInteger(2); writer.signedInteger(*junction);
        }
        return std::get<ClientConfig>(parseClientCbor(writer.bytes()).value());
    };
    // Ohne Angabe bleibt es, wie es ist (ältere App)
    EXPECT_FALSE(configWith(std::nullopt).junctionView.has_value());
    EXPECT_EQ(configWith(1).junctionView, std::optional<bool>(true));
    EXPECT_EQ(configWith(0).junctionView, std::optional<bool>(false));
    // Unsinn zählt als "keine Angabe"
    EXPECT_FALSE(configWith(7).junctionView.has_value());
    EXPECT_EQ(configWith(1).role, RoadUserRole::car);
}

TEST(MessageCbor, CrossingEventNamesWhoCrossesAndWhere)
{
    SituationEvent event;
    event.kind = SituationEventKind::crossing;
    event.stationId = 910001;
    event.signalManeuvers = maneuverBit(Maneuver::right);
    event.crossingPedestrians = true;

    const auto map = decodeMap(eventToCbor(event));
    EXPECT_EQ(cbor::find(map, 1)->integer(), static_cast<std::int64_t>(SituationEventKind::crossing));
    EXPECT_EQ(cbor::find(map, 15)->integer(), static_cast<std::int64_t>(maneuverBit(Maneuver::right)));
    EXPECT_EQ(cbor::find(map, 17)->integer(), cborprotocol::crossingPedestrians);
    // Felder des Ampelwechsels gehören nicht dazu
    EXPECT_EQ(cbor::find(map, 14), nullptr);

    // Auf allen Fahrtrichtungen: ohne Angabe
    event.signalManeuvers = 0;
    EXPECT_EQ(cbor::find(decodeMap(eventToCbor(event)), 15), nullptr);
}
