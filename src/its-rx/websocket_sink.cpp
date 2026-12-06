// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "websocket_sink.hpp"
#include <iostream>
#include <variant>

namespace citsbike
{

WebSocketSink::WebSocketSink(UiServer& server, ClientHub& hub, bool verbose) :
    server_(server),
    hub_(hub),
    verbose_(verbose)
{
    server_.setHandlers(UiServerHandlers {
        [this](ClientSession& session) { greet(session); },
        [this](ClientSession& session, std::string_view text) { handleMessage(session, text); },
    });
}

void WebSocketSink::setPairingControl(PairingControl& control)
{
    pairing_ = &control;
    pairing_->setPairingListener([this] {
        server_.broadcast(pairingToJson(pairing_->pairingState()), Audience::localClients);
    });
}

void WebSocketSink::handlePairing(ClientSession& session, const PairingRequest& request)
{
    if (!pairing_ || !session.local()) {
        std::cout << "Kopplungsbefehl abgelehnt: " << (pairing_ ? "keine lokale Verbindung" : "BLE ist abgeschaltet") << "\n";
        return;
    }
    if (request.action == PairingRequest::Action::forget) {
        pairing_->forgetDevices();
    } else {
        pairing_->openPairing();
    }
}

void WebSocketSink::simulationChanged()
{
    if (simulation_) {
        server_.broadcast(simulationToJson(simulation_->state()), Audience::localClients);
    }
}

void WebSocketSink::handleSimulation(ClientSession& session, const SimulationRequest& request)
{
    if (!simulation_ || !session.local()) {
        std::cout << "Simulationsbefehl abgelehnt: " << (simulation_ ? "keine lokale Verbindung" : "Simulation ist nicht eingerichtet") << "\n";
        return;
    }
    const bool accepted = request.action == SimulationRequest::Action::start ? simulation_->start(request.id) : simulation_->stop();
    if (!accepted) {
        std::cout << "Simulationsbefehl nicht ausgeführt\n";
    }
}

void WebSocketSink::greet(ClientSession& session)
{
    session.send(helloToJson(hub_.currentStatus()));
    if (simulation_ && session.local()) {
        session.send(simulationToJson(simulation_->state()));
    }
    if (pairing_ && session.local()) {
        session.send(pairingToJson(pairing_->pairingState()));
    }
    // Neu verbundener Client soll laufende Warnungen sofort kennen
    for (const auto& event : hub_.currentEvents()) {
        session.send(eventToJson(event));
    }
}

void WebSocketSink::handleMessage(ClientSession& session, std::string_view text)
{
    const ClientMessage message = parseClientMessage(text);
    if (const auto* report = std::get_if<EgoReport>(&message)) {
        hub_.submitEgo(*report, session.local() ? EgoOrigin::local : EgoOrigin::remote);
    } else if (const auto* subscribe = std::get_if<SubscribeRequest>(&message)) {
        session.setLiveUpdates(subscribe->live);
    } else if (const auto* config = std::get_if<ClientConfig>(&message)) {
        hub_.applyConfig(*config);
    } else if (const auto* pairing = std::get_if<PairingRequest>(&message)) {
        handlePairing(session, *pairing);
    } else if (const auto* simulation = std::get_if<SimulationRequest>(&message)) {
        handleSimulation(session, *simulation);
    } else {
        hub_.countRejectedEgo();
        if (verbose_) {
            std::cout << "Client-Nachricht verworfen: " << std::get<ClientMessageError>(message).reason << "\n";
        }
    }
}

void WebSocketSink::publishEvent(const SituationEvent& event)
{
    server_.broadcast(eventToJson(event));
}

void WebSocketSink::publishStatus(const ReceiverStatus& status)
{
    server_.broadcast(statusToJson(status));
}

void WebSocketSink::publishSituation(const SituationSnapshot& snapshot, const ReceiverStatistics& statistics)
{
    server_.broadcast(situationToJson(snapshot, statistics), Audience::liveSubscribers);
}

} // namespace citsbike
