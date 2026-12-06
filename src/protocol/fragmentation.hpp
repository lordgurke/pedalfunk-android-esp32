// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace citsbike
{

/**
 * Aufteilung von Nachrichten auf BLE-Pakete (Notification/Indication/Write).
 *
 * Jedes Paket beginnt mit einem Header-Byte:
 *   Bit 7 = erstes Paket, Bit 6 = letztes Paket, Bit 0..5 = Nachrichtenzähler (mod 64)
 * BLE liefert Pakete einer Verbindung geordnet und verlustfrei (Link Layer),
 * daher reicht der Zähler zur Erkennung abgerissener Nachrichten.
 */
class Fragmenter
{
public:
    /**
     * @param maxPacketSize nutzbare Paketgröße (ATT-MTU - 3), mindestens 2
     */
    std::vector<std::vector<std::uint8_t>> split(std::span<const std::uint8_t> message, std::size_t maxPacketSize);

private:
    std::uint8_t counter_ = 0;
};

class Reassembler
{
public:
    explicit Reassembler(std::size_t maxMessageSize = 4096) : maxMessageSize_(maxMessageSize) {}

    /**
     * @return vollständige Nachricht, sobald das letzte Paket eingetroffen ist
     */
    std::optional<std::vector<std::uint8_t>> feed(std::span<const std::uint8_t> packet);

    std::uint64_t droppedMessages() const { return droppedMessages_; }

private:
    void drop();

    std::size_t maxMessageSize_;
    std::vector<std::uint8_t> buffer_;
    std::optional<std::uint8_t> counter_;
    std::uint64_t droppedMessages_ = 0;
};

} // namespace citsbike
