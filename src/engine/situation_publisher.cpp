// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "situation_publisher.hpp"
#include "btp_port_counter.hpp"
#include <iostream>
#include <utility>

namespace citsbike
{

SituationPublisher::SituationPublisher(boost::asio::io_context& ioContext, const PublisherSettings& settings,
                                       SituationTracker& tracker, TrafficLightTracker& trafficLights, EgoSource& ego,
                                       RemoteEgoSource* phone, const ItsReceiver& receiver, JunctionAdvisor* junctionAdvisor,
                                       const RoadMapSet* roadMaps) :
    timer_(ioContext), settings_(settings), tracker_(tracker), trafficLights_(trafficLights), ego_(ego), phone_(phone),
    receiver_(receiver), junctionAdvisor_(junctionAdvisor), roadMaps_(roadMaps)
{
    schedule();
}

void SituationPublisher::addSink(SituationSink& sink)
{
    sinks_.push_back(&sink);
}

void SituationPublisher::setMapOrderHandler(MapOrderHandler handler)
{
    mapOrderHandler_ = std::move(handler);
}

void SituationPublisher::setSimulationActive(bool active)
{
    simulationActive_ = active;
}

void SituationPublisher::setEspFirmwareProvider(EspFirmwareProvider provider)
{
    espFirmwareProvider_ = std::move(provider);
}

void SituationPublisher::setAcceptedEgoListener(AcceptedEgoListener listener)
{
    acceptedEgoListener_ = std::move(listener);
}

void SituationPublisher::setConfigListener(ConfigListener listener)
{
    configListener_ = std::move(listener);
}

ReceiverStatus SituationPublisher::currentStatus() const
{
    const EgoState ego = ego_.egoState();
    ReceiverStatus status;
    status.egoSource = ego.hasFix ? ego.source : EgoSourceKind::none;
    status.egoFix = ego.hasFix;
    status.radioUp = receiver_.radioUp();
    status.statistics = receiver_.statistics();
    status.statistics.egoRejected = egoRejected_;
    status.role = trafficLights_.role();
    // Auch eine fest eingestellte Position vom Smartphone ist nicht echt: gleiche Kennzeichnung wie ein Szenario
    status.simulation = simulationActive_ || (ego.hasFix && ego.simulated);
    status.mapOrderSupported = static_cast<bool>(mapOrderHandler_);
    // Senden kann nur, wer dafür eingerichtet ist – der Haken wird nur dann gesetzt
    status.transmitSupported = static_cast<bool>(configListener_);
    if (espFirmwareProvider_) {
        status.espFirmware = espFirmwareProvider_();
    }
    if (roadMaps_) {
        // Nur Regionskarten der Karten-Verteilung; eine von Hand abgelegte Datei heißt anders
        for (const std::string& fileName : roadMaps_->fileNames()) {
            if (auto name = regionMapName(fileName)) {
                status.loadedMaps.push_back(std::move(*name));
            }
        }
    }
    return status;
}

std::vector<SituationEvent> SituationPublisher::currentEvents() const
{
    return eventGenerator_.currentState();
}

bool SituationPublisher::submitEgo(const EgoReport& report, EgoOrigin origin)
{
    if (simulationActive_ && origin != EgoOrigin::local) {
        return false;
    }
    if (!phone_ || !phone_->update(report, SteadyClock::now())) {
        ++egoRejected_;
        return false;
    }
    if (acceptedEgoListener_) {
        acceptedEgoListener_(report);
    }
    return true;
}

void SituationPublisher::countRejectedEgo()
{
    ++egoRejected_;
}

void SituationPublisher::applyConfig(const ClientConfig& config)
{
    if (settings_.verbose && config.role != trafficLights_.role()) {
        std::cout << "Rolle: " << roadUserRoleKey(config.role) << "\n";
    }
    trafficLights_.setRole(config.role);
    // Die Radweg-Regel und der Hinweis in der Einbahnstraße gelten nur für Radfahrer
    tracker_.setCycleTrackCheck(config.role == RoadUserRole::cyclist ? junctionAdvisor_ : nullptr);
    tracker_.setContraflowCheck(config.role == RoadUserRole::cyclist ? junctionAdvisor_ : nullptr);
    if (configListener_) {
        configListener_(config);
    }
}

void SituationPublisher::applyMapOrder(const MapOrder& order)
{
    if (mapOrderHandler_) {
        mapOrderHandler_(order);
    }
}

void SituationPublisher::schedule()
{
    timer_.expires_after(settings_.publishInterval);
    timer_.async_wait([this](const boost::system::error_code& errorCode) {
        if (errorCode) {
            return;
        }
        publish();
        schedule();
    });
}

void SituationPublisher::publishToSinks(const SituationEvent& event)
{
    for (SituationSink* sink : sinks_) {
        sink->publishEvent(event);
    }
}

void SituationPublisher::publish()
{
    const bool verbose = settings_.verbose;
    const auto now = SteadyClock::now();
    SituationSnapshot snapshot = tracker_.evaluate(ego_.egoState(), now);
    snapshot.trafficLight = trafficLights_.evaluate(snapshot.ego, now);
    snapshot.junction = trafficLights_.evaluateJunction(snapshot.ego, now, snapshot.trafficLight);
    logTrafficLight(snapshot.trafficLight);
    const ReceiverStatus status = currentStatus();

    for (SituationEvent event : eventGenerator_.update(snapshot, now)) {
        addJunctionHint(event, snapshot);
        if (verbose) {
            std::cout << "Event: " << situationEventKey(event.kind) << " " << threatLevelKey(event.level)
                      << " station=" << event.stationId;
            if (event.junction) {
                std::cout << " junction=" << junctionKindKey(static_cast<JunctionKind>(*event.junction));
            }
            std::cout << "\n";
        }
        publishToSinks(event);
    }
    // "Noch 5 Sekunden bis Grün": eigenes Ereignis, damit die App es auch bei ausgeschalteter Anzeige ansagt
    for (const SignalChangeNotice& notice : signalAnnouncer_.update(snapshot.trafficLight)) {
        SituationEvent event;
        event.kind = SituationEventKind::signalChange;
        event.stationId = notice.stationId;
        event.signalToGreen = notice.toGreen;
        event.signalSeconds = notice.seconds;
        event.signalManeuvers = notice.maneuvers;
        if (verbose) {
            std::cout << "Event: signal-change station=" << notice.stationId << " to=" << (notice.toGreen ? "green" : "red")
                      << " in " << notice.seconds << " s\n";
        }
        publishToSinks(event);
    }
    // "Fußgänger kreuzen": beim Sprung auf Grün, ebenfalls als eigenes Ereignis
    if (const auto notice = crossingAnnouncer_.update(snapshot.trafficLight, snapshot.ego, now)) {
        SituationEvent event;
        event.kind = SituationEventKind::crossing;
        event.stationId = notice->stationId;
        event.signalManeuvers = notice->maneuvers;
        event.crossingPedestrians = notice->pedestrians;
        if (verbose) {
            std::cout << "Event: crossing station=" << notice->stationId << " maneuvers=" << notice->maneuvers
                      << (notice->pedestrians ? " pedestrians" : "") << "\n";
        }
        publishToSinks(event);
    }
    for (SituationSink* sink : sinks_) {
        sink->publishSituation(snapshot, status.statistics);
    }

    // Status bei Änderung von Fix/Quelle sofort, sonst als Lebenszeichen
    const bool statusChanged = status.egoFix != lastStatus_.egoFix || status.egoSource != lastStatus_.egoSource
        || status.radioUp != lastStatus_.radioUp || status.role != lastStatus_.role
        || status.simulation != lastStatus_.simulation || status.loadedMaps != lastStatus_.loadedMaps
        // Nach einem Flash meldet sich der ESP mit neuer Version: gehört sofort zum Client, nicht erst zum Lebenszeichen
        || status.espFirmware != lastStatus_.espFirmware;
    if (statusChanged || now - lastStatusTime_ >= settings_.statusInterval) {
        if (verbose && statusChanged) {
            std::cout << "Ego-Quelle: " << egoSourceKey(status.egoSource) << (status.egoFix ? " (Fix)" : " (kein Fix)") << "\n";
        }
        for (SituationSink* sink : sinks_) {
            sink->publishStatus(status);
        }
        lastStatus_ = status;
        lastStatusTime_ = now;
    }

    // Stündlich ins Log: was auf welchem BTP-Port ankam – auch Nachrichten, die its-rx nicht auswertet
    if (now - lastPortSummaryTime_ >= portSummaryInterval) {
        lastPortSummaryTime_ = now;
        const std::string summary = btpPortSummary(status.statistics.btpPorts, status.statistics.btpOtherPorts);
        if (!summary.empty()) {
            std::cout << "BTP-Ports seit Start: " << summary << "\n";
        }
    }
}

/**
 * Warnungen um "an der nächsten Einmündung/Kreuzung" ergänzen, wenn die Straßenkarte das eindeutig hergibt.
 * Braucht die Fahrtrichtungen von Rad und Fahrzeug.
 */
void SituationPublisher::addJunctionHint(SituationEvent& event, const SituationSnapshot& snapshot)
{
    const bool isWarning = event.kind == SituationEventKind::warningStart || event.kind == SituationEventKind::warningUpdate;
    if (!junctionAdvisor_ || !isWarning || !snapshot.ego.hasFix || !snapshot.ego.headingDeg) {
        return;
    }
    for (const ObjectReport& object : snapshot.objects) {
        if (object.stationId != event.stationId || !object.headingDeg) {
            continue;
        }
        const auto kind = junctionAdvisor_->assess(snapshot.ego.position, *snapshot.ego.headingDeg,
                                                   object.position, *object.headingDeg);
        if (kind) {
            event.junction = static_cast<int>(*kind);
        } else if (settings_.verbose) {
            std::cout << "Einmündung: kein Zusatz (" << junctionAdvisor_->lastReason() << ")\n";
        }
        return;
    }
}

/**
 * Im Verbose-Modus nur Änderungen ausgeben (Anlage, Signalbild), nicht jeden Zyklus
 */
void SituationPublisher::logTrafficLight(const std::optional<TrafficLightReport>& trafficLight)
{
    if (!settings_.verbose) {
        return;
    }
    std::string summary = "keine";
    if (trafficLight) {
        summary = "station=" + std::to_string(trafficLight->stationId);
        for (const SignalReport& signalReport : trafficLight->signalReports) {
            summary += " " + std::string(maneuverKey(signalReport.maneuver)) + "=" + std::string(signalPhaseKey(signalReport.phase));
        }
    }
    if (summary != lastTrafficLightSummary_) {
        std::cout << "Ampel: " << summary;
        if (trafficLight) {
            std::cout << " (" << static_cast<int>(trafficLight->distanceMeters) << " m)";
        }
        std::cout << "\n";
        lastTrafficLightSummary_ = summary;
    }
}

} // namespace citsbike
