// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

/*
 * 802.11 nach Ethernet wie in der MQTT-Brücke – dieselben Fälle wie tools/mqtt-bridge/test_frames.py
 */

#include "crc32.hpp"
#include "dot11_frame.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <string_view>

using namespace citsbike;

namespace
{

using Bytes = std::vector<std::uint8_t>;

const Bytes broadcast(6, 0xFF);
const Bytes source { 0x02, 0xA1, 0xB2, 0xC3, 0xD4, 0xE5 };
const Bytes bssid(6, 0xFF);
const Bytes geoNetworking { 0x89, 0x47 };
const Bytes llcSnap { 0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00 };

Bytes join(std::initializer_list<Bytes> parts)
{
    Bytes result;
    for (const Bytes& part : parts) {
        result.insert(result.end(), part.begin(), part.end());
    }
    return result;
}

Bytes payload()
{
    Bytes bytes(64);
    for (std::size_t iFor1 = 0; iFor1 < bytes.size(); ++iFor1) {
        bytes[iFor1] = static_cast<std::uint8_t>(iFor1);
    }
    return bytes;
}

Bytes expectedEthernet()
{
    return join({ broadcast, source, geoNetworking, payload() });
}

struct FrameParts
{
    std::uint8_t frameControl = 0x88;
    std::uint8_t flags = 0x00;
    Bytes address1 = broadcast;
    Bytes address2 = source;
    Bytes address3 = bssid;
    // QoS-Control
    Bytes extraHeader { 0x00, 0x00 };
    Bytes body = join({ llcSnap, geoNetworking, payload() });
};

Bytes dot11(const FrameParts& parts = {})
{
    return join({ Bytes { parts.frameControl, parts.flags, 0, 0 }, parts.address1, parts.address2, parts.address3,
                  Bytes { 0, 0 }, parts.extraHeader, parts.body });
}

Bytes withFcs(Bytes frame)
{
    const std::uint32_t fcs = crc32(frame);
    for (int iFor1 = 0; iFor1 < 4; ++iFor1) {
        frame.push_back(static_cast<std::uint8_t>(fcs >> (8 * iFor1)));
    }
    return frame;
}

Bytes converted(const Bytes& frame)
{
    const Dot11Conversion result = dot11ToEthernet(frame);
    const auto* ethernet = std::get_if<Bytes>(&result);
    if (!ethernet) {
        ADD_FAILURE() << "abgelehnt: " << dot11RejectionKey(std::get<Dot11Rejection>(result));
        return {};
    }
    return *ethernet;
}

std::string_view rejection(const Bytes& frame)
{
    const Dot11Conversion result = dot11ToEthernet(frame);
    const auto* reason = std::get_if<Dot11Rejection>(&result);
    return reason ? dot11RejectionKey(*reason) : "angenommen";
}

} // namespace

TEST(Crc32, MatchesCheckValueOfIeee8023)
{
    const std::string_view text = "123456789";
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(text.data());
    EXPECT_EQ(crc32({ bytes, text.size() }), 0xCBF43926u);
    EXPECT_EQ(crc32({}), 0u);
}

TEST(Dot11Frame, QosDataWithAndWithoutFcs)
{
    EXPECT_EQ(converted(dot11()), expectedEthernet());
    EXPECT_EQ(converted(withFcs(dot11())), expectedEthernet());
}

TEST(Dot11Frame, PlainDataFrame)
{
    EXPECT_EQ(converted(dot11({ .frameControl = 0x08, .extraHeader = {} })), expectedEthernet());
}

TEST(Dot11Frame, QosWithHtControl)
{
    EXPECT_EQ(converted(dot11({ .flags = 0x80, .extraHeader = Bytes(6, 0) })), expectedEthernet());
}

TEST(Dot11Frame, AddressesFollowDsFlags)
{
    // From-DS: Quelle aus Adresse 3
    EXPECT_EQ(converted(dot11({ .flags = 0x02, .address2 = bssid, .address3 = source })), expectedEthernet());
    // To-DS: Ziel aus Adresse 3
    EXPECT_EQ(converted(dot11({ .flags = 0x01, .address1 = bssid, .address3 = broadcast })), expectedEthernet());
}

TEST(Dot11Frame, RoundTripThroughEthernetToDot11)
{
    const Bytes reference = dot11();
    for (const bool fcs : { true, false }) {
        const Bytes frame = ethernetToDot11(expectedEthernet(), fcs);
        // Wie die Brücke: QoS-Daten, Adresse 1 = Ziel, Adresse 2 = Quelle, BSSID Wildcard
        EXPECT_EQ(Bytes(frame.begin(), frame.begin() + 26), Bytes(reference.begin(), reference.begin() + 26));
        EXPECT_EQ(converted(frame), expectedEthernet());
    }
    EXPECT_TRUE(ethernetToDot11(Bytes(13, 0), false).empty());
}

/**
 * Der Sendeweg über den ESP braucht Non-QoS: esp_wifi_80211_tx() lehnt QoS-Data ab, gemessen
 * 0 von 250 Rahmen gegen 195 von 195 (docs/senden.md).
 */
TEST(Dot11Frame, NonQosFramesAreTwoBytesShorterAndKeepTheirPayload)
{
    const Bytes qos = ethernetToDot11(expectedEthernet(), false);
    const Bytes plain = ethernetToDot11(expectedEthernet(), false, Dot11DataFrame::nonQos);

    // Subtype 8 (QoS Data) gegen 0 (Data) – daran erkennt der Treiber, was er annehmen darf
    EXPECT_EQ(qos.at(0), 0x88);
    EXPECT_EQ(plain.at(0), 0x08);
    // Das QoS Control fällt weg: 24 statt 26 Byte Kopf
    EXPECT_EQ(qos.size(), plain.size() + 2);
    // Adressen und Sequence Control bleiben, nur die zwei Byte dahinter fehlen
    EXPECT_EQ(Bytes(plain.begin() + 2, plain.begin() + 24), Bytes(qos.begin() + 2, qos.begin() + 24));
    // Und die Nutzlast ist dieselbe
    EXPECT_EQ(Bytes(plain.begin() + 24, plain.end()), Bytes(qos.begin() + 26, qos.end()));
}

/**
 * Der eigene Empfangsweg nimmt beide Arten: dot11ToEthernet() rechnet den QoS-Versatz nur, wenn
 * das Bit steht. Ein Rahmen, den wir senden, ist also von uns auch wieder lesbar.
 */
TEST(Dot11Frame, RoundTripWorksWithoutQosToo)
{
    for (const bool fcs : { true, false }) {
        const Bytes frame = ethernetToDot11(expectedEthernet(), fcs, Dot11DataFrame::nonQos);
        EXPECT_EQ(converted(frame), expectedEthernet());
    }
    EXPECT_TRUE(ethernetToDot11(Bytes(13, 0), false, Dot11DataFrame::nonQos).empty());
}

TEST(Dot11Frame, RejectsNonDataFrames)
{
    // Beacon, Control, QoS Null
    EXPECT_EQ(rejection(dot11({ .frameControl = 0x80 })), "not-data");
    EXPECT_EQ(rejection(dot11({ .frameControl = 0xD4 })), "not-data");
    EXPECT_EQ(rejection(dot11({ .frameControl = 0xC8 })), "no-payload");
}

TEST(Dot11Frame, RejectsEncryptedAndFourAddress)
{
    EXPECT_EQ(rejection(dot11({ .flags = 0x40 })), "encrypted");
    EXPECT_EQ(rejection(dot11({ .flags = 0x03 })), "four-address");
}

TEST(Dot11Frame, RejectsForeignPayload)
{
    EXPECT_EQ(rejection(dot11({ .body = join({ llcSnap, Bytes { 0x08, 0x00 }, payload() }) })), "other-ethertype");
    EXPECT_EQ(rejection(dot11({ .body = join({ Bytes { 0xE0, 0xE0, 0x03 }, payload() }) })), "not-snap");
    EXPECT_EQ(rejection(dot11({ .body = llcSnap })), "no-llc");
}

TEST(Dot11Frame, RejectsGarbage)
{
    EXPECT_EQ(rejection({}), "too-short");
    EXPECT_EQ(rejection(Bytes(10, 0x88)), "too-short");
    EXPECT_EQ(rejection(Bytes(5000, 0)), "too-large");
    EXPECT_EQ(rejection(dot11({ .frameControl = 0x89 })), "protocol-version");
}

TEST(Dot11Frame, TruncatedFramesOfAnyLengthAreRejectedCleanly)
{
    const Bytes frame = withFcs(dot11());
    for (std::size_t iFor1 = 0; iFor1 < frame.size(); ++iFor1) {
        const Bytes truncated(frame.begin(), frame.begin() + static_cast<std::ptrdiff_t>(iFor1));
        const Dot11Conversion result = dot11ToEthernet(truncated);
        if (const auto* ethernet = std::get_if<Bytes>(&result)) {
            // Angenommen nur mit vollständigem Kopf; der Rest ist Nutzlast, ggf. mit Teilen der ungültigen FCS
            const Bytes header = join({ broadcast, source, geoNetworking });
            ASSERT_GE(ethernet->size(), header.size());
            EXPECT_TRUE(std::equal(header.begin(), header.end(), ethernet->begin()));
        }
    }
}

TEST(Dot11Frame, StripFcsKeepsFramesWithoutFcs)
{
    const Bytes plain = dot11();
    const Bytes withChecksum = withFcs(plain);
    const auto strippedPlain = stripFcs(plain);
    const auto strippedWithChecksum = stripFcs(withChecksum);
    EXPECT_EQ(Bytes(strippedPlain.begin(), strippedPlain.end()), plain);
    EXPECT_EQ(Bytes(strippedWithChecksum.begin(), strippedWithChecksum.end()), plain);
}
