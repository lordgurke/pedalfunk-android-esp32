// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "ble/ble_peripheral.hpp"
#include "collision_assessor.hpp"
#include "gpsd_ego_source.hpp"
#include "situation_tracker.hpp"
#include "traffic_light.hpp"
#include "simulation_control.hpp"
#include "ui_server.hpp"
#include <chrono>
#include <optional>
#include <string>

namespace citsbike
{

enum class LinkSource
{
    // Funkkarte im OCB-Modus (Raw-Socket)
    interface,
    // ESP32-Empfänger am USB (docs/esp32.md)
    serial,
};

enum class PositioningMode
{
    // GNSS-Empfänger (gpsd) bevorzugt, sonst Smartphone
    automatic,
    gpsd,
    phone,
    staticPosition,
};

struct BleConfig
{
    bool enabled = false;
    BleParameters parameters;
    // Leer: $CREDENTIALS_DIRECTORY/ble-psk (systemd LoadCredential=)
    std::string pskFile;
};

struct AppConfig
{
    LinkSource linkSource = LinkSource::interface;
    std::string interfaceName = "its0";
    // USB-Serial/JTAG des ESP32 oder die FIFO von esp-sim
    std::string serialDevice = "/dev/ttyACM0";

    PositioningMode positioningMode = PositioningMode::automatic;
    GpsdParameters gpsd;
    RemoteEgoParameters phone;
    GeoPosition staticPosition;
    std::optional<double> staticHeadingDeg;

    bool useGenerationTime = false;
    CollisionParameters collision;
    TrackerParameters tracker;
    // Rolle beim Start; ein Client (App) kann sie zur Laufzeit umstellen
    RoadUserRole role = RoadUserRole::cyclist;

    UiServerParameters ui;
    BleConfig ble;
    // Offline-Straßenkarte (CBRM) für den Zusatz "an der nächsten Einmündung": eine einzelne Datei und/oder
    // ein Verzeichnis mit einer Datei je Region. Beides leer = aus.
    std::string mapFile;
    std::string mapDirectory;
    // Auftragsdatei für den Lade-Dienst: Hierhin schreibt its-rx die Karten-Bestellung der App. Leer = Bestellungen
    // werden nicht angenommen.
    std::string mapOrderFile;
    // So oft wird nach neuen, geänderten und gelöschten Kartendateien gesehen; 0 = nur auf SIGHUP
    std::chrono::seconds mapRescanInterval { 15 };
    // Szenario-Simulator (docs/simulator.md); ohne Szenario-Verzeichnis aus
    SimulationParameters simulation;
    std::chrono::milliseconds publishInterval { 200 };
    std::chrono::seconds statusInterval { 20 };

    bool verbose = false;
};

/**
 * Liest Kommandozeile und optional eine INI-Datei (--config).
 * Kommandozeilenwerte haben Vorrang.
 *
 * @return nullopt, wenn nur Hilfe ausgegeben wurde
 * @throws std::exception bei ungültiger Konfiguration
 */
std::optional<AppConfig> loadConfig(int argc, const char* const argv[]);

} // namespace citsbike
