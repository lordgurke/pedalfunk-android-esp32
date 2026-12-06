// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "ego_report.hpp"
#include "geo.hpp"
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace citsbike
{

/**
 * Ein Standort aus der Fahrt-Aufzeichnung der App, samt dem, was die App daraus abgeleitet hat.
 * Format: docs/aufzeichnung.md, Gegenstücke RideLog.kt und tools/ride/ride.py.
 */
struct RideFix
{
    // Sekunden ab Beginn der Aufzeichnung (monotone Uhr)
    double timeSeconds = 0.0;
    GeoPosition position;
    std::optional<double> speedMps;
    // Kurs des GNSS
    std::optional<double> bearingDeg;
    std::optional<double> accuracyMeters;
    std::optional<double> speedAccuracyMps;
    std::optional<double> bearingAccuracyDeg;
    std::optional<double> altitudeMeters;

    // Aus der F-Zeile: was die App zu diesem Standort gerechnet hat
    std::optional<double> fusedHeadingDeg;
    bool headingTrusted = false;
    std::optional<double> yawRateDegPerSec;

    /**
     * Kurs wie im Fahrbetrieb: der fusionierte, sobald er verlässlich ist, sonst der des GNSS
     */
    std::optional<double> heading() const
    {
        return headingTrusted && fusedHeadingDeg ? fusedHeadingDeg : bearingDeg;
    }

    /**
     * Als Positionsmeldung, wie die App sie zur Fahrtzeit geschickt hätte
     *
     * @param ageSeconds Alter, das die Meldung tragen soll
     */
    EgoReport toEgoReport(double ageSeconds = 0.0) const;
};

struct RideTrack
{
    std::string device;
    std::string appVersion;
    // Unixzeit in Millisekunden zum Beginn der Aufzeichnung; 0 wenn die Kopfzeile fehlte
    std::int64_t startUnixMs = 0;
    std::vector<RideFix> fixes;
    // Zeilen, die übersprungen wurden
    std::uint64_t skipped = 0;
    // true: Die Datei bricht mitten im Strom ab (App beendet, bevor sie geschlossen war)
    bool truncated = false;

    double durationSeconds() const
    {
        return fixes.size() < 2 ? 0.0 : fixes.back().timeSeconds - fixes.front().timeSeconds;
    }
};

/**
 * Liest eine Fahrt-Aufzeichnung. Unlesbare Zeilen werden übersprungen und gezählt, wie im
 * Python-Werkzeug: Eine abgebrochene Datei ist bis zur Bruchstelle verwertbar.
 *
 * @param path .ride oder .ride.gz
 * @throws std::runtime_error wenn die Kopfzeile fehlt oder die Datei nicht lesbar ist
 */
RideTrack readRideLog(const std::filesystem::path& path);

/**
 * Dieselbe Auswertung für einen schon entpackten Text (für Tests)
 */
RideTrack parseRideLog(std::string_view text);

} // namespace citsbike
