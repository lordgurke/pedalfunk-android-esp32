// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "receiver_engine.hpp"
#include "cbor_client_session.hpp"
#include "esp_link.hpp"
#include "its_receiver.hpp"
#include "junction_advisor.hpp"
#include "message_cbor.hpp"
#include "receiver_wiring.hpp"
#include "road_map_reloader.hpp"
#include "road_map_set.hpp"
#include "time_trigger.hpp"
#include "traffic_light_tracker.hpp"
#include <boost/asio/post.hpp>
#include <exception>
#include <future>
#include <iostream>
#include <memory>
#include <optional>
#include <utility>
#include <random>
#include <vector>

namespace citsbike
{

/**
 * Alles, was im Thread der Engine lebt. Zugleich Senke des Publishers: Ereignisse, Status und
 * Lagebild gehen als CBOR an den Rückruf.
 */
class ReceiverEngine::Core : public SituationSink
{
public:
    Core(boost::asio::io_context& ioContext, const ReceiverEngineSettings& settings, MessageHandler handler) :
        handler_(std::move(handler)),
        trigger_(ioContext),
        phone_(trigger_.runtime(), settings.phone),
        receiver_(trigger_, link_, phone_, settings.useGenerationTime),
        tracker_(settings.tracker, settings.collision)
    {
        trafficLights_.setRole(settings.role);
        forwardObservations(receiver_, tracker_, trafficLights_, false);
        if (settings.replayPositionsFromStream) {
            // Wiedergabe: Die Position steckt im Mitschnitt selbst, es gibt kein Smartphone, das sie schickt
            link_.setCapturePositionListener([this](const UsbPositionRecord& record) {
                phone_.update(toEgoReport(record), SteadyClock::now());
            });
        }
        if (!settings.mapFile.empty() || !settings.mapDirectory.empty()) {
            roadMaps_ = std::make_unique<RoadMapSet>(settings.mapFile, settings.mapDirectory);
            // Kein regelmäßiger Durchlauf: Die App sagt Bescheid, wenn sich Karten ändern
            roadMapReloader_ = std::make_unique<RoadMapReloader>(ioContext, *roadMaps_, std::chrono::seconds(0));
            junctionAdvisor_ = std::make_unique<JunctionAdvisor>(*roadMaps_);
            useRoadMap(tracker_, trafficLights_, *junctionAdvisor_, settings.role);
        }
        publisher_.emplace(ioContext, settings.publisher, tracker_, trafficLights_, phone_, &phone_, receiver_,
                           junctionAdvisor_.get(), roadMaps_.get());
        publisher_->setEspFirmwareProvider([this] { return espFirmwareOf(link_); });
        if (settings.transmitAvailable) {
            startTransmitter(settings);
        }
        session_.emplace(*publisher_);
        publisher_->addSink(*this);
    }

    /**
     * Baut den Sendeweg auf: Positionsmeldung -> CamSender -> ItsTransmitter -> espWrite an die App.
     *
     * Die eigene Kennung ist ein Pseudonym, das bei jedem Start der Engine neu gezogen wird. Eine
     * gerätefeste Kennung wäre ein Tracker für den eigenen Fahrer, denn die CAMs gehen unsigniert
     * und im Klartext raus (docs/senden.md).
     */
    void startTransmitter(const ReceiverEngineSettings& settings)
    {
        camSenderLimits_ = settings.camSender;
        useRoleForTransmit(settings.role);

        publisher_->setAcceptedEgoListener([this](const EgoReport& report) {
            if (!transmitRequested_ || !camSender_ || !transmitter_) {
                return;
            }
            if (const auto state = camSender_->update(report, SteadyClock::now())) {
                transmitter_->sendCam(*state);
            }
        });
        publisher_->setConfigListener([this](const ClientConfig& config) {
            applyTransmitConfig(config);
        });
        // Die Kanalauslastung des ESP speist die Ratensteuerung von DCC
        link_.setStatusListener([this](const UsbStatusRecord& status) {
            if (transmitter_ && status.transmit) {
                transmitter_->updateChannelLoad(status.transmit->channelBusyPermille, 1000);
            }
        });
    }

    /**
     * Legt Sender und Kennung für eine Rolle an.
     *
     * Die Kennung ist ein Pseudonym, das hier neu gezogen wird – auch bei einem Rollenwechsel.
     * Eine gleichbleibende Kennung wäre ein Tracker für den eigenen Fahrer, denn die CAMs gehen
     * unsigniert und im Klartext raus (docs/senden.md). Und ein Objekt, das vom Rad zum Auto wird,
     * wäre für Empfänger ohnehin nicht zu deuten.
     */
    void useRoleForTransmit(RoadUserRole role)
    {
        std::random_device device;
        std::uniform_int_distribution<std::uint32_t> distribution(1, 0xFFFFFFFE);
        const std::uint32_t stationId = distribution(device);
        const StationType stationType = stationTypeForRole(role);

        camSender_.emplace(stationId, stationType, camSenderLimits_);
        ItsTransmitterSettings transmitterSettings;
        transmitterSettings.stationId = stationId;
        transmitterSettings.stationType = stationType;
        transmitterSettings.macAddress = macFromStationId(stationId);
        transmitter_.emplace(trigger_, [this](std::vector<std::uint8_t>&& frame) {
            sendToEsp(UsbTxFrameRecord { std::move(frame) });
        }, transmitterSettings);
        transmitRole_ = role;
    }

    /**
     * Einstellung des Clients übernehmen: TX-Testmodus und Rolle.
     *
     * Der Testmodus geht als zwei Datensätze an den ESP – die Betriebsart und die Sendeerlaubnis.
     * Beide sind dort die letzte Instanz: Im Normalbetrieb verwirft die Firmware jeden Rahmen,
     * weil der Funk auf dem ITS-Kanal liegt, und ohne Erlaubnis ohnehin.
     *
     * Die Reihenfolge ist Absicht und spiegelt die der Firmware: beim Einschalten erst umschalten,
     * dann freigeben; beim Ausschalten erst sperren, dann zurückschalten. So liegt der Funk nie
     * mit offener Sendeerlaubnis auf dem ITS-Kanal.
     */
    void applyTransmitConfig(const ClientConfig& config)
    {
        /*
         * Kein Abbruch ohne camSender_: Die Betriebsart wechselt auch eine Firmware, die nicht
         * senden kann – sie hört dann nur im SRD-Band mit. Der Sendeweg wird erst weiter unten
         * gebraucht, und der Ego-Rückruf prüft ihn für sich.
         */
        if (config.role != transmitRole_) {
            useRoleForTransmit(config.role);
        }
        if (config.transmit && *config.transmit != transmitRequested_) {
            transmitRequested_ = *config.transmit;
            if (transmitRequested_) {
                sendToEsp(UsbModeRecord { UsbRadioMode::TxTest });
                sendToEsp(UsbTxControlRecord { true });
            } else {
                sendToEsp(UsbTxControlRecord { false });
                sendToEsp(UsbModeRecord { UsbRadioMode::Normal });
            }
        }
    }

    /**
     * Fertigen USB-Datensatz an die App geben, die ihn unverändert an den ESP schreibt
     */
    void sendToEsp(const UsbRecord& record)
    {
        const std::vector<std::uint8_t> bytes = encodeUsbRecord(record);
        handler_(espWriteToCbor(bytes));
    }

    void feedUsb(const std::vector<std::uint8_t>& bytes, TimePoint receivedAt)
    {
        link_.feed(bytes, receivedAt);
    }

    void receiveClientMessage(const std::vector<std::uint8_t>& message)
    {
        session_->receive(message);
    }

    void rescanMaps()
    {
        if (roadMapReloader_) {
            roadMapReloader_->rescan();
        }
    }

    EngineDiagnostics diagnostics() const
    {
        EngineDiagnostics diagnostics;
        const TimePoint now = SteadyClock::now();
        diagnostics.espStatus = link_.espStatus();
        if (const auto& statusTime = link_.espStatusTime()) {
            diagnostics.espStatusAgeSeconds = std::chrono::duration<double>(now - *statusTime).count();
        }
        diagnostics.radioUp = link_.isUpAt(now);
        diagnostics.link = link_.linkStatistics();
        diagnostics.receiver = receiver_.statistics();
        if (camSender_) {
            diagnostics.camSender = camSender_->statistics();
        }
        if (transmitter_) {
            diagnostics.transmitter = transmitter_->statistics();
        }
        diagnostics.transmitRequested = transmitRequested_;
        return diagnostics;
    }

    void publishEvent(const SituationEvent& event) override
    {
        handler_(eventToCbor(event));
    }

    void publishStatus(const ReceiverStatus& status) override
    {
        handler_(session_->updateStatus(status));
    }

    void publishSituation(const SituationSnapshot& snapshot, const ReceiverStatistics&) override
    {
        for (const cbor::Bytes& message : session_->situationMessages(snapshot, SteadyClock::now())) {
            handler_(message);
        }
    }

private:
    MessageHandler handler_;
    TimeTrigger trigger_;
    EspLink link_;
    RemoteEgoSource phone_;
    ItsReceiver receiver_;
    SituationTracker tracker_;
    TrafficLightTracker trafficLights_;
    std::unique_ptr<RoadMapSet> roadMaps_;
    std::unique_ptr<RoadMapReloader> roadMapReloader_;
    std::unique_ptr<JunctionAdvisor> junctionAdvisor_;
    // Erst nach Karte und Trackern aufzubauen
    std::optional<SituationPublisher> publisher_;
    std::optional<CborClientSession> session_;
    // Nur mit transmitAvailable; ohne sie entsteht kein Rahmen
    std::optional<CamSender> camSender_;
    std::optional<ItsTransmitter> transmitter_;
    CamSenderLimits camSenderLimits_;
    RoadUserRole transmitRole_ = RoadUserRole::cyclist;
    bool transmitRequested_ = false;
};

ReceiverEngine::ReceiverEngine(const ReceiverEngineSettings& settings, MessageHandler handler) :
    core_(std::make_unique<Core>(ioContext_, settings, std::move(handler))),
    workGuard_(boost::asio::make_work_guard(ioContext_)),
    thread_([this] { run(); })
{
}

ReceiverEngine::~ReceiverEngine()
{
    workGuard_.reset();
    ioContext_.stop();
    thread_.join();
    // Erst nach dem Thread: Timer und Rückrufe der Bestandteile laufen dann nicht mehr
    core_.reset();
}

void ReceiverEngine::feedUsb(std::span<const std::uint8_t> bytes)
{
    boost::asio::post(ioContext_, [this, data = std::vector<std::uint8_t>(bytes.begin(), bytes.end()), receivedAt = SteadyClock::now()] {
        core_->feedUsb(data, receivedAt);
    });
}

void ReceiverEngine::receiveClientMessage(std::span<const std::uint8_t> message)
{
    boost::asio::post(ioContext_, [this, data = std::vector<std::uint8_t>(message.begin(), message.end())] {
        core_->receiveClientMessage(data);
    });
}

void ReceiverEngine::rescanMaps()
{
    boost::asio::post(ioContext_, [this] { core_->rescanMaps(); });
}

std::optional<EngineDiagnostics> ReceiverEngine::diagnostics(std::chrono::milliseconds timeout)
{
    auto promise = std::make_shared<std::promise<EngineDiagnostics>>();
    std::future<EngineDiagnostics> result = promise->get_future();
    boost::asio::post(ioContext_, [this, promise] { promise->set_value(core_->diagnostics()); });
    if (result.wait_for(timeout) != std::future_status::ready) {
        return std::nullopt;
    }
    return result.get();
}

void ReceiverEngine::run()
{
    // Eine Ausnahme in einem Rückruf darf die Engine nicht beenden – die App liefe dann ohne Warnungen weiter
    for (;;) {
        try {
            ioContext_.run();
            return;
        } catch (const std::exception& error) {
            std::cerr << "Engine: " << error.what() << "\n";
        }
    }
}

} // namespace citsbike
