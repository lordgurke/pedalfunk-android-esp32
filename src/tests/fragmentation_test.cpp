// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "fragmentation.hpp"
#include <gtest/gtest.h>
#include <numeric>

using namespace citsbike;

namespace
{

std::vector<std::uint8_t> sequence(std::size_t size)
{
    std::vector<std::uint8_t> data(size);
    std::iota(data.begin(), data.end(), static_cast<std::uint8_t>(0));
    return data;
}

} // namespace

TEST(Fragmentation, SmallMessageIsOnePacket)
{
    Fragmenter fragmenter;
    const auto packets = fragmenter.split(sequence(10), 20);
    ASSERT_EQ(packets.size(), 1u);
    EXPECT_EQ(packets[0].size(), 11u);
    EXPECT_EQ(packets[0][0] & 0xC0, 0xC0); // erstes und letztes Paket
}

TEST(Fragmentation, RoundTripOverManyPackets)
{
    Fragmenter fragmenter;
    Reassembler reassembler;
    const auto message = sequence(1000);
    const auto packets = fragmenter.split(message, 244);
    ASSERT_EQ(packets.size(), 5u); // 243 Nutzbytes je Paket

    std::optional<std::vector<std::uint8_t>> result;
    for (const auto& packet : packets) {
        EXPECT_FALSE(result.has_value());
        result = reassembler.feed(packet);
    }
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, message);
}

TEST(Fragmentation, EmptyMessageStillProducesOnePacket)
{
    Fragmenter fragmenter;
    Reassembler reassembler;
    const auto packets = fragmenter.split(std::vector<std::uint8_t> {}, 20);
    ASSERT_EQ(packets.size(), 1u);
    const auto result = reassembler.feed(packets[0]);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result->empty());
}

TEST(Fragmentation, TornMessageIsDroppedAndNextOneWorks)
{
    Fragmenter fragmenter;
    Reassembler reassembler;
    const auto first = fragmenter.split(sequence(100), 30);
    const auto second = fragmenter.split(sequence(50), 30);

    // Nur Anfang der ersten Nachricht, dann die zweite komplett
    reassembler.feed(first[0]);
    std::optional<std::vector<std::uint8_t>> result;
    for (const auto& packet : second) {
        result = reassembler.feed(packet);
    }
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->size(), 50u);
    EXPECT_EQ(reassembler.droppedMessages(), 1u);
}

TEST(Fragmentation, OrphanPacketAndOversizeAreRejected)
{
    Fragmenter fragmenter;
    Reassembler reassembler(64);
    const auto packets = fragmenter.split(sequence(100), 30);
    EXPECT_FALSE(reassembler.feed(packets[1]).has_value());

    std::optional<std::vector<std::uint8_t>> result;
    for (const auto& packet : packets) {
        result = reassembler.feed(packet);
    }
    EXPECT_FALSE(result.has_value());
    EXPECT_GE(reassembler.droppedMessages(), 2u);
}
