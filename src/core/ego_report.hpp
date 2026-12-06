// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "geo.hpp"
#include <optional>
#include <string_view>

namespace citsbike
{

/**
 * Positionsmeldung eines externen Geräts (Smartphone).
 *
 * Statt eines absoluten Zeitstempels wird das Alter der Position übertragen:
 * Der Pi hat ohne Internet/GNSS keine verlässliche Uhrzeit, das Alter ist
 * dagegen auf dem Smartphone mit einer monotonen Uhr messbar.
 */
struct EgoReport
{
    GeoPosition position;
    std::optional<double> speedMps;
    std::optional<double> headingDeg;
    std::optional<double> accuracyMeters;
    /*
     * Güte von Geschwindigkeit und Kurs. Das Smartphone kennt beide (speedAccuracy, bearingAccuracy)
     * und die Fahrt-Aufzeichnung hält sie fest; die Live-Meldung überträgt sie noch nicht.
     * Nur zum Senden gebraucht, für die eigene Bewertung nicht.
     */
    std::optional<double> speedAccuracyMps;
    std::optional<double> headingAccuracyDeg;
    double ageSeconds = 0.0;
    // Drehrate um die Hochachse, positiv = nach links (wie ETSI YawRate); z.B. aus dem Gyroskop
    std::optional<double> yawRateDegPerSec;
    // Längsbeschleunigung des Rads, negativ = bremst; aus dem Accelerometer, nur wenn die App ihr traut
    std::optional<double> accelerationMps2;
    // true: Der Kurs stimmt auch im Stand (Sensorfusion oder Simulation), nicht nur aus der Bewegung
    bool headingTrusted = false;
    // true: fest eingestellte Position zum Testen. Hat Vorrang vor dem GNSS am Pi und wird als Simulation gekennzeichnet.
    bool simulated = false;
};

struct EgoReportLimits
{
    double maxAgeSeconds = 3.0;
    double maxAccuracyMeters = 50.0;
    double maxSpeedMps = 40.0;
    double maxYawRateDegPerSec = 180.0;
    double maxAccelerationMps2 = 15.0;
    double maxSpeedAccuracyMps = 50.0;
    double maxHeadingAccuracyDeg = 360.0;
};

/**
 * Prüft Wertebereiche und Plausibilität
 *
 * @return nullopt wenn gültig, sonst ein kurzer Fehlergrund
 */
std::optional<std::string_view> validateEgoReport(const EgoReport& report, const EgoReportLimits& limits);

} // namespace citsbike
