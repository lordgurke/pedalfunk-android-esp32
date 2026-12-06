// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <boost/asio/io_context.hpp>
#include <boost/asio/steady_timer.hpp>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace citsbike
{

struct SimulationParameters
{
    // Szenario-Dateien (*.yml), siehe docs/simulator.md; leer = Simulation aus
    std::filesystem::path scenarioDirectory;
    // Übergabe an den Szenario-Dienst: its-rx schreibt "request", der Dienst "status.json"
    std::filesystem::path controlDirectory = "/run/its-scenario";
};

struct ScenarioEntry
{
    // Dateiname ohne Endung
    std::string id;
    // "name:" aus der Datei, sonst die id
    std::string name;

    bool operator==(const ScenarioEntry&) const = default;
};

struct SimulationState
{
    std::vector<ScenarioEntry> scenarios;
    // "idle", "starting", "running" oder "error" – was der Szenario-Dienst zuletzt gemeldet hat
    std::string state = "idle";
    std::string id;
    std::string name;
    std::string message;

    bool operator==(const SimulationState&) const = default;

    // Ab dem Start-Auftrag gilt nur noch die simulierte Position
    bool active() const { return state == "starting" || state == "running"; }
};

/**
 * Nur Buchstaben, Ziffern, "-" und "_": Die id landet in einem Dateinamen und in einem Auftrag an einen Root-Dienst
 */
bool isValidScenarioId(std::string_view id);

/**
 * Szenarien im Verzeichnis, nach Namen sortiert. Gelesen wird nur die Zeile "name:" – die Dateien selbst
 * prüft der Szenario-Übersetzer beim Start.
 */
std::vector<ScenarioEntry> scanScenarios(const std::filesystem::path& directory);

/**
 * Meldung des Szenario-Dienstes übernehmen; unlesbare Angaben ergeben "idle"
 */
void applySimulationStatus(std::string_view json, SimulationState& state);

std::string simulationToJson(const SimulationState& state);

/**
 * Szenario-Auswahl an der Anzeige des Pi.
 *
 * its-rx startet selbst nichts: Es schreibt einen Auftrag in eine Datei, ein systemd-Dienst mit den nötigen
 * Rechten übersetzt das Szenario und spielt es ab (deploy/systemd/its-scenario*.service). Dessen Zustand
 * liest its-rx einmal pro Sekunde zurück.
 */
class SimulationControl
{
public:
    SimulationControl(boost::asio::io_context& ioContext, const SimulationParameters& parameters);

    const SimulationState& state() const { return state_; }

    /**
     * @return false, wenn es das Szenario nicht gibt oder der Auftrag nicht geschrieben werden konnte
     */
    bool start(const std::string& id);
    bool stop();

    // Wird bei jeder Änderung von Liste oder Zustand aufgerufen
    void setListener(std::function<void()> listener) { listener_ = std::move(listener); }

private:
    void schedule();
    void refresh();
    bool writeRequest(const std::string& request);

    SimulationParameters parameters_;
    boost::asio::steady_timer timer_;
    SimulationState state_;
    std::function<void()> listener_;
};

} // namespace citsbike
