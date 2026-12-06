// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "../its-rx/simulation_control.hpp"
#include <gtest/gtest.h>
#include <filesystem>
#include <fstream>

using namespace citsbike;

namespace
{

class SimulationControlTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        root_ = std::filesystem::temp_directory_path() / ("citsbike-sim-test-" + std::to_string(::getpid()));
        std::filesystem::remove_all(root_);
        std::filesystem::create_directories(root_ / "scenarios");
        std::filesystem::create_directories(root_ / "control");
    }

    void TearDown() override
    {
        std::filesystem::remove_all(root_);
    }

    void write(const std::string& relativePath, const std::string& content)
    {
        std::ofstream(root_ / relativePath) << content;
    }

    std::string read(const std::string& relativePath)
    {
        std::ifstream file(root_ / relativePath);
        return std::string(std::istreambuf_iterator<char>(file), {});
    }

    std::filesystem::path root_;
};

} // namespace

TEST(SimulationScenario, AcceptsOnlyPlainIds)
{
    EXPECT_TRUE(isValidScenarioId("kreisverkehr-gpx_2"));
    for (const char* invalid : { "", "../etc", "a b", "a/b", "name.yml", "ä", "x;reboot", "0123456789012345678901234567890123456789x" }) {
        EXPECT_FALSE(isValidScenarioId(invalid)) << invalid;
    }
}

TEST_F(SimulationControlTest, ListsScenariosWithTheirNames)
{
    write("scenarios/kreisverkehr.yml", "# Kommentar\nname: Kreisverkehr mit Ausfahrt   # lokal\ntrack: fahrt.gpx\n");
    write("scenarios/ampel.yml", "name: \"Ampel: Rot\"\n");
    write("scenarios/ohne-namen.yml", "track: fahrt.gpx\n");
    write("scenarios/fahrt.gpx", "<gpx/>");
    write("scenarios/böse name.yml", "name: X\n");
    std::filesystem::create_directories(root_ / "scenarios" / "ordner.yml");

    const auto scenarios = scanScenarios(root_ / "scenarios");
    ASSERT_EQ(scenarios.size(), 3u);
    EXPECT_EQ(scenarios[0], (ScenarioEntry { "ampel", "Ampel: Rot" }));
    EXPECT_EQ(scenarios[1], (ScenarioEntry { "kreisverkehr", "Kreisverkehr mit Ausfahrt" }));
    EXPECT_EQ(scenarios[2], (ScenarioEntry { "ohne-namen", "ohne-namen" }));
    EXPECT_TRUE(scanScenarios(root_ / "gibt-es-nicht").empty());
}

TEST(SimulationStatus, ReadsWhatTheServiceReports)
{
    SimulationState state;
    applySimulationStatus(R"({"state":"running","id":"kreisverkehr","name":"Kreisverkehr","message":""})", state);
    EXPECT_EQ(state.state, "running");
    EXPECT_EQ(state.id, "kreisverkehr");
    EXPECT_TRUE(state.active());

    applySimulationStatus(R"({"state":"error","id":"ampel","name":"Ampel","message":"GPX-Datei nicht lesbar"})", state);
    EXPECT_EQ(state.state, "error");
    EXPECT_EQ(state.message, "GPX-Datei nicht lesbar");
    EXPECT_FALSE(state.active());

    // Unlesbares, Unbekanntes und Abwesendes heißt: es läuft nichts
    for (const char* broken : { "", "kein json", "[]", R"({"state":"explodiert","id":"x"})", R"({"state":"running","id":"../x"})",
                                R"({"state":"running"})", R"({"state":7,"id":"x"})" }) {
        applySimulationStatus(broken, state);
        EXPECT_EQ(state.state, "idle") << broken;
        EXPECT_TRUE(state.id.empty()) << broken;
    }
}

TEST_F(SimulationControlTest, WritesRequestsOnlyForKnownScenarios)
{
    write("scenarios/ampel.yml", "name: Ampel\n");
    boost::asio::io_context ioContext;
    SimulationControl control(ioContext, SimulationParameters { root_ / "scenarios", root_ / "control" });
    ASSERT_EQ(control.state().scenarios.size(), 1u);

    EXPECT_FALSE(control.start("gibt-es-nicht"));
    EXPECT_FALSE(control.start("../ampel"));
    EXPECT_FALSE(std::filesystem::exists(root_ / "control" / "request"));

    EXPECT_TRUE(control.start("ampel"));
    EXPECT_EQ(read("control/request"), "start ampel\n");
    EXPECT_TRUE(control.stop());
    EXPECT_EQ(read("control/request"), "stop\n");
}

TEST_F(SimulationControlTest, ReportsStateAsJson)
{
    write("scenarios/ampel.yml", "name: Ampel\n");
    write("control/status.json", R"({"state":"running","id":"ampel","name":"Ampel","message":""})");
    boost::asio::io_context ioContext;
    SimulationControl control(ioContext, SimulationParameters { root_ / "scenarios", root_ / "control" });
    EXPECT_EQ(simulationToJson(control.state()),
        R"({"type":"simulation","scenarios":[{"id":"ampel","name":"Ampel"}],"state":"running","id":"ampel","name":"Ampel","message":""})");
}
