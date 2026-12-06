// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "signal_announcer.hpp"

namespace citsbike
{

SignalAnnouncer::SignalAnnouncer(const SignalAnnouncerParameters& parameters) :
    parameters_(parameters)
{
}

SignalAnnouncer::Kind SignalAnnouncer::kindOf(SignalPhase phase)
{
    switch (phase) {
        case SignalPhase::red: return Kind::red;
        case SignalPhase::green:
        case SignalPhase::greenPermissive: return Kind::green;
        default: return Kind::other;
    }
}

std::vector<SignalChangeNotice> SignalAnnouncer::update(const std::optional<TrafficLightReport>& trafficLight)
{
    if (!trafficLight) {
        signals_.clear();
        return {};
    }
    if (trafficLight->stationId != stationId_ || trafficLight->intersectionId != intersectionId_) {
        // Andere Ampel: nichts von der vorigen gilt weiter
        signals_.clear();
        stationId_ = trafficLight->stationId;
        intersectionId_ = trafficLight->intersectionId;
    }

    unsigned toGreen = 0;
    unsigned toRed = 0;
    double greenSeconds = 0.0;
    double redSeconds = 0.0;
    unsigned allManeuvers = 0;
    for (const SignalReport& signal : trafficLight->signalReports) {
        allManeuvers |= maneuverBit(signal.maneuver);
        SignalMemory& memory = signals_[signal.maneuver];
        const Kind kind = kindOf(signal.phase);
        if (kind != memory.kind) {
            memory = SignalMemory { kind, false };
        }
        if (kind == Kind::other || memory.settled || !signal.remaining || signal.remaining->isMinimum) {
            continue;
        }
        const double remaining = signal.remaining->seconds;
        if (remaining > parameters_.leadSeconds) {
            continue;
        }
        memory.settled = true;
        if (remaining < parameters_.leadSeconds - parameters_.lateToleranceSeconds) {
            // Zu spät für "noch 5 Sekunden"
            continue;
        }
        if (kind == Kind::red) {
            toGreen |= maneuverBit(signal.maneuver);
            greenSeconds = remaining;
        } else {
            toRed |= maneuverBit(signal.maneuver);
            redSeconds = remaining;
        }
    }

    std::vector<SignalChangeNotice> notices;
    // Gilt die Ankündigung für alle Fahrtrichtungen (oder für eine Furt), braucht sie keinen Zusatz
    const auto scope = [&](unsigned maneuvers) { return maneuvers == allManeuvers || trafficLight->crosswalk ? 0u : maneuvers; };
    if (toGreen != 0) {
        notices.push_back(SignalChangeNotice { trafficLight->stationId, true, scope(toGreen), greenSeconds });
    }
    if (toRed != 0) {
        notices.push_back(SignalChangeNotice { trafficLight->stationId, false, scope(toRed), redSeconds });
    }
    return notices;
}

} // namespace citsbike
