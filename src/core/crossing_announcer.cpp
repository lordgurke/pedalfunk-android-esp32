// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "crossing_announcer.hpp"
#include <chrono>

namespace citsbike
{

namespace
{

bool isGreen(SignalPhase phase)
{
    return phase == SignalPhase::green || phase == SignalPhase::greenPermissive;
}

} // namespace

CrossingAnnouncer::CrossingAnnouncer(const CrossingAnnouncerParameters& parameters) :
    parameters_(parameters)
{
}

std::optional<CrossingNotice> CrossingAnnouncer::update(const std::optional<TrafficLightReport>& trafficLight,
                                                        const EgoState& ego, TimePoint now)
{
    // Als Fußgänger an der Furt gibt es nichts zu kreuzen
    if (!trafficLight || trafficLight->crosswalk) {
        signals_.clear();
        return std::nullopt;
    }
    if (trafficLight->stationId != stationId_ || trafficLight->intersectionId != intersectionId_) {
        // Andere Ampel: nichts von der vorigen gilt weiter
        signals_.clear();
        stationId_ = trafficLight->stationId;
        intersectionId_ = trafficLight->intersectionId;
    }
    const bool waiting = ego.hasFix && ego.speedMps <= parameters_.waitingMaxSpeedMps
        && trafficLight->distanceMeters <= parameters_.waitingMaxDistanceMeters;

    unsigned crossed = 0;
    unsigned allManeuvers = 0;
    for (const SignalReport& signal : trafficLight->signalReports) {
        allManeuvers |= maneuverBit(signal.maneuver);
        const auto known = signals_.find(signal.maneuver);
        const bool green = isGreen(signal.phase);
        if (known == signals_.end()) {
            // Zum ersten Mal gesehen: Ein Wechsel ist das noch nicht
            signals_[signal.maneuver] = SignalMemory { green, std::nullopt, false };
            continue;
        }
        SignalMemory& memory = known->second;
        if (green != memory.green) {
            memory = SignalMemory { green, green && waiting ? std::optional<TimePoint>(now) : std::nullopt, false };
        }
        if (!memory.waitedGreenSince || memory.announced || !signal.pedestriansCrossing) {
            continue;
        }
        if (std::chrono::duration<double>(now - *memory.waitedGreenSince).count() > parameters_.graceSeconds) {
            continue;
        }
        memory.announced = true;
        crossed |= maneuverBit(signal.maneuver);
    }
    if (crossed == 0) {
        return std::nullopt;
    }
    // Gilt der Hinweis für alle Fahrtrichtungen der Zufahrt, braucht er keinen Zusatz
    return CrossingNotice { trafficLight->stationId, crossed == allManeuvers ? 0u : crossed, true };
}

} // namespace citsbike
