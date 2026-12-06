// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "situation_tracker.hpp"
#include "traffic_light.hpp"
#include <cstdint>
#include <map>
#include <optional>

namespace citsbike
{

/**
 * Hinweis beim Umschalten auf Grün: Auf dem eigenen Weg hat noch jemand Grün
 */
struct CrossingNotice
{
    std::uint32_t stationId = 0;
    // Bitmaske aus maneuverBit(): Fahrtrichtungen, auf denen gekreuzt wird; 0 = auf allen der Zufahrt
    unsigned maneuvers = 0;
    // Fußgänger haben auf einer gekreuzten Furt Grün
    bool pedestrians = false;

    bool operator==(const CrossingNotice&) const = default;
};

struct CrossingAnnouncerParameters
{
    // "Wartet an der Ampel": so langsam und so nah an der Haltlinie, wenn das eigene Signal auf Grün springt
    double waitingMaxSpeedMps = 2.0;
    double waitingMaxDistanceMeters = 40.0;
    // Schaltet die Furt erst kurz nach dem eigenen Signal auf Grün, wird so lange noch gemeldet
    double graceSeconds = 3.0;
};

/**
 * Meldet beim Wechsel der eigenen Ampel auf Grün, wenn Fußgänger auf dem eigenen Weg ebenfalls Grün haben
 * (typisch: Abbiegen über eine Furt bei bedingt verträglichem Grün).
 *
 * Nur für Wartende: Wer bei Grün durchrollt, hat die Kreuzung im Blick, und die Meldung käme an fast jeder
 * Kreuzung. Der Wechsel muss beobachtet worden sein – eine Ampel, die schon Grün zeigt, wenn sie in
 * Reichweite kommt, löst nichts aus. Je Grünphase eine Meldung.
 *
 * Es gibt nur die positive Aussage. Keine Meldung heißt nicht, dass niemand quert: Die Anlage sieht keine
 * Fußgänger, und nicht jede Furt lässt sich einem Abbiegeweg zuordnen.
 */
class CrossingAnnouncer
{
public:
    explicit CrossingAnnouncer(const CrossingAnnouncerParameters& parameters = {});

    /**
     * @param trafficLight Ampel der eigenen Zufahrt aus dem aktuellen Lagebild, nullopt ohne Ampel voraus
     * @param ego eigener Zustand (für "wartet an der Ampel")
     */
    std::optional<CrossingNotice> update(const std::optional<TrafficLightReport>& trafficLight, const EgoState& ego, TimePoint now);

private:
    struct SignalMemory
    {
        bool green = false;
        // Beginn der laufenden Grünphase, wenn der Wechsel im Warten beobachtet wurde
        std::optional<TimePoint> waitedGreenSince;
        bool announced = false;
    };

    CrossingAnnouncerParameters parameters_;
    std::uint32_t stationId_ = 0;
    std::uint32_t intersectionId_ = 0;
    std::map<Maneuver, SignalMemory> signals_;
};

} // namespace citsbike
