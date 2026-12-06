// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cstdint>
#include <istream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace citsbike
{

/**
 * Ein Sender aus "iw station dump" in stations.txt des Mitschnitts
 */
struct StationSample
{
    double systemTimeSeconds = 0.0;
    // MAC in Kleinbuchstaben, wie iw sie schreibt
    std::string mac;
    // Signal des zuletzt empfangenen Rahmens: gesamt und je Antenne (Empfangskette)
    std::optional<int> signalDbm;
    std::vector<int> chainSignalsDbm;
    std::optional<std::uint64_t> rxPackets;
};

/**
 * Liest Blöcke "@<Sekunden.Nanosekunden>" gefolgt von der Ausgabe von "iw dev its0 station dump"
 */
std::vector<StationSample> readStationLog(std::istream& input);

/**
 * "-70 [-72, -75] dBm" in Gesamtwert und Werte je Antenne
 */
bool parseSignal(std::string_view text, std::optional<int>& total, std::vector<int>& chains);

bool isMacAddress(std::string_view text);

} // namespace citsbike
