// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "cam_sender.hpp"
#include "cbor.hpp"
#include "collision_assessor.hpp"
#include "ego_source.hpp"
#include "esp_link.hpp"
#include "its_transmitter.hpp"
#include "receiver_statistics.hpp"
#include "situation_publisher.hpp"
#include "situation_tracker.hpp"
#include "traffic_light.hpp"
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <thread>

namespace citsbike
{

struct ReceiverEngineSettings
{
    PublisherSettings publisher;
    TrackerParameters tracker;
    CollisionParameters collision;
    RemoteEgoParameters phone;
    // Rolle bis zur ersten Einstellung des Clients
    RoadUserRole role = RoadUserRole::cyclist;
    bool useGenerationTime = false;
    /*
     * true: Positionen aus dem Strom (Typ 0x11) gelten als eigene Position – nur für die Wiedergabe
     * eines Mitschnitts. Der ESP sendet keine; im Fahrbetrieb muss das aus bleiben, sonst könnte eine
     * fremde Position die Bewertung bestimmen.
     */
    bool replayPositionsFromStream = false;
    // Einzelne Karte und Verzeichnis mit Regionskarten (CBRM), beides leer = ohne Karte.
    // Neu eingelesen wird nur auf rescanMaps().
    std::filesystem::path mapFile;
    std::filesystem::path mapDirectory;
    /*
     * true: Die Engine kann eigene CAMs erzeugen und gibt sie als espWrite-Nachrichten heraus
     * (docs/senden.md). Ob tatsächlich gesendet wird, entscheidet danach die Einstellung des
     * Clients und zuletzt die Firmware – beide stehen auf "nein", bis sie ausdrücklich
     * umgestellt werden.
     */
    bool transmitAvailable = false;
    CamSenderLimits camSender;
};

/**
 * Zähler und Zustand für die Debug-Seite
 */
struct EngineDiagnostics
{
    std::optional<UsbStatusRecord> espStatus;
    // Alter des letzten Status in Sekunden
    std::optional<double> espStatusAgeSeconds;
    bool radioUp = false;
    EspLinkStatistics link;
    ReceiverStatistics receiver;
    // Nur wenn die Engine zum Senden eingerichtet ist
    std::optional<CamSenderStatistics> camSender;
    std::optional<ItsTransmitterStatistics> transmitter;
    // Was der Client eingestellt hat; was der ESP daraus macht, steht in espStatus
    bool transmitRequested = false;
};

/**
 * Empfangsweg und Bewertung von its-rx für die App (docs/plan-esp32.md, Stufe 2): USB-Strom des
 * ESP32 hinein, dieselben CBOR-Nachrichten heraus, die its-rx per BLE schickt. Die Position kommt
 * als ego-Nachricht vom Client.
 *
 * Alles läuft in einem eigenen Thread. Die öffentlichen Methoden sind threadsicher und kehren bis auf
 * diagnostics() sofort zurück; der Rückruf kommt aus dem Thread der Engine.
 */
class ReceiverEngine
{
public:
    using MessageHandler = std::function<void(const cbor::Bytes&)>;

    ReceiverEngine(const ReceiverEngineSettings& settings, MessageHandler handler);
    ~ReceiverEngine();

    ReceiverEngine(const ReceiverEngine&) = delete;
    ReceiverEngine& operator=(const ReceiverEngine&) = delete;

    /**
     * Bytes, wie sie vom USB kommen – in beliebigen Stücken
     */
    void feedUsb(std::span<const std::uint8_t> bytes);

    /**
     * Vollständige Nachricht des Clients: Position, Einstellungen (Karten-Bestellungen werden ignoriert)
     */
    void receiveClientMessage(std::span<const std::uint8_t> message);

    /**
     * Kartenverzeichnis neu einlesen (neue, geänderte oder gelöschte Regionen)
     */
    void rescanMaps();

    /**
     * Wartet auf den Thread der Engine – nicht aus dem Rückruf aufrufen
     *
     * @return nullopt, wenn die Engine nicht rechtzeitig antwortet
     */
    std::optional<EngineDiagnostics> diagnostics(std::chrono::milliseconds timeout = std::chrono::seconds(1));

private:
    class Core;

    void run();

    boost::asio::io_context ioContext_;
    std::unique_ptr<Core> core_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> workGuard_;
    std::thread thread_;
};

} // namespace citsbike
