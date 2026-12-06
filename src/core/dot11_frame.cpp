// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "dot11_frame.hpp"
#include "crc32.hpp"
#include <algorithm>
#include <array>

namespace citsbike
{

namespace
{

constexpr std::size_t minimumHeaderSize = 24;
constexpr std::size_t fcsSize = 4;
constexpr std::size_t macSize = 6;
constexpr std::array<std::uint8_t, 6> llcSnapHeader { 0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00 };

constexpr int frameTypeData = 2;
constexpr std::uint8_t subtypeQosFlag = 0x8;
constexpr std::uint8_t subtypeNoDataFlag = 0x4;
constexpr std::uint8_t flagToDs = 0x01;
constexpr std::uint8_t flagFromDs = 0x02;
constexpr std::uint8_t flagProtected = 0x40;
constexpr std::uint8_t flagOrder = 0x80;

} // namespace

const char* dot11RejectionKey(Dot11Rejection rejection)
{
    switch (rejection) {
        case Dot11Rejection::tooLarge: return "too-large";
        case Dot11Rejection::tooShort: return "too-short";
        case Dot11Rejection::protocolVersion: return "protocol-version";
        case Dot11Rejection::notData: return "not-data";
        case Dot11Rejection::noPayload: return "no-payload";
        case Dot11Rejection::encrypted: return "encrypted";
        case Dot11Rejection::fourAddress: return "four-address";
        case Dot11Rejection::noLlc: return "no-llc";
        case Dot11Rejection::notSnap: return "not-snap";
        case Dot11Rejection::otherEthertype: return "other-ethertype";
    }
    return "unknown";
}

std::span<const std::uint8_t> stripFcs(std::span<const std::uint8_t> frame)
{
    if (frame.size() <= minimumHeaderSize + fcsSize) {
        return frame;
    }
    const auto body = frame.first(frame.size() - fcsSize);
    const auto fcs = frame.last(fcsSize);
    // Die FCS steht little-endian am Ende
    const std::uint32_t transmitted = static_cast<std::uint32_t>(fcs[0]) | static_cast<std::uint32_t>(fcs[1]) << 8
        | static_cast<std::uint32_t>(fcs[2]) << 16 | static_cast<std::uint32_t>(fcs[3]) << 24;
    return crc32(body) == transmitted ? body : frame;
}

Dot11Conversion dot11ToEthernet(std::span<const std::uint8_t> input)
{
    if (input.size() > maximumDot11FrameSize) {
        return Dot11Rejection::tooLarge;
    }
    const auto frame = stripFcs(input);
    if (frame.size() < minimumHeaderSize) {
        return Dot11Rejection::tooShort;
    }

    const std::uint8_t frameControl = frame[0];
    const std::uint8_t flags = frame[1];
    if ((frameControl & 0x03) != 0) {
        return Dot11Rejection::protocolVersion;
    }
    const int frameType = (frameControl >> 2) & 0x03;
    const std::uint8_t subtype = (frameControl >> 4) & 0x0F;
    if (frameType != frameTypeData) {
        return Dot11Rejection::notData;
    }
    if (subtype & subtypeNoDataFlag) {
        return Dot11Rejection::noPayload;
    }
    if (flags & flagProtected) {
        return Dot11Rejection::encrypted;
    }

    const bool toDs = flags & flagToDs;
    const bool fromDs = flags & flagFromDs;
    if (toDs && fromDs) {
        return Dot11Rejection::fourAddress;
    }
    const auto address1 = frame.subspan(4, macSize);
    const auto address2 = frame.subspan(10, macSize);
    const auto address3 = frame.subspan(16, macSize);
    // Ohne DS-Flags (OCB/IBSS) senden ITS-G5-Stationen
    const auto destination = toDs ? address3 : address1;
    const auto source = fromDs ? address3 : address2;

    std::size_t headerSize = minimumHeaderSize;
    if (subtype & subtypeQosFlag) {
        headerSize += 2;
        if (flags & flagOrder) {
            // HT-Control-Feld
            headerSize += 4;
        }
    }

    const auto body = frame.subspan(std::min(headerSize, frame.size()));
    if (body.size() < llcSnapHeader.size() + 2) {
        return Dot11Rejection::noLlc;
    }
    if (!std::equal(llcSnapHeader.begin(), llcSnapHeader.end(), body.begin())) {
        return Dot11Rejection::notSnap;
    }
    const std::uint16_t etherType = static_cast<std::uint16_t>(body[6] << 8 | body[7]);
    if (etherType != etherTypeGeoNetworking) {
        return Dot11Rejection::otherEthertype;
    }

    std::vector<std::uint8_t> ethernet;
    ethernet.reserve(2 * macSize + body.size() - llcSnapHeader.size());
    ethernet.insert(ethernet.end(), destination.begin(), destination.end());
    ethernet.insert(ethernet.end(), source.begin(), source.end());
    // EtherType und Nutzlast direkt hinter LLC/SNAP
    ethernet.insert(ethernet.end(), body.begin() + llcSnapHeader.size(), body.end());
    return ethernet;
}

std::vector<std::uint8_t> ethernetToDot11(std::span<const std::uint8_t> ethernet, bool withFcs,
                                          Dot11DataFrame kind)
{
    constexpr std::size_t ethernetHeaderSize = 2 * macSize + 2;
    if (ethernet.size() < ethernetHeaderSize) {
        return {};
    }
    const bool qos = kind == Dot11DataFrame::qos;
    std::vector<std::uint8_t> frame;
    frame.reserve(minimumHeaderSize + 2 + llcSnapHeader.size() + ethernet.size() + fcsSize);
    // Data, keine DS-Flags, Duration 0; Subtype 8 ist QoS Data, 0 ist Data
    frame.insert(frame.end(), { static_cast<std::uint8_t>(qos ? 0x88 : 0x08), 0x00, 0x00, 0x00 });
    frame.insert(frame.end(), ethernet.begin(), ethernet.begin() + 2 * macSize);
    // BSSID: Wildcard (OCB), dann Sequence Control – und nur bei QoS das QoS Control dahinter
    frame.insert(frame.end(), macSize, 0xFF);
    frame.insert(frame.end(), { 0x00, 0x00 });
    if (qos) {
        frame.insert(frame.end(), { 0x00, 0x00 });
    }
    frame.insert(frame.end(), llcSnapHeader.begin(), llcSnapHeader.end());
    // EtherType und Nutzlast
    frame.insert(frame.end(), ethernet.begin() + 2 * macSize, ethernet.end());
    if (withFcs) {
        const std::uint32_t fcs = crc32(frame);
        for (std::size_t iFor1 = 0; iFor1 < fcsSize; ++iFor1) {
            frame.push_back(static_cast<std::uint8_t>(fcs >> (8 * iFor1)));
        }
    }
    return frame;
}

} // namespace citsbike
