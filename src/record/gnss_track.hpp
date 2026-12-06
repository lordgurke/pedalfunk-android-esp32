// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "geo.hpp"
#include <istream>
#include <optional>
#include <string_view>
#include <vector>

namespace citsbike
{

/**
 * Eine Zeile aus gnss.jsonl des Mitschnitts: gpsd-TPV mit der Systemzeit, zu der gpspipe sie bekam
 */
struct GnssFix
{
    double systemTimeSeconds = 0.0;
    // Zeit laut GNSS (UTC); fehlt ohne Fix
    std::optional<double> gnssTimeSeconds;
    // gpsd: 0/1 = kein Fix, 2 = 2D, 3 = 3D
    int mode = 0;
    GeoPosition position;
    std::optional<double> speedMps;
    std::optional<double> trackDeg;
    // Nur aus USB-Mitschnitten: Der Kurs ist fusioniert und gilt auch im Stand (gpsd kennt das nicht)
    bool headingTrusted = false;

    bool hasFix() const { return mode >= 2; }
};

/**
 * Liest eine Zeile "<Datum> <Uhrzeit> <Sekunden.Mikrosekunden>: {TPV-JSON}" (gpspipe -w -uu)
 *
 * @return nullopt bei anderen Klassen, kaputten Zeilen oder unplausiblen Werten
 */
std::optional<GnssFix> parseGnssLine(std::string_view line);

std::vector<GnssFix> readGnssTrack(std::istream& input);

/**
 * "2026-10-16T19:15:59.200Z" in Sekunden seit 1970
 */
std::optional<double> parseIsoUtc(std::string_view text);

/**
 * Wie weit die Systemuhr neben der GNSS-Zeit lag (Median, GNSS minus System) – nullopt ohne Fix.
 * Damit lassen sich die pcap-Zeitstempel korrigieren, wenn der Pi ohne Netz mit falscher Uhr startete.
 * Die Verzögerung, mit der gpsd eine Position ausliefert (unter 0,1 s), steckt mit drin.
 */
std::optional<double> clockOffsetSeconds(const std::vector<GnssFix>& fixes);

} // namespace citsbike
