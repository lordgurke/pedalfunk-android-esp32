// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "app_config.hpp"
#include <boost/program_options.hpp>
#include <cctype>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace citsbike
{

namespace po = boost::program_options;

namespace
{

void requireRange(const char* name, double value, double minimum, double maximum)
{
    if (!(value >= minimum && value <= maximum)) {
        throw std::invalid_argument(std::string("Wert außerhalb des gültigen Bereichs: ") + name);
    }
}

} // namespace

std::optional<AppConfig> loadConfig(int argc, const char* const argv[])
{
    AppConfig config;
    std::string configFile;
    std::string positioning;
    std::string linkSource;
    std::string role;
    double staticHeading = -1.0;
    unsigned uiPort = config.ui.listenPort;
    std::string scenarioDirectory;
    std::string controlDirectory = config.simulation.controlDirectory.string();
    unsigned publishIntervalMs = static_cast<unsigned>(config.publishInterval.count());
    unsigned statusIntervalSeconds = static_cast<unsigned>(config.statusInterval.count());
    unsigned mapRescanSeconds = static_cast<unsigned>(config.mapRescanInterval.count());
    unsigned pairingWindowSeconds = static_cast<unsigned>(config.ble.parameters.pairingWindow.count());
    std::string documentRoot = config.ui.documentRoot.string();

    po::options_description generic("Allgemein");
    generic.add_options()
        ("help,h", "Hilfe anzeigen")
        ("config,c", po::value(&configFile), "INI-Konfigurationsdatei")
        ("verbose,v", po::bool_switch(&config.verbose), "Ausführliche Ausgabe")
        ("ble-open-pairing", po::bool_switch(&config.ble.parameters.forcePairing),
            "BLE-Kopplungsfenster öffnen, auch wenn schon ein Gerät gekoppelt ist");

    po::options_description settings("Einstellungen (auch in der INI-Datei, Sektion.Schlüssel)");
    settings.add_options()
        ("link.source", po::value(&linkSource)->default_value("interface"),
            "interface (Funkkarte im OCB-Modus) | serial (ESP32-Empfänger am USB)")
        ("link.interface", po::value(&config.interfaceName)->default_value(config.interfaceName),
            "Netzwerk-Interface im OCB-Modus (ath9k, per udev its0)")
        ("link.device", po::value(&config.serialDevice)->default_value(config.serialDevice),
            "Serielle Schnittstelle des ESP32 (oder FIFO von esp-sim)")
        ("positioning.source", po::value(&positioning)->default_value("auto"),
            "auto (gpsd bevorzugt, sonst Smartphone) | gpsd | phone | static")
        ("positioning.gpsd-host", po::value(&config.gpsd.host)->default_value(config.gpsd.host), "gpsd-Host")
        ("positioning.gpsd-port", po::value(&config.gpsd.port)->default_value(config.gpsd.port), "gpsd-Port")
        ("positioning.min-speed-for-course", po::value(&config.gpsd.minimumSpeedForCourseMps)->default_value(config.gpsd.minimumSpeedForCourseMps),
            "Mindestgeschwindigkeit [m/s], ab der der GNSS-Kurs übernommen wird")
        ("positioning.fix-timeout", po::value(&config.gpsd.fixTimeoutSeconds)->default_value(config.gpsd.fixTimeoutSeconds),
            "Fix gilt nach so vielen Sekunden ohne Update als verloren")
        ("positioning.static-latitude", po::value(&config.staticPosition.latitudeDeg)->default_value(0.0), "Breite (static)")
        ("positioning.static-longitude", po::value(&config.staticPosition.longitudeDeg)->default_value(0.0), "Länge (static)")
        ("positioning.static-heading", po::value(&staticHeading)->default_value(-1.0), "Blickrichtung (static), <0 = unbekannt")
        ("phone.max-rate", po::value(&config.phone.maxRateHz)->default_value(config.phone.maxRateHz),
            "Maximale Rate der Smartphone-Positionsmeldungen [Hz]")
        ("phone.max-age", po::value(&config.phone.limits.maxAgeSeconds)->default_value(config.phone.limits.maxAgeSeconds),
            "Smartphone-Position verwerfen, wenn älter als [s]")
        ("phone.max-accuracy", po::value(&config.phone.limits.maxAccuracyMeters)->default_value(config.phone.limits.maxAccuracyMeters),
            "Smartphone-Position verwerfen, wenn ungenauer als [m]")
        ("phone.fix-timeout", po::value(&config.phone.fixTimeoutSeconds)->default_value(config.phone.fixTimeoutSeconds),
            "Smartphone-Fix gilt ohne neue Meldung nach so vielen Sekunden als verloren")
        ("receiver.use-generation-time", po::value(&config.useGenerationTime)->default_value(false),
            "Latenz aus generationDeltaTime berechnen (nur mit PPS-synchroner Uhr sinnvoll)")
        ("collision.horizon", po::value(&config.collision.horizonSeconds)->default_value(config.collision.horizonSeconds), "Prädiktionshorizont [s]")
        ("collision.step", po::value(&config.collision.stepSeconds)->default_value(config.collision.stepSeconds), "Prädiktionsschritt [s]")
        ("collision.danger-distance", po::value(&config.collision.dangerDistance)->default_value(config.collision.dangerDistance), "Abstand Stufe 'danger' [m]")
        ("collision.danger-time", po::value(&config.collision.dangerTimeSeconds)->default_value(config.collision.dangerTimeSeconds), "Zeit Stufe 'danger' [s]")
        ("collision.caution-distance", po::value(&config.collision.cautionDistance)->default_value(config.collision.cautionDistance), "Abstand Stufe 'caution' [m]")
        ("collision.caution-time", po::value(&config.collision.cautionTimeSeconds)->default_value(config.collision.cautionTimeSeconds), "Zeit Stufe 'caution' [s]")
        ("collision.minimum-approach", po::value(&config.collision.minimumApproach)->default_value(config.collision.minimumApproach), "Mindestannäherung [m]")
        ("tracker.max-object-age", po::value(&config.tracker.maxObjectAgeSeconds)->default_value(config.tracker.maxObjectAgeSeconds), "Objekt verwerfen nach [s] ohne CAM")
        ("tracker.hold-time", po::value(&config.tracker.holdTimeSeconds)->default_value(config.tracker.holdTimeSeconds), "Warnstufe mindestens halten [s]")
        ("tracker.ego-min-speed", po::value(&config.tracker.egoMinSpeedMps)->default_value(config.tracker.egoMinSpeedMps), "Darunter gilt das Rad als stehend [m/s]")
        ("tracker.object-max-range", po::value(&config.tracker.objectMaxRangeMeters)->default_value(config.tracker.objectMaxRangeMeters), "Objekte bis [m] anzeigen")
        ("tracker.parallel-tolerance", po::value(&config.tracker.parallelToleranceDeg)->default_value(config.tracker.parallelToleranceDeg), "Parallelverkehr bis zu dieser Kursabweichung [Grad] warnt nur mit Blinker/Drehung (0 = aus)")
        ("tracker.indicator-distance", po::value(&config.tracker.indicatorWarningDistanceMeters)->default_value(config.tracker.indicatorWarningDistanceMeters), "Blinker zum Rad hin warnt bis zu diesem Abstand [m]")
        ("traffic-lights.role", po::value(&role)->default_value("cyclist"), "Rolle für die Ampelauswahl: cyclist | car | pedestrian (die App kann sie umstellen)")
        ("map.file", po::value(&config.mapFile)->default_value(""), "Straßenkarte (.cbrm) für \"an der nächsten Einmündung\"; leer = aus")
        ("map.directory", po::value(&config.mapDirectory)->default_value(""), "Verzeichnis mit Straßenkarten (*.cbrm, je Region eine); leer = aus")
        ("map.order-file", po::value(&config.mapOrderFile)->default_value(""), "Auftragsdatei für den Karten-Lade-Dienst; leer = keine Bestellungen der App annehmen")
        ("map.rescan-interval", po::value(&mapRescanSeconds)->default_value(mapRescanSeconds), "Kartendateien alle [s] neu einlesen, 0 = nur auf SIGHUP")
        ("simulation.scenario-directory", po::value(&scenarioDirectory)->default_value(""), "Szenarien des Simulators (*.yml); leer = aus")
        ("simulation.control-directory", po::value(&controlDirectory)->default_value(controlDirectory), "Übergabe an den Szenario-Dienst")
        ("tracker.event-max-range", po::value(&config.tracker.eventMaxRangeMeters)->default_value(config.tracker.eventMaxRangeMeters), "DENM-Ereignisse bis [m] anzeigen")
        ("ui.listen-address", po::value(&config.ui.listenAddress)->default_value(config.ui.listenAddress), "HTTP/WebSocket-Bind-Adresse")
        ("ui.listen-port", po::value(&uiPort)->default_value(uiPort), "HTTP/WebSocket-Port")
        ("ui.document-root", po::value(&documentRoot)->default_value(documentRoot), "Verzeichnis mit index.html/app.js/style.css")
        ("ui.publish-interval", po::value(&publishIntervalMs)->default_value(publishIntervalMs), "Aktualisierungsintervall [ms]")
        ("ble.enabled", po::value(&config.ble.enabled)->default_value(config.ble.enabled), "Bluetooth-LE-Anbindung für die App")
        ("ble.adapter", po::value(&config.ble.parameters.adapter)->default_value(config.ble.parameters.adapter), "BlueZ-Adapter")
        ("ble.name", po::value(&config.ble.parameters.localName)->default_value(config.ble.parameters.localName), "Name im Advertising")
        ("ble.pairing-window", po::value(&pairingWindowSeconds)->default_value(pairingWindowSeconds), "Kopplungsfenster nach dem Start [s]")
        ("ble.psk-file", po::value(&config.ble.pskFile), "PSK (Hex); leer = $CREDENTIALS_DIRECTORY/ble-psk")
        ("ui.status-interval", po::value(&statusIntervalSeconds)->default_value(statusIntervalSeconds), "Lebenszeichen-Intervall [s]");

    po::options_description all;
    all.add(generic).add(settings);

    po::variables_map variables;
    po::store(po::parse_command_line(argc, argv, all), variables);
    if (variables.count("config")) {
        const auto& path = variables["config"].as<std::string>();
        std::ifstream stream(path);
        if (!stream) {
            throw std::runtime_error("Konfigurationsdatei nicht lesbar: " + path);
        }
        po::store(po::parse_config_file(stream, settings), variables);
    }
    po::notify(variables);

    if (variables.count("help")) {
        std::cout << "its-rx – C-ITS-Empfänger mit Kollisionswarnung\n\n" << all << "\n";
        return std::nullopt;
    }

    if (linkSource == "interface") {
        config.linkSource = LinkSource::interface;
    } else if (linkSource == "serial") {
        config.linkSource = LinkSource::serial;
    } else {
        throw std::invalid_argument("link.source muss 'interface' oder 'serial' sein");
    }

    if (positioning == "auto") {
        config.positioningMode = PositioningMode::automatic;
    } else if (positioning == "phone") {
        config.positioningMode = PositioningMode::phone;
    } else if (positioning == "gpsd") {
        config.positioningMode = PositioningMode::gpsd;
    } else if (positioning == "static") {
        config.positioningMode = PositioningMode::staticPosition;
        requireRange("positioning.static-latitude", config.staticPosition.latitudeDeg, -90.0, 90.0);
        requireRange("positioning.static-longitude", config.staticPosition.longitudeDeg, -180.0, 180.0);
        if (staticHeading >= 0.0) {
            requireRange("positioning.static-heading", staticHeading, 0.0, 360.0);
            config.staticHeadingDeg = staticHeading;
        }
    } else {
        throw std::invalid_argument("positioning.source muss 'auto', 'gpsd', 'phone' oder 'static' sein");
    }

    if (const auto parsedRole = roadUserRoleFromKey(role)) {
        config.role = *parsedRole;
    } else {
        throw std::invalid_argument("traffic-lights.role muss 'cyclist', 'car' oder 'pedestrian' sein");
    }

    requireRange("collision.horizon", config.collision.horizonSeconds, 0.5, 30.0);
    requireRange("collision.step", config.collision.stepSeconds, 0.01, 1.0);
    requireRange("ui.listen-port", uiPort, 1, 65535);
    requireRange("ui.publish-interval", publishIntervalMs, 50, 5000);
    requireRange("ui.status-interval", statusIntervalSeconds, 1, 300);
    requireRange("map.rescan-interval", mapRescanSeconds, 0, 3600);
    // Der Name steht in einem Advertising-Paket von 31 Byte, neben Typ und Länge
    if (config.ble.parameters.localName.empty() || config.ble.parameters.localName.size() > 26) {
        throw std::invalid_argument("ble.name: 1 bis 26 Zeichen");
    }
    requireRange("ble.pairing-window", pairingWindowSeconds, 10, 3600);
    requireRange("phone.max-rate", config.phone.maxRateHz, 0.5, 50.0);
    requireRange("phone.max-age", config.phone.limits.maxAgeSeconds, 0.1, 30.0);
    requireRange("phone.max-accuracy", config.phone.limits.maxAccuracyMeters, 1.0, 1000.0);
    requireRange("phone.fix-timeout", config.phone.fixTimeoutSeconds, 0.5, 60.0);

    config.ui.listenPort = static_cast<std::uint16_t>(uiPort);
    config.simulation.scenarioDirectory = scenarioDirectory;
    config.simulation.controlDirectory = controlDirectory;
    config.ui.documentRoot = documentRoot;
    config.publishInterval = std::chrono::milliseconds(publishIntervalMs);
    config.statusInterval = std::chrono::seconds(statusIntervalSeconds);
    config.mapRescanInterval = std::chrono::seconds(mapRescanSeconds);
    config.ble.parameters.pairingWindow = std::chrono::seconds(pairingWindowSeconds);
    // Adapter-Name landet in einem D-Bus-Pfad
    for (const char character : config.ble.parameters.adapter) {
        if (!std::isalnum(static_cast<unsigned char>(character))) {
            throw std::invalid_argument("ble.adapter: nur Buchstaben/Ziffern erlaubt (z.B. hci0)");
        }
    }
    config.phone.minimumSpeedForCourseMps = config.gpsd.minimumSpeedForCourseMps;

    return config;
}

} // namespace citsbike
