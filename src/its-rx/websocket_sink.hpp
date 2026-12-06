// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "simulation_control.hpp"
#include "situation_sink.hpp"
#include "ui_server.hpp"

namespace citsbike
{

/**
 * JSON über den WebSocket von UiServer (Browser-Anzeige, Smartphone-Simulator, Entwicklung)
 */
class WebSocketSink : public SituationSink
{
public:
    WebSocketSink(UiServer& server, ClientHub& hub, bool verbose);

    /**
     * Kopplungsverwaltung anbieten (nur lokalen Verbindungen, siehe ClientSession::local)
     */
    void setPairingControl(PairingControl& control);

    /**
     * Szenario-Auswahl anbieten (ebenfalls nur lokalen Verbindungen)
     */
    void setSimulationControl(SimulationControl& control) { simulation_ = &control; }

    // Liste oder Zustand der Simulation haben sich geändert
    void simulationChanged();

    void publishEvent(const SituationEvent& event) override;
    void publishStatus(const ReceiverStatus& status) override;
    void publishSituation(const SituationSnapshot& snapshot, const ReceiverStatistics& statistics) override;

private:
    void greet(ClientSession& session);
    void handleMessage(ClientSession& session, std::string_view text);
    void handlePairing(ClientSession& session, const PairingRequest& request);
    void handleSimulation(ClientSession& session, const SimulationRequest& request);

    UiServer& server_;
    ClientHub& hub_;
    bool verbose_;
    PairingControl* pairing_ = nullptr;
    SimulationControl* simulation_ = nullptr;
};

} // namespace citsbike
