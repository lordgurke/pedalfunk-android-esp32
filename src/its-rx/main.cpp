// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "app_config.hpp"
#include "ble/ble_transport.hpp"
#include "challenge_auth.hpp"
#include "gpsd_ego_source.hpp"
#include "its_receiver.hpp"
#include "junction_advisor.hpp"
#include "map_order_json.hpp"
#include "receiver_wiring.hpp"
#include "road_map_reloader.hpp"
#include "rx_only_link.hpp"
#include "serial_esp_reader.hpp"
#include "situation_publisher.hpp"
#include "situation_tracker.hpp"
#include "time_trigger.hpp"
#include "traffic_light_tracker.hpp"
#include "ui_server.hpp"
#include "websocket_sink.hpp"
#include <boost/asio/io_context.hpp>
#include <boost/asio/signal_set.hpp>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace citsbike;

namespace
{

/**
 * Hält die Positionsquellen je nach Konfiguration.
 * active zeigt auf die Quelle, die Tracker und GN-Router verwenden.
 */
struct EgoSources
{
    std::unique_ptr<GpsdEgoSource> gpsd;
    std::unique_ptr<RemoteEgoSource> phone;
    std::unique_ptr<StaticEgoSource> fixed;
    std::unique_ptr<SelectingEgoSource> selecting;
    EgoSource* active = nullptr;
};

EgoSources createEgoSources(const AppConfig& config, boost::asio::io_context& ioContext, const vanetza::Runtime& runtime)
{
    EgoSources sources;
    switch (config.positioningMode) {
        case PositioningMode::automatic:
            sources.gpsd = std::make_unique<GpsdEgoSource>(ioContext, runtime, config.gpsd);
            sources.phone = std::make_unique<RemoteEgoSource>(runtime, config.phone);
            sources.selecting = std::make_unique<SelectingEgoSource>(std::vector<EgoSource*> { sources.gpsd.get(), sources.phone.get() });
            sources.active = sources.selecting.get();
            break;
        case PositioningMode::gpsd:
            sources.gpsd = std::make_unique<GpsdEgoSource>(ioContext, runtime, config.gpsd);
            sources.active = sources.gpsd.get();
            break;
        case PositioningMode::phone:
            sources.phone = std::make_unique<RemoteEgoSource>(runtime, config.phone);
            sources.active = sources.phone.get();
            break;
        case PositioningMode::staticPosition:
            sources.fixed = std::make_unique<StaticEgoSource>(runtime, config.staticPosition, config.staticHeadingDeg);
            sources.active = sources.fixed.get();
            break;
    }
    return sources;
}

/**
 * Schreibt die Bestellung dorthin, wo der Lade-Dienst sie abholt. Der holt die Karten selbst aus dem Netz –
 * its-rx bleibt ohne Netzrechte und liest nur das Kartenverzeichnis.
 */
void writeMapOrder(const std::filesystem::path& target, const MapOrder& order, bool verbose)
{
    // Erst vollständig schreiben, dann umbenennen: Der Lade-Dienst sieht nie eine halbe Datei
    const std::filesystem::path temporary = target.string() + ".part";
    {
        std::ofstream output(temporary, std::ios::trunc);
        output << mapOrderToJson(order) << "\n";
        if (!output) {
            std::cerr << "Karten-Bestellung nicht speicherbar: " << temporary.string() << "\n";
            return;
        }
    }
    std::error_code errorCode;
    std::filesystem::rename(temporary, target, errorCode);
    if (errorCode) {
        std::cerr << "Karten-Bestellung nicht speicherbar: " << errorCode.message() << "\n";
        return;
    }
    if (verbose) {
        std::cout << "Karten-Bestellung: " << order.regions.size() << " Region(en)\n";
    }
}

/**
 * PSK aus Datei oder systemd-Credential laden
 */
std::vector<std::uint8_t> loadBlePsk(const BleConfig& config)
{
    std::string path = config.pskFile;
    if (path.empty()) {
        const char* credentials = std::getenv("CREDENTIALS_DIRECTORY");
        if (!credentials) {
            throw std::runtime_error("BLE aktiv, aber weder ble.psk-file noch systemd-Credential ble-psk vorhanden");
        }
        path = std::string(credentials) + "/ble-psk";
    }
    return loadPskFile(path);
}

} // namespace

int main(int argc, const char* argv[])
{
    // Unter systemd ist stdout kein Terminal und würde blockweise gepuffert – Meldungen sofort ins Journal
    std::cout << std::unitbuf;

    std::optional<AppConfig> config;
    try {
        config = loadConfig(argc, argv);
    } catch (const std::exception& exception) {
        std::cerr << "Konfigurationsfehler: " << exception.what() << "\n";
        return 2;
    }
    if (!config) {
        return 0;
    }

    try {
        boost::asio::io_context ioContext;
        TimeTrigger trigger(ioContext);

        EgoSources egoSources = createEgoSources(*config, ioContext, trigger.runtime());

        // Funkkarte oder ESP32 am USB – der Empfangsweg dahinter ist derselbe
        std::unique_ptr<RxOnlyLink> interfaceLink;
        std::unique_ptr<EspLink> espLink;
        std::unique_ptr<SerialEspReader> espReader;
        FrameLink* link = nullptr;
        if (config->linkSource == LinkSource::serial) {
            espLink = std::make_unique<EspLink>();
            espLink->setStatusListener([](const UsbStatusRecord& status) {
                std::cout << "ESP: Firmware " << static_cast<int>(status.firmwareMajor) << "."
                          << static_cast<int>(status.firmwareMinor) << "." << static_cast<int>(status.firmwarePatch)
                          << ", Protokoll " << static_cast<int>(status.protocolVersion) << ", " << status.channelMhz
                          << " MHz, Funk " << (status.radioReady ? "bereit" : "nicht bereit");
                if (status.minimumAppVersionCode) {
                    std::cout << ", App ab versionCode " << *status.minimumAppVersionCode;
                }
                std::cout << "\n";
            });
            espReader = std::make_unique<SerialEspReader>(ioContext, config->serialDevice, *espLink);
            link = espLink.get();
        } else {
            interfaceLink = std::make_unique<RxOnlyLink>(ioContext, config->interfaceName);
            link = interfaceLink.get();
        }
        ItsReceiver receiver(trigger, *link, *egoSources.active, config->useGenerationTime);
        SituationTracker tracker(config->tracker, config->collision);
        TrafficLightTracker trafficLights;
        trafficLights.setRole(config->role);

        const bool verbose = config->verbose;
        forwardObservations(receiver, tracker, trafficLights, verbose);

        /*
         * Straßenkarte ist optional: ohne sie (oder mit kaputter Datei) läuft alles außer dem, was die Karte braucht.
         * Ist eine Datei oder ein Verzeichnis eingestellt, wird alles verdrahtet, auch wenn noch keine Karte
         * daliegt: Sie kann im Betrieb dazukommen, wechseln oder verschwinden (RoadMapReloader).
         */
        std::unique_ptr<RoadMapSet> roadMaps;
        std::unique_ptr<RoadMapReloader> roadMapReloader;
        std::unique_ptr<JunctionAdvisor> junctionAdvisor;
        if (!config->mapFile.empty() || !config->mapDirectory.empty()) {
            roadMaps = std::make_unique<RoadMapSet>(config->mapFile, config->mapDirectory);
            roadMapReloader = std::make_unique<RoadMapReloader>(ioContext, *roadMaps, config->mapRescanInterval);
            junctionAdvisor = std::make_unique<JunctionAdvisor>(*roadMaps);
            useRoadMap(tracker, trafficLights, *junctionAdvisor, config->role);
        }

        PublisherSettings publisherSettings;
        publisherSettings.publishInterval = config->publishInterval;
        publisherSettings.statusInterval = config->statusInterval;
        publisherSettings.verbose = verbose;
        SituationPublisher publisher(ioContext, publisherSettings, tracker, trafficLights, *egoSources.active,
                                     egoSources.phone.get(), receiver, junctionAdvisor.get(), roadMaps.get());
        if (espLink) {
            publisher.setEspFirmwareProvider([&link = *espLink] { return espFirmwareOf(link); });
        }
        if (!config->mapOrderFile.empty()) {
            publisher.setMapOrderHandler([target = std::filesystem::path(config->mapOrderFile), verbose](const MapOrder& order) {
                writeMapOrder(target, order, verbose);
            });
        }

        UiServer uiServer(ioContext, config->ui);
        WebSocketSink webSocketSink(uiServer, publisher, verbose);
        publisher.addSink(webSocketSink);

        // Szenario-Auswahl am Display: nur, wenn ein Szenario-Verzeichnis eingerichtet ist
        std::unique_ptr<SimulationControl> simulationControl;
        if (!config->simulation.scenarioDirectory.empty()) {
            simulationControl = std::make_unique<SimulationControl>(ioContext, config->simulation);
            webSocketSink.setSimulationControl(*simulationControl);
            publisher.setSimulationActive(simulationControl->state().active());
            simulationControl->setListener([&publisher, &webSocketSink, control = simulationControl.get()] {
                publisher.setSimulationActive(control->state().active());
                webSocketSink.simulationChanged();
            });
            std::cout << "Simulation: " << simulationControl->state().scenarios.size() << " Szenario/Szenarien in "
                      << config->simulation.scenarioDirectory.string() << "\n";
        }

        std::unique_ptr<BleTransport> bleTransport;
        if (config->ble.enabled) {
            bleTransport = std::make_unique<BleTransport>(ioContext, sdbus::createSystemBusConnection(), publisher,
                                                          config->ble.parameters, loadBlePsk(config->ble), true, verbose);
            publisher.addSink(*bleTransport);
            webSocketSink.setPairingControl(*bleTransport);
        }

        boost::asio::signal_set signals(ioContext, SIGINT, SIGTERM);
        signals.async_wait([&ioContext](const boost::system::error_code&, int) { ioContext.stop(); });

        // systemctl reload its-rx: Karten sofort neu einlesen (ohne Karte bleibt SIGHUP unbehandelt wie bisher)
        std::optional<boost::asio::signal_set> reloadSignal;
        std::function<void()> waitForReload;
        if (roadMapReloader) {
            reloadSignal.emplace(ioContext, SIGHUP);
            waitForReload = [&] {
                reloadSignal->async_wait([&](const boost::system::error_code& errorCode, int) {
                    if (!errorCode) {
                        roadMapReloader->rescan();
                        waitForReload();
                    }
                });
            };
            waitForReload();
        }

        const std::string source = config->linkSource == LinkSource::serial ? "ESP32 an " + config->serialDevice
                                                                             : config->interfaceName;
        std::cout << "its-rx empfängt auf " << source << " (nur RX), WebSocket auf "
                  << config->ui.listenAddress << ":" << config->ui.listenPort << "/ws\n";
        ioContext.run();
    } catch (const std::exception& exception) {
        std::cerr << "Abbruch: " << exception.what() << "\n";
        return 1;
    }

    return 0;
}
