// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "geo.hpp"
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace citsbike
{

/**
 * Zeitleiste eines Szenarios (erzeugt von tools/scenario): die Fahrt des Rads und die Fahrzeuge,
 * alles fertig im Zeitraster. its-sim spielt sie nur ab.
 */
struct TimelineEgoSample
{
    GeoPosition position;
    double speedMps = 0.0;
    double headingDeg = 0.0;
    double yawRateDegPerSec = 0.0;
};

struct TimelineVehicleSample
{
    GeoPosition position;
    double headingDeg = 0.0;
    double speedMps = 0.0;
    double accelerationMps2 = 0.0;
    // ETSI: positiv = gegen den Uhrzeigersinn
    double yawRateDegPerSec = 0.0;
    bool brakePedal = false;
    bool gasPedal = false;
    bool leftIndicator = false;
    bool rightIndicator = false;
};

struct TimelineVehicle
{
    std::uint32_t stationId = 0;
    long stationType = 0;
    bool emergency = false;
    double lengthMeters = 0.0;
    double widthMeters = 0.0;
    // Sekunden ab Szenario-Beginn
    double startSeconds = 0.0;
    double intervalSeconds = 0.1;
    std::vector<TimelineVehicleSample> samples;

    /**
     * @return Zustand zur Szenario-Zeit oder nullptr, solange das Fahrzeug nicht unterwegs ist
     */
    const TimelineVehicleSample* at(double seconds) const;
};

/**
 * Zustand eines Signals; die Werte entsprechen MovementPhaseState der SPATEM
 */
enum class TimelineSignal : long
{
    red = 3,
    redAmber = 4,
    green = 6,
    amber = 8,
};

struct TimelinePhase
{
    TimelineSignal signal = TimelineSignal::red;
    double seconds = 0.0;
};

enum class TimelineCountdown
{
    // Keine Restzeit in der SPATEM (wie viele ältere Anlagen)
    none,
    // Nur frühestes Ende: its-rx zeigt "≥"
    minimum,
    // Frühestes = spätestes Ende: its-rx zeigt die Restzeit und rechnet die Ankunft
    exact,
};

constexpr unsigned timelineManeuverStraight = 1u << 0;
constexpr unsigned timelineManeuverLeft = 1u << 1;
constexpr unsigned timelineManeuverRight = 1u << 2;

/**
 * Ampel mit einer Zufahrt und festem Umlauf
 */
struct TimelineTrafficLight
{
    std::uint32_t stationId = 0;
    std::uint16_t intersectionId = 0;
    GeoPosition stopLine;
    // Fahrtrichtung, in der man auf die Haltlinie zufährt
    double approachHeadingDeg = 0.0;
    unsigned maneuvers = timelineManeuverStraight;
    std::vector<TimelinePhase> cycle;
    // Stelle im Umlauf bei Szenario-Beginn
    double offsetSeconds = 0.0;
    TimelineCountdown countdown = TimelineCountdown::exact;

    struct State
    {
        TimelineSignal signal = TimelineSignal::red;
        double remainingSeconds = 0.0;
    };

    State at(double seconds) const;
};

struct Timeline
{
    std::string name;
    double durationSeconds = 0.0;
    double egoIntervalSeconds = 0.2;
    std::vector<TimelineEgoSample> ego;
    std::vector<TimelineVehicle> vehicles;
    std::vector<TimelineTrafficLight> trafficLights;

    /**
     * @return Zustand des Rads zur Szenario-Zeit (am Ende bleibt es stehen), nullptr ohne Samples
     */
    const TimelineEgoSample* egoAt(double seconds) const;
};

/**
 * Die Datei kommt von außen: Größe, Anzahl und Wertebereiche werden geprüft.
 *
 * @throws std::runtime_error mit lesbarer Begründung
 */
Timeline parseTimeline(std::string_view json);
Timeline loadTimeline(const std::filesystem::path& path);

} // namespace citsbike
