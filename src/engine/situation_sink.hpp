// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "ego_report.hpp"
#include "event_generator.hpp"
#include "map_order.hpp"
#include "message_json.hpp"
#include "situation_tracker.hpp"
#include <functional>
#include <vector>

namespace citsbike
{

/**
 * Woher eine Positionsmeldung kommt
 */
enum class EgoOrigin
{
    // Smartphone per BLE oder ein Client aus dem Netz
    remote,
    // Programm auf dem Pi selbst (Simulator)
    local,
};

/**
 * Sicht der Transporte (WebSocket, BLE) auf den Lagezustand von its-rx
 */
class ClientHub
{
public:
    virtual ReceiverStatus currentStatus() const = 0;
    virtual std::vector<SituationEvent> currentEvents() const = 0;

    /**
     * Während ein Szenario des Simulators läuft, zählt nur die Position vom Pi selbst – sonst mischten
     * sich simulierte und echte Fahrt.
     *
     * @return false, wenn die Position verworfen wurde (wird intern gezählt, außer während der Simulation)
     */
    virtual bool submitEgo(const EgoReport& report, EgoOrigin origin) = 0;

    // Nicht dekodierbare Positionsmeldung
    virtual void countRejectedEgo() = 0;

    // Einstellungen des Clients (z.B. Rolle) übernehmen
    virtual void applyConfig(const ClientConfig& config) = 0;

    // Karten-Bestellung der App an den Lade-Dienst weiterreichen (bereits geprüft)
    virtual void applyMapOrder(const MapOrder& order) = 0;

    virtual ~ClientHub() = default;
};

/**
 * Kopplungsverwaltung des BLE-Transports, bedient von der Anzeige am Pi
 */
class PairingControl
{
public:
    virtual PairingState pairingState() const = 0;

    // Kopplungsfenster öffnen, auch wenn schon ein Gerät gekoppelt ist
    virtual void openPairing() = 0;

    // Alle gekoppelten Geräte entfernen; danach ist das Kopplungsfenster offen
    virtual void forgetDevices() = 0;

    // Wird bei jeder Änderung des Zustands aufgerufen
    virtual void setPairingListener(std::function<void()> listener) = 0;

    virtual ~PairingControl() = default;
};

/**
 * Empfänger der periodisch bewerteten Lage (ein Transport)
 */
class SituationSink
{
public:
    virtual void publishEvent(const SituationEvent& event) = 0;
    virtual void publishStatus(const ReceiverStatus& status) = 0;
    virtual void publishSituation(const SituationSnapshot& snapshot, const ReceiverStatistics& statistics) = 0;
    virtual ~SituationSink() = default;
};

} // namespace citsbike
