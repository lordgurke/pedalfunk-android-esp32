// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "pcap_reader.hpp"
#include <array>
#include <string>

namespace citsbike
{

namespace
{

constexpr std::uint32_t magicMicroseconds = 0xa1b2c3d4;
constexpr std::uint32_t magicNanoseconds = 0xa1b23c4d;
constexpr std::size_t fileHeaderBytes = 24;
constexpr std::size_t recordHeaderBytes = 16;

std::uint32_t littleEndian32(const std::uint8_t* bytes)
{
    return static_cast<std::uint32_t>(bytes[0]) | static_cast<std::uint32_t>(bytes[1]) << 8
        | static_cast<std::uint32_t>(bytes[2]) << 16 | static_cast<std::uint32_t>(bytes[3]) << 24;
}

std::uint32_t byteSwap32(std::uint32_t value)
{
    return (value >> 24) | ((value >> 8) & 0xff00) | ((value << 8) & 0xff0000) | (value << 24);
}

} // namespace

PcapReader::PcapReader(std::istream& input) :
    input_(input)
{
    std::array<std::uint8_t, fileHeaderBytes> header {};
    if (!input_.read(reinterpret_cast<char*>(header.data()), header.size())) {
        throw PcapError("pcap-Kopf unvollständig");
    }
    const std::uint32_t magic = littleEndian32(header.data());
    if (magic == magicMicroseconds || magic == magicNanoseconds) {
        nanoseconds_ = magic == magicNanoseconds;
    } else if (byteSwap32(magic) == magicMicroseconds || byteSwap32(magic) == magicNanoseconds) {
        swapped_ = true;
        nanoseconds_ = byteSwap32(magic) == magicNanoseconds;
    } else {
        throw PcapError("kein pcap (pcapng wird nicht unterstützt)");
    }
    linkType_ = read32(header.data() + 20) & 0x0fffffff;
}

std::uint32_t PcapReader::read32(const std::uint8_t* bytes) const
{
    const std::uint32_t value = littleEndian32(bytes);
    return swapped_ ? byteSwap32(value) : value;
}

std::optional<PcapFrame> PcapReader::next()
{
    std::array<std::uint8_t, recordHeaderBytes> header {};
    if (!input_.read(reinterpret_cast<char*>(header.data()), header.size())) {
        return std::nullopt;
    }
    const std::uint32_t seconds = read32(header.data());
    const std::uint32_t fraction = read32(header.data() + 4);
    const std::uint32_t capturedBytes = read32(header.data() + 8);
    if (capturedBytes > maximumFrameBytes) {
        throw PcapError("unplausible Rahmenlänge " + std::to_string(capturedBytes));
    }

    PcapFrame frame;
    frame.timeSeconds = seconds + fraction * (nanoseconds_ ? 1e-9 : 1e-6);
    frame.data.resize(capturedBytes);
    if (!input_.read(reinterpret_cast<char*>(frame.data.data()), capturedBytes)) {
        // tcpdump wurde mitten im Schreiben beendet
        return std::nullopt;
    }
    return frame;
}

} // namespace citsbike
