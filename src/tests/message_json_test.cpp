// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "message_json.hpp"
#include <boost/json.hpp>
#include <gtest/gtest.h>
#include <cmath>
#include <string>

using namespace citsbike;

TEST(MessageJson, ParsesEgoReport)
{
    const auto message = parseClientMessage(R"({"type":"ego","lat":52.5,"lon":13.4,"speed":4.2,"heading":87,"accuracy":3.5,"ageMs":250})");
    const auto* report = std::get_if<EgoReport>(&message);
    ASSERT_NE(report, nullptr);
    EXPECT_DOUBLE_EQ(report->position.latitudeDeg, 52.5);
    EXPECT_DOUBLE_EQ(report->position.longitudeDeg, 13.4);
    EXPECT_DOUBLE_EQ(*report->speedMps, 4.2);
    EXPECT_DOUBLE_EQ(*report->headingDeg, 87.0);
    EXPECT_DOUBLE_EQ(*report->accuracyMeters, 3.5);
    EXPECT_DOUBLE_EQ(report->ageSeconds, 0.25);
}

TEST(MessageJson, EgoReportOptionalFieldsAndNulls)
{
    const auto message = parseClientMessage(R"({"type":"ego","lat":52.5,"lon":13.4,"heading":null,"ageMs":0})");
    const auto* report = std::get_if<EgoReport>(&message);
    ASSERT_NE(report, nullptr);
    EXPECT_FALSE(report->speedMps.has_value());
    EXPECT_FALSE(report->headingDeg.has_value());
}

TEST(MessageJson, EgoReportWithWrongTypeFailsValidation)
{
    const auto message = parseClientMessage(R"({"type":"ego","lat":"52.5","lon":13.4,"ageMs":0})");
    const auto* report = std::get_if<EgoReport>(&message);
    ASSERT_NE(report, nullptr);
    EXPECT_TRUE(std::isnan(report->position.latitudeDeg));
    EXPECT_EQ(validateEgoReport(*report, {}), "latitude");
}

TEST(MessageJson, RejectsInvalidMessages)
{
    EXPECT_TRUE(std::holds_alternative<ClientMessageError>(parseClientMessage("kein json")));
    EXPECT_TRUE(std::holds_alternative<ClientMessageError>(parseClientMessage("[1,2]")));
    EXPECT_TRUE(std::holds_alternative<ClientMessageError>(parseClientMessage(R"({"type":"unbekannt"})")));
    EXPECT_TRUE(std::holds_alternative<ClientMessageError>(parseClientMessage(R"({"type":"ego","lat":1})")));
    EXPECT_TRUE(std::holds_alternative<ClientMessageError>(parseClientMessage(R"({"type":"subscribe","live":"ja"})")));
    EXPECT_TRUE(std::holds_alternative<ClientMessageError>(parseClientMessage(std::string(2000, ' '))));
}

TEST(MessageJson, ParsesSubscribe)
{
    const auto message = parseClientMessage(R"({"type":"subscribe","live":false})");
    const auto* subscribe = std::get_if<SubscribeRequest>(&message);
    ASSERT_NE(subscribe, nullptr);
    EXPECT_FALSE(subscribe->live);
}

TEST(MessageJson, SerializesEventsAndStatus)
{
    SituationEvent event;
    event.kind = SituationEventKind::warningStart;
    event.level = ThreatLevel::danger;
    event.stationId = 1004;
    event.stationType = StationType::heavyTruck;
    event.sector = 2;
    event.relativeSector = true;
    event.timeToConflict = 2.94;

    const std::string eventJson = eventToJson(event);
    EXPECT_NE(eventJson.find(R"("kind":"warning-start")"), std::string::npos);
    EXPECT_NE(eventJson.find(R"("stationType":"heavyTruck")"), std::string::npos);
    EXPECT_NE(eventJson.find(R"("sector":2)"), std::string::npos);
    EXPECT_NE(eventJson.find(R"("timeToConflict":2.9)"), std::string::npos);
    EXPECT_EQ(eventJson.find("causeCode"), std::string::npos);

    ReceiverStatus status;
    status.egoSource = EgoSourceKind::phone;
    status.egoFix = true;
    const std::string helloJson = helloToJson(status);
    EXPECT_NE(helloJson.find(R"("type":"hello")"), std::string::npos);
    EXPECT_NE(helloJson.find(R"("egoSource":"phone")"), std::string::npos);
    EXPECT_NE(helloJson.find(R"("version":2)"), std::string::npos);
    EXPECT_NE(statusToJson(status).find(R"("type":"status")"), std::string::npos);
}

TEST(MessageJson, SituationCarriesTrafficLight)
{
    SituationSnapshot snapshot;
    ReceiverStatistics statistics;
    statistics.spatemCount = 42;
    EXPECT_NE(situationToJson(snapshot, statistics).find(R"("trafficLight":null)"), std::string::npos);

    TrafficLightReport trafficLight;
    trafficLight.stationId = 1001001;
    trafficLight.distanceMeters = 57.26;
    trafficLight.signalReports = {
        { Maneuver::left, SignalPhase::redAmber },
        { Maneuver::straight, SignalPhase::greenPermissive, RemainingTime { 12.34, true } },
    };
    snapshot.trafficLight = trafficLight;

    const std::string json = situationToJson(snapshot, statistics);
    EXPECT_NE(json.find(R"("trafficLight":{"stationId":1001001,"kind":"approach","distance":5.7E1,"signals":[)"), std::string::npos) << json;
    EXPECT_NE(json.find(R"({"maneuver":"left","state":"red-amber"})"), std::string::npos);
    EXPECT_NE(json.find(R"({"maneuver":"straight","state":"green-permissive","remaining":1.23E1,"minimum":true})"), std::string::npos) << json;
    EXPECT_NE(json.find(R"("spatem":42)"), std::string::npos);
}

TEST(MessageJson, ObjectCarriesVehicleSignals)
{
    SituationSnapshot snapshot;
    ObjectReport object;
    object.stationId = 1001;
    object.accelerationMps2 = -1.26;
    object.brakePedal = true;
    object.rightIndicator = true;
    snapshot.objects.push_back(object);

    const std::string json = situationToJson(snapshot, {});
    EXPECT_NE(json.find(R"("acceleration":-1.3E0,"brake":true,"gas":false,"reversing":false,"indicatorLeft":false,"indicatorRight":true)"),
              std::string::npos) << json;
}

TEST(MessageJson, ObjectCarriesPredictedPath)
{
    SituationSnapshot snapshot;
    ObjectReport object;
    object.stationId = 1001;
    object.predictedPath = { { 0.0, 0.0 }, { 4.52, 12.24 } };
    snapshot.objects.push_back(object);
    ObjectReport without;
    without.stationId = 1002;
    snapshot.objects.push_back(without);

    const std::string json = situationToJson(snapshot, {});
    EXPECT_NE(json.find(R"("path":[[0E0,0E0],[4.5E0,1.22E1]])"), std::string::npos) << json;
    // Ohne Weg steht dort null, nicht ein leeres Feld
    EXPECT_NE(json.find(R"("path":null)"), std::string::npos) << json;
}

TEST(MessageJson, ParsesYawRateAndTrustedHeading)
{
    const auto message = parseClientMessage(
        R"({"type":"ego","lat":52.5,"lon":13.4,"ageMs":100,"heading":90,"yawRate":-12.5,"headingTrusted":true})");
    const auto* report = std::get_if<EgoReport>(&message);
    ASSERT_NE(report, nullptr);
    EXPECT_DOUBLE_EQ(*report->yawRateDegPerSec, -12.5);
    EXPECT_TRUE(report->headingTrusted);

    // Ohne die Felder: wie bisher. Ein falscher Typ zählt nicht als "verlässlich".
    const auto plain = parseClientMessage(R"({"type":"ego","lat":52.5,"lon":13.4,"ageMs":100,"headingTrusted":"yes"})");
    const auto* plainReport = std::get_if<EgoReport>(&plain);
    ASSERT_NE(plainReport, nullptr);
    EXPECT_FALSE(plainReport->yawRateDegPerSec.has_value());
    EXPECT_FALSE(plainReport->headingTrusted);
    EXPECT_FALSE(plainReport->simulated);
}

TEST(MessageJson, ParsesSimulatedEgo)
{
    const auto message = parseClientMessage(R"({"type":"ego","lat":52.5,"lon":13.4,"ageMs":0,"simulated":true})");
    const auto* report = std::get_if<EgoReport>(&message);
    ASSERT_NE(report, nullptr);
    EXPECT_TRUE(report->simulated);

    // Ein falscher Typ zählt nicht als "simuliert" – sonst ließe sich das GNSS am Pi versehentlich übersteuern
    const auto wrongType = parseClientMessage(R"({"type":"ego","lat":52.5,"lon":13.4,"ageMs":0,"simulated":1})");
    const auto* wrongTypeReport = std::get_if<EgoReport>(&wrongType);
    ASSERT_NE(wrongTypeReport, nullptr);
    EXPECT_FALSE(wrongTypeReport->simulated);
}

TEST(MessageJson, ParsesClientConfigAndReportsRole)
{
    const auto pairing = parseClientMessage(R"({"type":"pairing","action":"forget"})");
    const auto* pairingRequest = std::get_if<PairingRequest>(&pairing);
    ASSERT_NE(pairingRequest, nullptr);
    EXPECT_EQ(pairingRequest->action, PairingRequest::Action::forget);
    EXPECT_TRUE(std::holds_alternative<PairingRequest>(parseClientMessage(R"({"type":"pairing","action":"open"})")));
    for (const char* invalid : { R"({"type":"pairing"})", R"({"type":"pairing","action":"reset"})", R"({"type":"pairing","action":1})" }) {
        EXPECT_TRUE(std::holds_alternative<ClientMessageError>(parseClientMessage(invalid))) << invalid;
    }
    EXPECT_EQ(pairingToJson(PairingState { 1, 0, 97 }), R"({"type":"pairing","bonded":1,"connected":0,"openSeconds":97})");

    const auto simulation = parseClientMessage(R"({"type":"simulation","action":"start","id":"kreisverkehr-gpx"})");
    const auto* simulationRequest = std::get_if<SimulationRequest>(&simulation);
    ASSERT_NE(simulationRequest, nullptr);
    EXPECT_EQ(simulationRequest->action, SimulationRequest::Action::start);
    EXPECT_EQ(simulationRequest->id, "kreisverkehr-gpx");
    EXPECT_TRUE(std::holds_alternative<SimulationRequest>(parseClientMessage(R"({"type":"simulation","action":"stop"})")));
    for (const char* invalid : { R"({"type":"simulation"})", R"({"type":"simulation","action":"start"})",
                                 R"({"type":"simulation","action":"start","id":"../etc/passwd"})",
                                 R"({"type":"simulation","action":"start","id":"a b"})",
                                 R"({"type":"simulation","action":"start","id":7})",
                                 R"({"type":"simulation","action":"pause","id":"x"})" }) {
        EXPECT_TRUE(std::holds_alternative<ClientMessageError>(parseClientMessage(invalid))) << invalid;
    }

    const auto message = parseClientMessage(R"({"type":"config","role":"pedestrian"})");
    const auto* config = std::get_if<ClientConfig>(&message);
    ASSERT_NE(config, nullptr);
    EXPECT_EQ(config->role, RoadUserRole::pedestrian);

    for (const char* invalid : { R"({"type":"config","role":"tank"})", R"({"type":"config","role":2})", R"({"type":"config"})" }) {
        EXPECT_TRUE(std::holds_alternative<ClientMessageError>(parseClientMessage(invalid))) << invalid;
    }

    ReceiverStatus status;
    status.role = RoadUserRole::car;
    EXPECT_NE(statusToJson(status).find(R"("role":"car")"), std::string::npos);

    SituationSnapshot snapshot;
    TrafficLightReport crosswalk;
    crosswalk.crosswalk = true;
    snapshot.trafficLight = crosswalk;
    EXPECT_NE(situationToJson(snapshot, {}).find(R"("kind":"crosswalk")"), std::string::npos);
}

TEST(MessageJson, SignalCarriesPedestrianFlagOnlyWhenSet)
{
    SituationSnapshot snapshot;
    TrafficLightReport trafficLight;
    trafficLight.signalReports = {
        { Maneuver::left, SignalPhase::greenPermissive, std::nullopt, true },
        { Maneuver::straight, SignalPhase::green },
    };
    snapshot.trafficLight = trafficLight;
    const std::string json = situationToJson(snapshot, {});
    EXPECT_NE(json.find(R"({"maneuver":"left","state":"green-permissive","pedestrians":true})"), std::string::npos) << json;
    EXPECT_NE(json.find(R"({"maneuver":"straight","state":"green"})"), std::string::npos) << json;
}

TEST(MessageJson, EventCarriesJunctionOnlyWhenKnown)
{
    SituationEvent event;
    event.kind = SituationEventKind::warningStart;
    EXPECT_EQ(eventToJson(event).find("junction"), std::string::npos);
    event.junction = 1;
    EXPECT_NE(eventToJson(event).find(R"("junction":"merge")"), std::string::npos);
    event.junction = 2;
    EXPECT_NE(eventToJson(event).find(R"("junction":"crossing")"), std::string::npos);
}

TEST(MessageJson, SituationCarriesWholeJunction)
{
    SituationSnapshot snapshot;
    EXPECT_NE(situationToJson(snapshot, {}).find(R"("junction":null)"), std::string::npos);

    JunctionReport junction;
    junction.stationId = 1001;
    junction.geometryVersion = 7;
    junction.referencePoint = { 52.5163, 13.3777 };
    junction.elements = {
        JunctionElement { JunctionElementKind::cycle, { { 0.0, -10.0 }, { 0.5, -30.0 } },
                          { { Maneuver::left, SignalPhase::red }, { Maneuver::straight, SignalPhase::green } }, true },
    };
    snapshot.junction = junction;

    const boost::json::value parsed = boost::json::parse(situationToJson(snapshot, {}));
    const boost::json::object& json = parsed.at("junction").as_object();
    EXPECT_EQ(json.at("stationId").as_int64(), 1001);
    EXPECT_EQ(json.at("version").as_int64(), 7);
    EXPECT_DOUBLE_EQ(json.at("lat").as_double(), 52.5163);
    const boost::json::object& element = json.at("elements").as_array().at(0).as_object();
    EXPECT_EQ(element.at("kind").as_string(), "cycle");
    EXPECT_TRUE(element.at("own").as_bool());
    // Meter nach Osten und Norden ab dem Referenzpunkt
    EXPECT_DOUBLE_EQ(element.at("points").as_array().at(1).as_array().at(0).as_double(), 0.5);
    EXPECT_DOUBLE_EQ(element.at("points").as_array().at(1).as_array().at(1).as_double(), -30.0);
    const boost::json::array& signalStates = element.at("signals").as_array();
    ASSERT_EQ(signalStates.size(), 2u);
    EXPECT_EQ(signalStates.at(0).as_object().at("maneuver").as_string(), "left");
    EXPECT_EQ(signalStates.at(0).as_object().at("state").as_string(), "red");
    EXPECT_EQ(signalStates.at(1).as_object().at("state").as_string(), "green");
}

TEST(MessageJson, ConfigMayOrderJunctionView)
{
    const auto plain = parseClientMessage(R"({"type":"config","role":"car"})");
    EXPECT_FALSE(std::get<ClientConfig>(plain).junctionView.has_value());
    const auto ordered = parseClientMessage(R"({"type":"config","role":"car","junction":true})");
    EXPECT_EQ(std::get<ClientConfig>(ordered).junctionView, std::optional<bool>(true));
    const auto wrongType = parseClientMessage(R"({"type":"config","role":"car","junction":"yes"})");
    EXPECT_FALSE(std::get<ClientConfig>(wrongType).junctionView.has_value());
}

TEST(MessageJson, CrossingEventNamesWhoCrossesAndWhere)
{
    SituationEvent event;
    event.kind = SituationEventKind::crossing;
    event.stationId = 910001;
    event.signalManeuvers = maneuverBit(Maneuver::right);
    event.crossingPedestrians = true;

    const boost::json::object json = boost::json::parse(eventToJson(event)).as_object();
    EXPECT_EQ(json.at("kind").as_string(), "crossing");
    ASSERT_EQ(json.at("who").as_array().size(), 1u);
    EXPECT_EQ(json.at("who").as_array().at(0).as_string(), "pedestrians");
    ASSERT_EQ(json.at("maneuvers").as_array().size(), 1u);
    EXPECT_EQ(json.at("maneuvers").as_array().at(0).as_string(), "right");
    EXPECT_FALSE(json.contains("to"));
}

TEST(MessageJson, StatusListsPacketsPerBtpPort)
{
    ReceiverStatus status;
    status.statistics.btpPorts = { { 2001, 12 }, { 2018, 3 } };
    status.statistics.btpOtherPorts = 1;

    const boost::json::object stats = boost::json::parse(statusToJson(status)).at("stats").as_object();
    EXPECT_EQ(stats.at("ports").as_object().at("2001").as_int64(), 12);
    EXPECT_EQ(stats.at("ports").as_object().at("2018").as_int64(), 3);
    EXPECT_EQ(stats.at("otherPorts").as_int64(), 1);
    // Die bisherigen Zähler bleiben
    EXPECT_TRUE(stats.contains("cam"));

    // Im Lagebild (fünfmal pro Sekunde) steht die Liste nicht
    const boost::json::object situationStats =
        boost::json::parse(situationToJson(SituationSnapshot {}, status.statistics)).at("stats").as_object();
    EXPECT_FALSE(situationStats.contains("ports"));
}
