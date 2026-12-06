// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cstdint>
#include <istream>
#include <optional>
#include <stdexcept>
#include <vector>

namespace citsbike
{

class PcapError : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

struct PcapFrame
{
    // Zeitstempel aus dem pcap: Sekunden seit 1970 (UTC), so wie die Uhr des Aufzeichnenden ging
    double timeSeconds = 0.0;
    std::vector<std::uint8_t> data;
};

/**
 * Liest klassische pcap-Dateien (Mikro- und Nanosekunden, beide Byte-Reihenfolgen), wie tcpdump sie schreibt.
 * pcapng wird nicht unterstützt.
 */
class PcapReader
{
public:
    static constexpr std::uint32_t linkTypeEthernet = 1;
    // Schutz gegen kaputte Dateien: mehr schreibt tcpdump nie (Standard-Snaplen)
    static constexpr std::uint32_t maximumFrameBytes = 262144;

    /**
     * Liest den Dateikopf
     *
     * @throws PcapError bei unbekanntem Format
     */
    explicit PcapReader(std::istream& input);

    std::uint32_t linkType() const { return linkType_; }

    /**
     * @return nächster Rahmen, nullopt am Dateiende (auch bei einem abgeschnittenen letzten Rahmen)
     * @throws PcapError bei unplausiblen Längen
     */
    std::optional<PcapFrame> next();

private:
    std::uint32_t read32(const std::uint8_t* bytes) const;

    std::istream& input_;
    bool swapped_ = false;
    bool nanoseconds_ = false;
    std::uint32_t linkType_ = 0;
};

} // namespace citsbike
