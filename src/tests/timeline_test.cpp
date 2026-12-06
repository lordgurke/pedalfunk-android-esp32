// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "../its-sim/timeline.hpp"
#include <gtest/gtest.h>
#include <string>

using namespace citsbike;

namespace
{

const char* validTimeline = R"({"version":1,"name":"Test","duration":10.0,
    "ego":{"interval":0.2,"samples":[[51.0,7.0,5.0,0.0,0.0],[51.00001,7.0,5.0,1.5,-2.0]]},
    "vehicles":[{"stationId":900001,"stationType":5,"emergency":false,"length":4.6,"width":1.85,"start":2.0,"interval":0.1,
                 "samples":[[51.0,7.001,90.0,8.0,-2.0,3.5,1,0],[51.0,7.00101,91.0,7.8,-2.0,3.5,1,0]]}]})";

std::string replaced(std::string text, const std::string& from, const std::string& to)
{
    const auto position = text.find(from);
    EXPECT_NE(position, std::string::npos) << from;
    return text.replace(position, from.size(), to);
}

} // namespace

TEST(Timeline, ParsesEgoAndVehicles)
{
    const Timeline timeline = parseTimeline(validTimeline);
    EXPECT_EQ(timeline.name, "Test");
    EXPECT_DOUBLE_EQ(timeline.durationSeconds, 10.0);
    ASSERT_EQ(timeline.ego.size(), 2u);
    EXPECT_DOUBLE_EQ(timeline.ego[1].headingDeg, 1.5);
    ASSERT_EQ(timeline.vehicles.size(), 1u);
    const TimelineVehicle& vehicle = timeline.vehicles[0];
    EXPECT_EQ(vehicle.stationId, 900001u);
    EXPECT_EQ(vehicle.stationType, 5);
    EXPECT_TRUE(vehicle.samples[0].brakePedal);
    EXPECT_FALSE(vehicle.samples[0].gasPedal);
    EXPECT_DOUBLE_EQ(vehicle.samples[0].accelerationMps2, -2.0);
    EXPECT_DOUBLE_EQ(vehicle.samples[0].yawRateDegPerSec, 3.5);
}

TEST(Timeline, LooksUpStatesByScenarioTime)
{
    const Timeline timeline = parseTimeline(validTimeline);
    EXPECT_DOUBLE_EQ(timeline.egoAt(0.0)->headingDeg, 0.0);
    EXPECT_DOUBLE_EQ(timeline.egoAt(0.25)->headingDeg, 1.5);
    // Nach dem letzten Sample bleibt das Rad dort stehen
    EXPECT_DOUBLE_EQ(timeline.egoAt(9.0)->headingDeg, 1.5);
    EXPECT_EQ(timeline.egoAt(-1.0), nullptr);

    const TimelineVehicle& vehicle = timeline.vehicles[0];
    // Das Fahrzeug existiert nur zwischen Start und Ende seiner Samples
    EXPECT_EQ(vehicle.at(1.9), nullptr);
    ASSERT_NE(vehicle.at(2.0), nullptr);
    EXPECT_DOUBLE_EQ(vehicle.at(2.05)->headingDeg, 90.0);
    EXPECT_DOUBLE_EQ(vehicle.at(2.15)->headingDeg, 91.0);
    EXPECT_EQ(vehicle.at(2.2), nullptr);
}

TEST(Timeline, RejectsBrokenInput)
{
    const std::string valid = validTimeline;
    for (const std::string& broken : {
             std::string("kein json"),
             std::string("[]"),
             replaced(valid, "\"version\":1", "\"version\":2"),
             replaced(valid, "\"duration\":10.0", "\"duration\":-1"),
             replaced(valid, "[51.0,7.0,5.0,0.0,0.0]", "[91.0,7.0,5.0,0.0,0.0]"),
             replaced(valid, "[51.0,7.0,5.0,0.0,0.0]", "[51.0,7.0,5.0,0.0]"),
             replaced(valid, "[51.0,7.0,5.0,0.0,0.0]", "[51.0,7.0,\"schnell\",0.0,0.0]"),
             replaced(valid, "\"interval\":0.2", "\"interval\":0"),
             replaced(valid, "\"stationType\":5", "\"stationType\":999"),
             replaced(valid, "\"emergency\":false", "\"emergency\":0"),
             replaced(valid, "[51.0,7.001,90.0,8.0,-2.0,3.5,1,0]", "[51.0,7.001,90.0,800.0,-2.0,3.5,1,0]"),
             replaced(valid, "\"name\":\"Test\"", "\"name\":7") }) {
        EXPECT_THROW(parseTimeline(broken), std::runtime_error) << broken.substr(0, 60);
    }
    EXPECT_THROW(loadTimeline("/nicht/vorhanden.json"), std::runtime_error);
}

namespace
{

const char* timelineWithLight = R"({"version":1,"name":"Ampel","duration":60.0,
    "ego":{"interval":0.2,"samples":[[51.0,7.0,5.0,0.0,0.0]]},"vehicles":[],
    "trafficLights":[{"stationId":910001,"intersectionId":1,"position":[51.001,7.0],"heading":0.0,
        "maneuvers":["straight","right"],"countdown":"exact","offset":18.0,
        "cycle":[["green",20.0],["amber",3.0],["red",30.0],["red-amber",1.0]]}]})";

} // namespace

TEST(Timeline, ParsesTrafficLights)
{
    const Timeline timeline = parseTimeline(timelineWithLight);
    ASSERT_EQ(timeline.trafficLights.size(), 1u);
    const TimelineTrafficLight& light = timeline.trafficLights[0];
    EXPECT_EQ(light.stationId, 910001u);
    EXPECT_EQ(light.intersectionId, 1);
    EXPECT_EQ(light.maneuvers, timelineManeuverStraight | timelineManeuverRight);
    EXPECT_EQ(light.countdown, TimelineCountdown::exact);
    ASSERT_EQ(light.cycle.size(), 4u);
    EXPECT_EQ(light.cycle[3].signal, TimelineSignal::redAmber);
    // Zeitleisten ohne Ampeln bleiben gültig
    EXPECT_TRUE(parseTimeline(validTimeline).trafficLights.empty());
}

TEST(Timeline, TrafficLightRunsThroughItsCycle)
{
    const TimelineTrafficLight light = parseTimeline(timelineWithLight).trafficLights[0];
    // Beginn bei Sekunde 18 des Umlaufs: noch 2 s Grün
    EXPECT_EQ(light.at(0.0).signal, TimelineSignal::green);
    EXPECT_DOUBLE_EQ(light.at(0.0).remainingSeconds, 2.0);
    EXPECT_EQ(light.at(2.5).signal, TimelineSignal::amber);
    EXPECT_DOUBLE_EQ(light.at(2.5).remainingSeconds, 2.5);
    EXPECT_EQ(light.at(5.0).signal, TimelineSignal::red);
    EXPECT_DOUBLE_EQ(light.at(5.0).remainingSeconds, 30.0);
    EXPECT_EQ(light.at(35.5).signal, TimelineSignal::redAmber);
    // Nach 54 s beginnt der Umlauf von vorn
    EXPECT_EQ(light.at(36.0).signal, TimelineSignal::green);
    EXPECT_DOUBLE_EQ(light.at(36.0 + 54.0).remainingSeconds, 20.0);
}

TEST(Timeline, RejectsBrokenTrafficLights)
{
    const std::string valid = timelineWithLight;
    for (const std::string& broken : {
             replaced(valid, "[\"green\",20.0]", "[\"blau\",20.0]"),
             replaced(valid, "[\"green\",20.0]", "[\"green\",0.0]"),
             replaced(valid, "\"countdown\":\"exact\"", "\"countdown\":\"gefühlt\""),
             replaced(valid, "[\"straight\",\"right\"]", "[]"),
             replaced(valid, "[\"straight\",\"right\"]", "[\"rückwärts\"]"),
             replaced(valid, "\"heading\":0.0", "\"heading\":400.0"),
             replaced(valid, "\"intersectionId\":1", "\"intersectionId\":0") }) {
        EXPECT_THROW(parseTimeline(broken), std::runtime_error) << broken.substr(200, 80);
    }
}

TEST(Timeline, ReadsIndicatorsWhenPresent)
{
    const std::string valid = validTimeline;
    // Ohne Blinker-Spalte: aus
    EXPECT_FALSE(parseTimeline(valid).vehicles[0].samples[0].rightIndicator);
    const Timeline timeline = parseTimeline(replaced(valid, "[51.0,7.001,90.0,8.0,-2.0,3.5,1,0]", "[51.0,7.001,90.0,8.0,-2.0,3.5,1,0,2]"));
    EXPECT_TRUE(timeline.vehicles[0].samples[0].rightIndicator);
    EXPECT_FALSE(timeline.vehicles[0].samples[0].leftIndicator);
    EXPECT_THROW(parseTimeline(replaced(valid, "[51.0,7.001,90.0,8.0,-2.0,3.5,1,0]", "[51.0,7.001,90.0,8.0,-2.0,3.5,1,0,7]")), std::runtime_error);
    EXPECT_THROW(parseTimeline(replaced(valid, "[51.0,7.001,90.0,8.0,-2.0,3.5,1,0]", "[51.0,7.001,90.0,8.0,-2.0,3.5,1,0,2,0]")), std::runtime_error);
}
