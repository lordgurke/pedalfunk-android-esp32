// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "esp_link.hpp"
#include <vanetza/access/ethertype.hpp>
#include <gtest/gtest.h>
#include <chrono>

using namespace citsbike;

namespace
{

using Bytes = std::vector<std::uint8_t>;

UsbStatusRecord status(bool radioReady, std::uint16_t channelMhz = 5900)
{
    UsbStatusRecord record;
    record.channelMhz = channelMhz;
    record.radioReady = radioReady;
    return record;
}

Bytes ethernet(std::uint16_t etherType)
{
    Bytes frame { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x02, 0xA1, 0xB2, 0xC3, 0xD4, 0xE5 };
    frame.push_back(static_cast<std::uint8_t>(etherType >> 8));
    frame.push_back(static_cast<std::uint8_t>(etherType));
    frame.insert(frame.end(), 40, 0x55);
    return frame;
}

Bytes frameRecord(const Bytes& dot11, bool hasFcs)
{
    UsbFrameRecord record;
    record.rssiDbm = -77;
    record.hasFcs = hasFcs;
    record.frame = dot11;
    return encodeUsbRecord(record);
}

} // namespace

TEST(EspLink, UpOnlyWithFreshStatusAndRadioReady)
{
    EspLink link;
    const TimePoint start = SteadyClock::now();
    EXPECT_FALSE(link.isUpAt(start));

    link.feed(encodeUsbRecord(status(true)), start);
    EXPECT_TRUE(link.isUpAt(start));
    EXPECT_TRUE(link.isUpAt(start + EspLink::statusTimeout));
    EXPECT_FALSE(link.isUpAt(start + EspLink::statusTimeout + std::chrono::milliseconds(1)));

    link.feed(encodeUsbRecord(status(false)), start + std::chrono::seconds(10));
    EXPECT_FALSE(link.isUpAt(start + std::chrono::seconds(10)));
}

TEST(EspLink, ReportsStatusOnlyWhenItChanges)
{
    EspLink link;
    std::vector<UsbStatusRecord> reported;
    link.setStatusListener([&reported](const UsbStatusRecord& record) { reported.push_back(record); });

    UsbStatusRecord counting = status(false);
    for (std::uint32_t iFor1 = 0; iFor1 < 3; ++iFor1) {
        counting.receivedFrames = iFor1;
        link.feed(encodeUsbRecord(counting));
    }
    link.feed(encodeUsbRecord(status(true)));
    link.feed(encodeUsbRecord(status(true, 5890)));

    ASSERT_EQ(reported.size(), 3u);
    EXPECT_FALSE(reported[0].radioReady);
    EXPECT_TRUE(reported[1].radioReady);
    EXPECT_EQ(reported[2].channelMhz, 5890);
    EXPECT_EQ(link.espStatus()->channelMhz, 5890);
}

TEST(EspLink, InjectsGeoNetworkingFramesAsEthernet)
{
    EspLink link;
    std::vector<vanetza::EthernetHeader> headers;
    link.setIndicationCallback([&headers](vanetza::CohesivePacket&&, const vanetza::EthernetHeader& header) {
        headers.push_back(header);
    });

    link.feed(frameRecord(ethernetToDot11(ethernet(etherTypeGeoNetworking), true), true));
    link.feed(frameRecord(ethernetToDot11(ethernet(etherTypeGeoNetworking), false), false));

    ASSERT_EQ(headers.size(), 2u);
    EXPECT_EQ(headers.front().source, (vanetza::MacAddress { 0x02, 0xA1, 0xB2, 0xC3, 0xD4, 0xE5 }));
    EXPECT_EQ(headers.front().type, vanetza::access::ethertype::GeoNetworking);
    EXPECT_EQ(link.receivedFrames(), 2u);
}

TEST(EspLink, DropsDamagedAndForeignFrames)
{
    EspLink link;
    int injected = 0;
    link.setIndicationCallback([&injected](vanetza::CohesivePacket&&, const vanetza::EthernetHeader&) { ++injected; });

    Bytes damaged = ethernetToDot11(ethernet(etherTypeGeoNetworking), true);
    damaged[30] ^= 0x01;
    link.feed(frameRecord(damaged, true));
    link.feed(frameRecord(ethernetToDot11(ethernet(0x0800), false), false));

    EXPECT_EQ(injected, 0);
    const EspLinkStatistics statistics = link.linkStatistics();
    EXPECT_EQ(statistics.fcsErrors, 1u);
    EXPECT_EQ(statistics.rejected.at(Dot11Rejection::otherEthertype), 1u);
    EXPECT_EQ(statistics.stream.records, 2u);
}

/**
 * Die Positionen eines Mitschnitts (Typ 0x11) stammen nicht vom ESP. Ohne ausdrücklich gesetzten
 * Listener dürfen sie nicht in die Bewertung – das ist der Fahrbetrieb.
 */
TEST(EspLink, IgnoresCapturePositionsUnlessListenerIsSet)
{
    UsbPositionRecord position;
    position.writerTimeMicros = 1'000'000;
    position.latitudeDeg = 51.2720970;
    position.longitudeDeg = 7.1943830;
    position.speedMps = 4.25;
    position.headingDeg = 183.47;
    position.accuracyMeters = 6.5;
    position.accelerationMps2 = -2.4;
    const Bytes encoded = encodeUsbRecord(position);

    EspLink link;
    link.feed(encoded);
    EXPECT_EQ(link.linkStatistics().positions, 0u);
    EXPECT_EQ(link.linkStatistics().positionsIgnored, 1u);

    std::vector<UsbPositionRecord> received;
    link.setCapturePositionListener([&received](const UsbPositionRecord& record) { received.push_back(record); });
    link.feed(encoded);

    ASSERT_EQ(received.size(), 1u);
    EXPECT_NEAR(received.front().latitudeDeg, 51.2720970, 1e-7);
    EXPECT_EQ(link.linkStatistics().positions, 1u);
    EXPECT_EQ(link.linkStatistics().positionsIgnored, 1u);

    const EgoReport report = toEgoReport(received.front());
    EXPECT_NEAR(report.position.latitudeDeg, 51.2720970, 1e-7);
    EXPECT_NEAR(*report.speedMps, 4.25, 0.01);
    EXPECT_NEAR(*report.headingDeg, 183.47, 0.01);
    // Bremsen gehört zur Lage, die die Engine unterwegs hatte
    EXPECT_NEAR(*report.accelerationMps2, -2.4, 0.005);
    EXPECT_EQ(report.ageSeconds, 0.0);
    EXPECT_FALSE(report.simulated);
    // Muss die Prüfung von its-rx bestehen, sonst verwirft RemoteEgoSource sie
    EXPECT_FALSE(validateEgoReport(report, EgoReportLimits {}).has_value());
}

/**
 * Eine Position ersetzt keinen Status: Der Link gilt weiter als nicht bereit.
 */
TEST(EspLink, CapturePositionDoesNotBringLinkUp)
{
    EspLink link;
    link.setCapturePositionListener([](const UsbPositionRecord&) {});
    UsbPositionRecord position;
    position.latitudeDeg = 51.0;
    position.longitudeDeg = 7.0;
    link.feed(encodeUsbRecord(position));
    EXPECT_FALSE(link.isUp());
}
