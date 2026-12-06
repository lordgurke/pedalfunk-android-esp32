// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

/*
 * Gemeinsame Testvektoren für its-rx und die Android-App.
 *
 * Die Fixture-Datei src/tests/fixtures/protocol-vectors.json wird von diesem Test
 * gegen den C++-Encoder geprüft und von den Kotlin-Tests der App gelesen.
 * Neu erzeugen (nach bewusster Protokolländerung):
 *   CITSBIKE_REGENERATE_VECTORS=1 build/native/citsbike-tests --gtest_filter='ProtocolVectors.*'
 */
#include "challenge_auth.hpp"
#include "message_cbor.hpp"
#include <boost/json.hpp>
#include <gtest/gtest.h>
#include <cstdlib>
#include <fstream>
#include <numeric>
#include <optional>
#include <sstream>

using namespace citsbike;

namespace
{

std::string toHex(const std::vector<std::uint8_t>& bytes)
{
    static const char digits[] = "0123456789abcdef";
    std::string hex;
    for (const std::uint8_t byte : bytes) {
        hex.push_back(digits[byte >> 4]);
        hex.push_back(digits[byte & 0x0F]);
    }
    return hex;
}

boost::json::object buildVectors()
{
    ReceiverStatus status;
    status.egoSource = EgoSourceKind::phone;
    status.egoFix = true;
    status.statistics = ReceiverStatistics { 1, 2, 3, 4, 5, 6, 7, 8, 9 };
    status.role = RoadUserRole::pedestrian;

    SituationEvent warning;
    warning.kind = SituationEventKind::warningUpdate;
    warning.level = ThreatLevel::danger;
    warning.stationId = 1004;
    warning.stationType = StationType::heavyTruck;
    warning.distanceMeters = 23.46;
    warning.timeToConflict = 2.94;
    warning.sector = 2;
    warning.relativeSector = true;
    warning.clock = 3;
    warning.junction = 1;

    SituationEvent hazard;
    hazard.kind = SituationEventKind::hazardStart;
    hazard.stationId = 2001;
    hazard.sequenceNumber = 3;
    hazard.stationType = StationType::roadSideUnit;
    hazard.causeCode = 3;
    hazard.distanceMeters = 150.0;
    hazard.sector = 0;
    hazard.relativeSector = true;

    SituationSnapshot snapshot;
    snapshot.highestLevel = ThreatLevel::caution;
    snapshot.ego.hasFix = true;
    snapshot.ego.position = { 52.5163, 13.3777 };
    snapshot.egoMoving = true;
    snapshot.ego.speedMps = 5.0;
    snapshot.ego.headingDeg = 12.3;
    ObjectReport object;
    object.stationId = 1001;
    object.stationType = StationType::passengerCar;
    object.level = ThreatLevel::caution;
    object.distanceMeters = 42.0;
    object.bearingDeg = 282.3;
    object.relativeBearingDeg = -90.0;
    object.speedMps = 13.9;
    object.headingDeg = 90.0;
    object.timeToConflict = 5.1;
    object.lightBarActive = true;
    object.accelerationMps2 = -1.5;
    object.brakePedal = true;
    object.rightIndicator = true;
    object.lengthMeters = 6.5;
    object.widthMeters = 2.3;
    object.wideOncoming = true;
    // Vorhergesagter Weg: Versatz ab der Position des Fahrzeugs, erster Punkt 0/0
    object.predictedPath = { { 0.0, 0.0 }, { 4.5, 12.2 }, { 9.1, 23.8 } };
    snapshot.objects.push_back(object);
    EventReport hazardReport;
    hazardReport.originatingStationId = 2001;
    hazardReport.causeCode = 3;
    hazardReport.distanceMeters = 150.0;
    hazardReport.bearingDeg = 12.3;
    hazardReport.relativeBearingDeg = 0.0;
    snapshot.events.push_back(hazardReport);

    // Lage mit Ampel voraus: links Rot (mindestens noch 12,3 s), geradeaus Grün (ohne Restzeit, Fußgänger queren),
    // rechts Gelb (noch 2 s)
    SituationSnapshot lightSnapshot;
    lightSnapshot.ego.hasFix = true;
    lightSnapshot.egoMoving = true;
    lightSnapshot.egoOnCycleTrack = true;
    lightSnapshot.ego.yawRateDegPerSec = -12.5;
    lightSnapshot.ego.speedMps = 5.0;
    lightSnapshot.ego.headingDeg = 0.0;
    TrafficLightReport trafficLight;
    trafficLight.stationId = 1001001;
    trafficLight.distanceMeters = 57.3;
    trafficLight.signalReports = {
        { Maneuver::left, SignalPhase::red, RemainingTime { 12.3, true } },
        { Maneuver::straight, SignalPhase::green, std::nullopt, true },
        { Maneuver::right, SignalPhase::amber, RemainingTime { 2.0, false } },
    };
    lightSnapshot.trafficLight = trafficLight;

    // Fußgängerfurt: ein Signal, 4 m bis zum Bordstein
    SituationSnapshot crosswalkSnapshot;
    crosswalkSnapshot.ego.hasFix = true;
    TrafficLightReport crosswalk;
    crosswalk.stationId = 1001001;
    crosswalk.distanceMeters = 4.0;
    crosswalk.crosswalk = true;
    crosswalk.signalReports = { { Maneuver::straight, SignalPhase::red } };
    crosswalkSnapshot.trafficLight = crosswalk;

    // Rolle wie von der App erzeugt
    cbor::Writer config;
    config.beginMap(2);
    config.signedInteger(0); config.signedInteger(cborprotocol::config);
    config.signedInteger(1); config.signedInteger(static_cast<std::int64_t>(RoadUserRole::pedestrian));

    // Ego wie von der App erzeugt: Schlüssel aufsteigend, minimale Integer-Kodierung
    cbor::Writer ego;
    ego.beginMap(9);
    ego.signedInteger(0); ego.signedInteger(cborprotocol::ego);
    ego.signedInteger(1); ego.signedInteger(525163000);
    ego.signedInteger(2); ego.signedInteger(133777000);
    ego.signedInteger(3); ego.signedInteger(420);
    ego.signedInteger(4); ego.signedInteger(875);
    ego.signedInteger(5); ego.signedInteger(35);
    ego.signedInteger(6); ego.signedInteger(250);
    ego.signedInteger(7); ego.signedInteger(-125);
    ego.signedInteger(8); ego.signedInteger(1);

    // Mit Längsbeschleunigung aus dem Accelerometer (Rad bremst mit 2,3 m/s²)
    cbor::Writer egoAcceleration;
    egoAcceleration.beginMap(10);
    egoAcceleration.signedInteger(0); egoAcceleration.signedInteger(cborprotocol::ego);
    egoAcceleration.signedInteger(1); egoAcceleration.signedInteger(525163000);
    egoAcceleration.signedInteger(2); egoAcceleration.signedInteger(133777000);
    egoAcceleration.signedInteger(3); egoAcceleration.signedInteger(420);
    egoAcceleration.signedInteger(4); egoAcceleration.signedInteger(875);
    egoAcceleration.signedInteger(5); egoAcceleration.signedInteger(35);
    egoAcceleration.signedInteger(6); egoAcceleration.signedInteger(250);
    egoAcceleration.signedInteger(7); egoAcceleration.signedInteger(-125);
    egoAcceleration.signedInteger(8); egoAcceleration.signedInteger(1);
    egoAcceleration.signedInteger(10); egoAcceleration.signedInteger(-23);

    // Fest eingestellte Position: wie oben, zusätzlich als simuliert gekennzeichnet
    cbor::Writer egoSimulated;
    egoSimulated.beginMap(10);
    egoSimulated.signedInteger(0); egoSimulated.signedInteger(cborprotocol::ego);
    egoSimulated.signedInteger(1); egoSimulated.signedInteger(525163000);
    egoSimulated.signedInteger(2); egoSimulated.signedInteger(133777000);
    egoSimulated.signedInteger(3); egoSimulated.signedInteger(420);
    egoSimulated.signedInteger(4); egoSimulated.signedInteger(875);
    egoSimulated.signedInteger(5); egoSimulated.signedInteger(35);
    egoSimulated.signedInteger(6); egoSimulated.signedInteger(250);
    egoSimulated.signedInteger(7); egoSimulated.signedInteger(-125);
    egoSimulated.signedInteger(8); egoSimulated.signedInteger(1);
    egoSimulated.signedInteger(9); egoSimulated.signedInteger(1);

    // Kreuzungssicht: Rad-Zufahrt mit zwei Signalen (die eigene), Kfz-Zufahrt, Furt
    JunctionReport junction;
    junction.stationId = 1001;
    junction.intersectionId = 100;
    junction.geometryVersion = 7;
    junction.referencePoint = { 52.5163, 13.3777 };
    junction.elements = {
        JunctionElement { JunctionElementKind::cycle, { { 0.0, -10.0 }, { 0.5, -30.0 } },
                          { { Maneuver::left, SignalPhase::red }, { Maneuver::straight, SignalPhase::green } }, true },
        JunctionElement { JunctionElementKind::motor, { { -10.0, -3.0 }, { -30.0, -3.0 } },
                          { { Maneuver::straight, SignalPhase::red } }, false },
        JunctionElement { JunctionElementKind::crosswalk, { { -8.0, 12.0 }, { 8.0, 12.0 } },
                          { { Maneuver::straight, SignalPhase::greenPermissive } }, false },
    };
    SituationSnapshot junctionSnapshot;
    junctionSnapshot.ego.hasFix = true;
    junctionSnapshot.ego.position = { 52.5163, 13.3777 };
    junctionSnapshot.junction = junction;

    // config mit bestellter Kreuzungssicht, wie von der App erzeugt
    cbor::Writer configJunction;
    configJunction.beginMap(3);
    configJunction.signedInteger(0); configJunction.signedInteger(cborprotocol::config);
    configJunction.signedInteger(1); configJunction.signedInteger(static_cast<std::int64_t>(RoadUserRole::cyclist));
    configJunction.signedInteger(2); configJunction.signedInteger(1);

    // Karten-Bestellung wie von der App erzeugt
    cbor::Writer mapOrder;
    mapOrder.beginMap(2);
    mapOrder.signedInteger(0); mapOrder.signedInteger(cborprotocol::maps);
    mapOrder.signedInteger(1);
    mapOrder.beginArray(2);
    mapOrder.beginArray(3);
    mapOrder.text("DE-NW"); mapOrder.unsignedInteger(30239086);
    mapOrder.text("5ca3a173d37965430123456789abcdef0123456789abcdef0123456789abcdef");
    mapOrder.beginArray(3);
    mapOrder.text("LI"); mapOrder.unsignedInteger(228511);
    mapOrder.text("550b5f443745553924421b8f75b81215569d236fc6c5f4846da2a8a3e9d375e2");

    const std::vector<std::uint8_t> psk(32, 0x5A);
    std::vector<std::uint8_t> challenge(16);
    std::iota(challenge.begin(), challenge.end(), static_cast<std::uint8_t>(0));

    return boost::json::object {
        { "status", toHex(statusToCbor(status)) },
        { "statusSimulation", toHex(statusToCbor([status]() mutable { status.simulation = true; return status; }())) },
        { "eventWarning", toHex(eventToCbor(warning)) },
        { "eventYielding", toHex(eventToCbor([warning]() mutable {
            warning.level = ThreatLevel::caution;
            warning.yielding = true;
            return warning;
        }())) },
        { "eventHazard", toHex(eventToCbor(hazard)) },
        { "eventSignalChange", toHex(eventToCbor([]() {
            SituationEvent event;
            event.kind = SituationEventKind::signalChange;
            event.stationId = 910001;
            event.signalToGreen = true;
            event.signalSeconds = 5.0;
            event.signalManeuvers = maneuverBit(Maneuver::left);
            return event;
        }())) },
        { "eventCrossing", toHex(eventToCbor([]() {
            SituationEvent event;
            event.kind = SituationEventKind::crossing;
            event.stationId = 910001;
            event.signalManeuvers = maneuverBit(Maneuver::right);
            event.crossingPedestrians = true;
            return event;
        }())) },
        { "eventWideOncoming", toHex(eventToCbor([]() {
            SituationEvent event;
            event.kind = SituationEventKind::wideOncoming;
            event.stationId = 1001;
            event.stationType = StationType::lightTruck;
            event.distanceMeters = 60.0;
            event.sector = 0;
            event.relativeSector = true;
            event.clock = 12;
            event.widthMeters = 2.4;
            return event;
        }())) },
        { "situation", toHex(situationToCbor(snapshot)) },
        { "situationTrafficLight", toHex(situationToCbor(lightSnapshot)) },
        { "situationCrosswalk", toHex(situationToCbor(crosswalkSnapshot)) },
        { "junction", toHex(junctionToCbor(junction)) },
        { "situationJunction", toHex(situationToCbor(junctionSnapshot)) },
        { "config", toHex(config.release()) },
        { "configJunction", toHex(configJunction.release()) },
        { "mapOrder", toHex(mapOrder.release()) },
        { "statusMaps", toHex(statusToCbor([status]() mutable {
            status.mapOrderSupported = true;
            status.loadedMaps = { "DE-NW-5ca3a173d3796543", "LI-550b5f4437455539" };
            return status;
        }())) },
        // Status mit Firmware des ESP: einmal mit Mindest-App-Version (ab Firmware 0.3), einmal ohne
        { "statusFirmware", toHex(statusToCbor([status]() mutable {
            status.espFirmware = EspFirmware { 0, 3, 0, 1, 42 };
            return status;
        }())) },
        { "statusFirmwareLegacy", toHex(statusToCbor([status]() mutable {
            status.espFirmware = EspFirmware { 0, 2, 0, 1, std::nullopt };
            return status;
        }())) },
        { "ego", toHex(ego.release()) },
        { "egoSimulated", toHex(egoSimulated.release()) },
        { "egoAcceleration", toHex(egoAcceleration.release()) },
        { "hmac", boost::json::object {
            { "psk", toHex(psk) },
            { "challenge", toHex(challenge) },
            { "response", toHex(ChallengeAuthenticator::computeResponse(psk, challenge)) },
        } },
    };
}

const std::string fixturePath = std::string(CITSBIKE_FIXTURE_DIR) + "/protocol-vectors.json";

} // namespace

TEST(ProtocolVectors, EncoderMatchesSharedFixture)
{
    const boost::json::object actual = buildVectors();

    if (std::getenv("CITSBIKE_REGENERATE_VECTORS")) {
        std::ofstream file(fixturePath);
        file << boost::json::serialize(actual) << "\n";
        GTEST_SKIP() << "Fixture neu geschrieben: " << fixturePath;
    }

    std::ifstream file(fixturePath);
    ASSERT_TRUE(file) << "Fixture fehlt: " << fixturePath;
    std::stringstream content;
    content << file.rdbuf();
    const boost::json::value expected = boost::json::parse(content.str());
    EXPECT_EQ(boost::json::value(actual), expected) << "Aktuell: " << boost::json::serialize(actual);
}

TEST(ProtocolVectors, EgoFixtureDecodesOnPiSide)
{
    const std::string hex = std::string(buildVectors().at("ego").as_string());
    std::vector<std::uint8_t> bytes;
    for (std::size_t iFor1 = 0; iFor1 < hex.size(); iFor1 += 2) {
        bytes.push_back(static_cast<std::uint8_t>(std::stoi(hex.substr(iFor1, 2), nullptr, 16)));
    }
    const auto report = parseEgoCbor(bytes);
    ASSERT_TRUE(report.has_value());
    EXPECT_DOUBLE_EQ(report->position.latitudeDeg, 52.5163);
    EXPECT_DOUBLE_EQ(report->ageSeconds, 0.25);
    EXPECT_DOUBLE_EQ(*report->yawRateDegPerSec, -12.5);
    EXPECT_TRUE(report->headingTrusted);
    EXPECT_FALSE(report->simulated);
}

TEST(ProtocolVectors, EgoAccelerationFixtureDecodesOnPiSide)
{
    const std::string hex = std::string(buildVectors().at("egoAcceleration").as_string());
    std::vector<std::uint8_t> bytes;
    for (std::size_t iFor1 = 0; iFor1 < hex.size(); iFor1 += 2) {
        bytes.push_back(static_cast<std::uint8_t>(std::stoi(hex.substr(iFor1, 2), nullptr, 16)));
    }
    const auto report = parseEgoCbor(bytes);
    ASSERT_TRUE(report.has_value());
    ASSERT_TRUE(report->accelerationMps2.has_value());
    EXPECT_DOUBLE_EQ(*report->accelerationMps2, -2.3);
    EXPECT_FALSE(validateEgoReport(*report, {}).has_value());
}

TEST(ProtocolVectors, SimulatedEgoFixtureDecodesOnPiSide)
{
    const std::string hex = std::string(buildVectors().at("egoSimulated").as_string());
    std::vector<std::uint8_t> bytes;
    for (std::size_t iFor1 = 0; iFor1 < hex.size(); iFor1 += 2) {
        bytes.push_back(static_cast<std::uint8_t>(std::stoi(hex.substr(iFor1, 2), nullptr, 16)));
    }
    const auto report = parseEgoCbor(bytes);
    ASSERT_TRUE(report.has_value());
    EXPECT_DOUBLE_EQ(report->position.latitudeDeg, 52.5163);
    EXPECT_TRUE(report->simulated);
}

TEST(ProtocolVectors, ConfigFixtureDecodesOnPiSide)
{
    const std::string hex = std::string(buildVectors().at("config").as_string());
    std::vector<std::uint8_t> bytes;
    for (std::size_t iFor1 = 0; iFor1 < hex.size(); iFor1 += 2) {
        bytes.push_back(static_cast<std::uint8_t>(std::stoi(hex.substr(iFor1, 2), nullptr, 16)));
    }
    const auto message = parseClientCbor(bytes);
    ASSERT_TRUE(message.has_value());
    const auto* config = std::get_if<ClientConfig>(&*message);
    ASSERT_NE(config, nullptr);
    EXPECT_EQ(config->role, RoadUserRole::pedestrian);
}

TEST(ProtocolVectors, ConfigWithJunctionDecodesOnPiSide)
{
    const std::string hex = std::string(buildVectors().at("configJunction").as_string());
    std::vector<std::uint8_t> bytes;
    for (std::size_t iFor1 = 0; iFor1 < hex.size(); iFor1 += 2) {
        bytes.push_back(static_cast<std::uint8_t>(std::stoi(hex.substr(iFor1, 2), nullptr, 16)));
    }
    const auto parsed = parseClientCbor(bytes);
    ASSERT_TRUE(parsed.has_value());
    const auto* config = std::get_if<ClientConfig>(&*parsed);
    ASSERT_NE(config, nullptr);
    EXPECT_EQ(config->role, RoadUserRole::cyclist);
    ASSERT_TRUE(config->junctionView.has_value());
    EXPECT_TRUE(*config->junctionView);
}
