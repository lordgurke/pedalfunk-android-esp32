// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "crossing_announcer.hpp"
#include "ego_source.hpp"
#include "event_generator.hpp"
#include "its_receiver.hpp"
#include "junction_advisor.hpp"
#include "map_order.hpp"
#include "road_map_set.hpp"
#include "signal_announcer.hpp"
#include "situation_sink.hpp"
#include "situation_tracker.hpp"
#include "traffic_light_tracker.hpp"
#include <boost/asio/io_context.hpp>
#include <boost/asio/steady_timer.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace citsbike
{

struct PublisherSettings
{
    // Takt der Bewertung
    std::chrono::milliseconds publishInterval { 200 };
    // Status als Lebenszeichen, auch ohne Änderung
    std::chrono::seconds statusInterval { 20 };
    bool verbose = false;
};

/**
 * Periodisch Lage bewerten, Events erzeugen und an alle Transporte verteilen.
 * Gleichzeitig Anlaufstelle der Transporte für Zustand und Smartphone-Positionen.
 */
class SituationPublisher : public ClientHub
{
public:
    // Nimmt eine geprüfte Karten-Bestellung entgegen (its-rx: Auftragsdatei für den Lade-Dienst)
    using MapOrderHandler = std::function<void(const MapOrder&)>;
    // Firmware des ESP32 am USB, nullopt solange sich keiner gemeldet hat
    using EspFirmwareProvider = std::function<std::optional<EspFirmware>()>;

    /**
     * @param ego Quelle für Tracker und GN-Router
     * @param phone Quelle für Positionen vom Smartphone, nullptr wenn keine angenommen werden
     * @param junctionAdvisor nullptr ohne Straßenkarte
     */
    SituationPublisher(boost::asio::io_context& ioContext, const PublisherSettings& settings, SituationTracker& tracker,
                       TrafficLightTracker& trafficLights, EgoSource& ego, RemoteEgoSource* phone, const ItsReceiver& receiver,
                       JunctionAdvisor* junctionAdvisor, const RoadMapSet* roadMaps);

    void addSink(SituationSink& sink);

    /**
     * Ohne Handler meldet der Status Karten-Bestellungen als nicht unterstützt
     */
    void setMapOrderHandler(MapOrderHandler handler);

    /**
     * Läuft ein Szenario des Simulators, werden Positionen vom Smartphone still verworfen
     */
    void setSimulationActive(bool active);

    /**
     * Woher der Status die Firmware des ESP nimmt. Ohne Provider bleibt die Angabe leer – der
     * Empfänger muss keiner am USB sein (Funkkarte am Pi, Wiedergabe eines Mitschnitts).
     */
    void setEspFirmwareProvider(EspFirmwareProvider provider);

    /**
     * Wird bei jeder angenommenen Positionsmeldung gerufen – damit der Sendeweg dieselbe Quelle
     * benutzt wie die Bewertung und nicht eine zweite daneben.
     */
    using AcceptedEgoListener = std::function<void(const EgoReport&)>;
    void setAcceptedEgoListener(AcceptedEgoListener listener);

    /**
     * Wird bei jeder Einstellung des Clients gerufen, nachdem sie übernommen wurde
     */
    using ConfigListener = std::function<void(const ClientConfig&)>;
    void setConfigListener(ConfigListener listener);

    ReceiverStatus currentStatus() const override;
    std::vector<SituationEvent> currentEvents() const override;
    bool submitEgo(const EgoReport& report, EgoOrigin origin) override;
    void countRejectedEgo() override;
    void applyConfig(const ClientConfig& config) override;
    void applyMapOrder(const MapOrder& order) override;

private:
    void schedule();
    void publish();
    void publishToSinks(const SituationEvent& event);
    void addJunctionHint(SituationEvent& event, const SituationSnapshot& snapshot);
    void logTrafficLight(const std::optional<TrafficLightReport>& trafficLight);

    boost::asio::steady_timer timer_;
    PublisherSettings settings_;
    SituationTracker& tracker_;
    TrafficLightTracker& trafficLights_;
    EgoSource& ego_;
    RemoteEgoSource* phone_;
    const ItsReceiver& receiver_;
    JunctionAdvisor* junctionAdvisor_;
    const RoadMapSet* roadMaps_;
    MapOrderHandler mapOrderHandler_;
    EspFirmwareProvider espFirmwareProvider_;
    AcceptedEgoListener acceptedEgoListener_;
    ConfigListener configListener_;
    std::vector<SituationSink*> sinks_;
    EventGenerator eventGenerator_;
    ReceiverStatus lastStatus_;
    bool simulationActive_ = false;
    SignalAnnouncer signalAnnouncer_;
    CrossingAnnouncer crossingAnnouncer_;
    TimePoint lastStatusTime_;
    TimePoint lastPortSummaryTime_ = SteadyClock::now();
    static constexpr std::chrono::hours portSummaryInterval { 1 };
    std::uint64_t egoRejected_ = 0;
    std::string lastTrafficLightSummary_ = "keine";
};

} // namespace citsbike
