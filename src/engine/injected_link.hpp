// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "frame_link.hpp"
#include <vanetza/net/ethernet_header.hpp>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>

namespace citsbike
{

/**
 * Link ohne eigene Funkkarte: Die Rahmen kommen per Aufruf (Mitschnitt, ESP32 per USB).
 * Verwirft wie RxOnlyLink alles, was der Router senden will.
 */
class InjectedLink : public FrameLink
{
public:
    void request(const vanetza::dcc::DataRequest&, std::unique_ptr<vanetza::ChunkPacket>) override { ++suppressed_; }
    void setIndicationCallback(IndicationCallback callback) override { callback_ = std::move(callback); }
    std::uint64_t receivedFrames() const override { return received_; }
    std::uint64_t suppressedTransmissions() const override { return suppressed_; }
    bool isUp() const override { return up_; }

    /**
     * Ob die Funkquelle empfangsbereit ist (Mitschnitt: immer, ESP32: laut dessen Status)
     */
    void setUp(bool up) { up_ = up; }

    /**
     * Ethernet-II-Rahmen einspeisen; zu kurze werden verworfen
     */
    void inject(std::span<const std::uint8_t> frame)
    {
        if (frame.size() < vanetza::EthernetHeader::length_bytes) {
            return;
        }
        ++received_;
        vanetza::CohesivePacket packet(vanetza::ByteBuffer(frame.begin(), frame.end()), vanetza::OsiLayer::Physical);
        packet.set_boundary(vanetza::OsiLayer::Physical, 0);
        packet.set_boundary(vanetza::OsiLayer::Link, vanetza::EthernetHeader::length_bytes);
        const auto linkRange = packet[vanetza::OsiLayer::Link];
        const vanetza::EthernetHeader header = vanetza::decode_ethernet_header(linkRange.begin(), linkRange.end());
        if (callback_) {
            callback_(std::move(packet), header);
        }
    }

private:
    IndicationCallback callback_;
    std::uint64_t received_ = 0;
    std::uint64_t suppressed_ = 0;
    bool up_ = false;
};

} // namespace citsbike
