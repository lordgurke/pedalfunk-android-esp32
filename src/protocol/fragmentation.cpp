// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "fragmentation.hpp"
#include <algorithm>
#include <stdexcept>

namespace citsbike
{

namespace
{

constexpr std::uint8_t firstFlag = 0x80;
constexpr std::uint8_t lastFlag = 0x40;
constexpr std::uint8_t counterMask = 0x3F;

} // namespace

std::vector<std::vector<std::uint8_t>> Fragmenter::split(std::span<const std::uint8_t> message, std::size_t maxPacketSize)
{
    if (maxPacketSize < 2) {
        throw std::invalid_argument("BLE-Paketgröße zu klein");
    }
    const std::size_t payloadPerPacket = maxPacketSize - 1;
    const std::uint8_t counter = counter_;
    counter_ = static_cast<std::uint8_t>((counter_ + 1) & counterMask);

    std::vector<std::vector<std::uint8_t>> packets;
    std::size_t offset = 0;
    do {
        const std::size_t chunk = std::min(payloadPerPacket, message.size() - offset);
        std::uint8_t header = counter;
        if (offset == 0) {
            header |= firstFlag;
        }
        if (offset + chunk == message.size()) {
            header |= lastFlag;
        }
        std::vector<std::uint8_t> packet;
        packet.reserve(chunk + 1);
        packet.push_back(header);
        packet.insert(packet.end(), message.begin() + static_cast<std::ptrdiff_t>(offset),
                      message.begin() + static_cast<std::ptrdiff_t>(offset + chunk));
        packets.push_back(std::move(packet));
        offset += chunk;
    } while (offset < message.size());

    return packets;
}

void Reassembler::drop()
{
    if (counter_) {
        ++droppedMessages_;
    }
    buffer_.clear();
    counter_.reset();
}

std::optional<std::vector<std::uint8_t>> Reassembler::feed(std::span<const std::uint8_t> packet)
{
    if (packet.empty()) {
        return std::nullopt;
    }
    const std::uint8_t header = packet.front();
    const std::uint8_t counter = header & counterMask;
    const auto payload = packet.subspan(1);

    if (header & firstFlag) {
        // Neues erstes Paket verwirft eine evtl. halbe Nachricht
        drop();
        counter_ = counter;
    } else if (!counter_ || *counter_ != counter) {
        // Folgepaket ohne passenden Anfang: zählt einmal, egal ob ein Teilstück verworfen wird
        const bool hadPartial = counter_.has_value();
        drop();
        if (!hadPartial) {
            ++droppedMessages_;
        }
        return std::nullopt;
    }

    if (buffer_.size() + payload.size() > maxMessageSize_) {
        drop();
        return std::nullopt;
    }
    buffer_.insert(buffer_.end(), payload.begin(), payload.end());

    if (header & lastFlag) {
        std::vector<std::uint8_t> message = std::move(buffer_);
        buffer_.clear();
        counter_.reset();
        return message;
    }
    return std::nullopt;
}

} // namespace citsbike
