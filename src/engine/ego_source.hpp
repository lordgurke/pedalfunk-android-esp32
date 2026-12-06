// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "ego_report.hpp"
#include "situation_tracker.hpp"
#include <vanetza/common/position_provider.hpp>
#include <vanetza/common/runtime.hpp>
#include <optional>
#include <vector>

namespace citsbike
{

/**
 * Liefert den eigenen Zustand für die Kollisionsbewertung und
 * gleichzeitig die Position für Vanetzas GN-Router.
 */
class EgoSource : public vanetza::PositionProvider
{
public:
    virtual EgoState egoState() const = 0;
};

/**
 * Position und Kurs des Zustands für Vanetzas GN-Router; ohne Fix eine ungültige Position
 */
void fillPositionFix(vanetza::PositionFix& fix, const vanetza::Runtime& runtime, const EgoState& state);

/**
 * Feste Position – für Bench-Tests und Simulation
 */
class StaticEgoSource : public EgoSource
{
public:
    StaticEgoSource(const vanetza::Runtime& runtime, const GeoPosition& position, std::optional<double> headingDeg);

    const vanetza::PositionFix& position_fix() override;
    EgoState egoState() const override;

private:
    const vanetza::Runtime& runtime_;
    EgoState state_;
    vanetza::PositionFix fix_;
};

struct RemoteEgoParameters
{
    EgoReportLimits limits;
    double maxRateHz = 20.0;
    double minimumSpeedForCourseMps = 0.8;
    // Fix gilt ohne neue Meldung nach dieser Zeit als verloren (ab Gültigkeitszeitpunkt)
    double fixTimeoutSeconds = 3.0;
};

/**
 * Ego-Zustand aus Positionsmeldungen eines Smartphones (WebSocket, später BLE)
 */
class RemoteEgoSource : public EgoSource
{
public:
    RemoteEgoSource(const vanetza::Runtime& runtime, const RemoteEgoParameters& parameters);

    /**
     * @param report bereits syntaktisch geparste Meldung (Wertebereiche werden hier geprüft)
     * @param receptionTime Empfangszeitpunkt auf dem Pi
     * @return false, wenn die Meldung verworfen wurde
     */
    bool update(const EgoReport& report, TimePoint receptionTime);

    const vanetza::PositionFix& position_fix() override;
    EgoState egoState() const override;

private:
    const vanetza::Runtime& runtime_;
    RemoteEgoParameters parameters_;
    EgoState state_;
    std::optional<TimePoint> lastAccepted_;
    vanetza::PositionFix fix_;
};

/**
 * Nimmt die erste Quelle mit Fix (Reihenfolge = Priorität, z.B. gpsd vor Smartphone).
 * Ausnahme: Eine Quelle mit fest eingestellter Position (EgoState::simulated) hat Vorrang vor allen anderen –
 * sonst ließe sich mit GNSS-Empfänger am Pi nichts simulieren. Bleiben ihre Meldungen aus, gilt wieder die Reihenfolge.
 */
class SelectingEgoSource : public EgoSource
{
public:
    explicit SelectingEgoSource(std::vector<EgoSource*> sources);

    const vanetza::PositionFix& position_fix() override;
    EgoState egoState() const override;

private:
    EgoSource* selected() const;

    std::vector<EgoSource*> sources_;
};

} // namespace citsbike
