// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "simulation_control.hpp"
#include <boost/json.hpp>
#include <algorithm>
#include <fstream>
#include <iostream>
#include <sstream>

namespace citsbike
{

namespace
{

constexpr std::size_t maximumScenarios = 64;
constexpr std::size_t maximumIdLength = 40;
constexpr std::size_t maximumNameLength = 60;
constexpr std::size_t maximumScenarioBytes = 1024 * 1024;
constexpr std::size_t maximumStatusBytes = 4096;
constexpr std::size_t maximumMessageLength = 200;

std::string readLimited(const std::filesystem::path& path, std::size_t limit)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return {};
    }
    std::string content(limit + 1, '\0');
    file.read(content.data(), static_cast<std::streamsize>(content.size()));
    content.resize(static_cast<std::size_t>(file.gcount()));
    return content.size() > limit ? std::string {} : content;
}

std::string trimmed(std::string_view text)
{
    const auto first = text.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) {
        return {};
    }
    const auto last = text.find_last_not_of(" \t\r");
    return std::string(text.substr(first, last - first + 1));
}

/**
 * Wert der Zeile "name: …" auf oberster Ebene; Anführungszeichen und Kommentar am Ende fallen weg
 */
std::string scenarioName(const std::string& content)
{
    std::istringstream lines(content);
    std::string line;
    while (std::getline(lines, line)) {
        if (line.rfind("name:", 0) != 0) {
            continue;
        }
        std::string value = trimmed(std::string_view(line).substr(5));
        if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') && value.find(value.front(), 1) != std::string::npos) {
            value = value.substr(1, value.find(value.front(), 1) - 1);
        } else if (const auto comment = value.find(" #"); comment != std::string::npos) {
            value = trimmed(std::string_view(value).substr(0, comment));
        }
        return value.substr(0, maximumNameLength);
    }
    return {};
}

std::string stringField(const boost::json::object& object, const char* key, std::size_t limit)
{
    const boost::json::value* value = object.if_contains(key);
    if (!value || !value->is_string()) {
        return {};
    }
    return std::string(value->get_string().subview(0, limit));
}

} // namespace

bool isValidScenarioId(std::string_view id)
{
    return !id.empty() && id.size() <= maximumIdLength
        && std::all_of(id.begin(), id.end(), [](unsigned char character) {
               return std::isalnum(character) || character == '-' || character == '_';
           });
}

std::vector<ScenarioEntry> scanScenarios(const std::filesystem::path& directory)
{
    std::vector<ScenarioEntry> scenarios;
    std::error_code errorCode;
    for (std::filesystem::directory_iterator entry(directory, errorCode), end; !errorCode && entry != end; entry.increment(errorCode)) {
        const std::filesystem::path& path = entry->path();
        if (path.extension() != ".yml" || !entry->is_regular_file(errorCode)) {
            continue;
        }
        const std::string id = path.stem().string();
        if (!isValidScenarioId(id)) {
            continue;
        }
        const std::string name = scenarioName(readLimited(path, maximumScenarioBytes));
        scenarios.push_back(ScenarioEntry { id, name.empty() ? id : name });
        if (scenarios.size() >= maximumScenarios) {
            break;
        }
    }
    std::sort(scenarios.begin(), scenarios.end(), [](const ScenarioEntry& a, const ScenarioEntry& b) {
        return a.name != b.name ? a.name < b.name : a.id < b.id;
    });
    return scenarios;
}

void applySimulationStatus(std::string_view json, SimulationState& state)
{
    state.state = "idle";
    state.id.clear();
    state.name.clear();
    state.message.clear();

    boost::system::error_code errorCode;
    const boost::json::value parsed = boost::json::parse(json, errorCode);
    if (errorCode || !parsed.is_object()) {
        return;
    }
    const boost::json::object& object = parsed.get_object();
    const std::string reported = stringField(object, "state", 16);
    if (reported != "starting" && reported != "running" && reported != "error") {
        return;
    }
    const std::string id = stringField(object, "id", maximumIdLength);
    if (!isValidScenarioId(id)) {
        return;
    }
    state.state = reported;
    state.id = id;
    state.name = stringField(object, "name", maximumNameLength);
    state.message = stringField(object, "message", maximumMessageLength);
}

std::string simulationToJson(const SimulationState& state)
{
    boost::json::array scenarios;
    for (const ScenarioEntry& scenario : state.scenarios) {
        scenarios.push_back(boost::json::object { { "id", scenario.id }, { "name", scenario.name } });
    }
    return boost::json::serialize(boost::json::object {
        { "type", "simulation" },
        { "scenarios", std::move(scenarios) },
        { "state", state.state },
        { "id", state.id },
        { "name", state.name },
        { "message", state.message },
    });
}

SimulationControl::SimulationControl(boost::asio::io_context& ioContext, const SimulationParameters& parameters) :
    parameters_(parameters),
    timer_(ioContext)
{
    refresh();
    schedule();
}

void SimulationControl::schedule()
{
    timer_.expires_after(std::chrono::seconds(1));
    timer_.async_wait([this](const boost::system::error_code& errorCode) {
        if (errorCode) {
            return;
        }
        refresh();
        schedule();
    });
}

void SimulationControl::refresh()
{
    SimulationState current;
    current.scenarios = scanScenarios(parameters_.scenarioDirectory);
    applySimulationStatus(readLimited(parameters_.controlDirectory / "status.json", maximumStatusBytes), current);
    if (current == state_) {
        return;
    }
    if (current.state != state_.state || current.id != state_.id) {
        std::cout << "Simulation: " << current.state << (current.id.empty() ? "" : " (" + current.id + ")")
                  << (current.message.empty() ? "" : " – " + current.message) << "\n";
    }
    state_ = std::move(current);
    if (listener_) {
        listener_();
    }
}

bool SimulationControl::writeRequest(const std::string& request)
{
    // Direkt schreiben und schließen: Darauf wartet der Szenario-Dienst (systemd PathChanged)
    std::ofstream file(parameters_.controlDirectory / "request", std::ios::trunc);
    file << request << "\n";
    file.close();
    if (!file) {
        std::cerr << "Simulation: Auftrag nicht schreibbar (" << (parameters_.controlDirectory / "request").string() << ")\n";
        return false;
    }
    return true;
}

bool SimulationControl::start(const std::string& id)
{
    const bool known = std::any_of(state_.scenarios.begin(), state_.scenarios.end(),
        [&id](const ScenarioEntry& scenario) { return scenario.id == id; });
    return known && writeRequest("start " + id);
}

bool SimulationControl::stop()
{
    return writeRequest("stop");
}

} // namespace citsbike
