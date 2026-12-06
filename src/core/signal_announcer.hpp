// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "traffic_light.hpp"
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

namespace citsbike
{

/**
 * Ankündigung, dass ein Signal der eigenen Zufahrt gleich wechselt
 */
struct SignalChangeNotice
{
    std::uint32_t stationId = 0;
    // true: Rot endet ("bis Grün"), false: Grün endet ("bis Rot")
    bool toGreen = false;
    // Bitmaske aus maneuverBit(); 0 = gilt für alle Fahrtrichtungen der Zufahrt
    unsigned maneuvers = 0;
    // Restzeit laut Anlage
    double seconds = 0.0;

    bool operator==(const SignalChangeNotice&) const = default;
};

struct SignalAnnouncerParameters
{
    // So lange vor dem Ende von Rot oder Grün wird angekündigt
    double leadSeconds = 5.0;
    // Kommt die Ampel erst später in Reichweite, wird noch bis zu dieser Verspätung angekündigt, danach gar nicht
    double lateToleranceSeconds = 1.5;
};

/**
 * Erzeugt aus der Ampel der eigenen Zufahrt die Ankündigungen "noch 5 Sekunden bis Grün/Rot".
 *
 * Nur bei verlässlicher Restzeit: Nennt die Anlage lediglich das früheste Ende ("mindestens noch"), gibt es
 * keine Ankündigung. Je Phase und Fahrtrichtung genau eine; wechseln alle Richtungen zugleich, eine für alle.
 * Angekündigt wird das Ende der laufenden Phase, so wie die Anlage es meldet – nach Grün kann also erst Gelb kommen.
 */
class SignalAnnouncer
{
public:
    explicit SignalAnnouncer(const SignalAnnouncerParameters& parameters = {});

    /**
     * @param trafficLight Ampel der eigenen Zufahrt aus dem aktuellen Lagebild, nullopt ohne Ampel voraus
     */
    std::vector<SignalChangeNotice> update(const std::optional<TrafficLightReport>& trafficLight);

private:
    enum class Kind
    {
        other,
        red,
        green,
    };

    struct SignalMemory
    {
        Kind kind = Kind::other;
        // Für die laufende Phase ist entschieden (angekündigt oder verpasst)
        bool settled = false;
    };

    static Kind kindOf(SignalPhase phase);

    SignalAnnouncerParameters parameters_;
    std::uint32_t stationId_ = 0;
    std::uint32_t intersectionId_ = 0;
    std::map<Maneuver, SignalMemory> signals_;
};

} // namespace citsbike
