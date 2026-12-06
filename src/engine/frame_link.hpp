// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <vanetza/dcc/interface.hpp>
#include <vanetza/net/cohesive_packet.hpp>
#include <vanetza/net/ethernet_header.hpp>
#include <cstdint>
#include <functional>

namespace citsbike
{

/**
 * Link-Layer unter dem GN-Router von ItsReceiver: liefert empfangene Rahmen und nimmt
 * Sendeanforderungen entgegen (die ein reiner Empfänger verwirft).
 *
 * Im Betrieb ist das RxOnlyLink (Raw-Socket), in der Auswertung von Mitschnitten ein Link, der pcap-Rahmen einspeist.
 */
class FrameLink : public vanetza::dcc::RequestInterface
{
public:
    using IndicationCallback = std::function<void(vanetza::CohesivePacket&&, const vanetza::EthernetHeader&)>;

    virtual void setIndicationCallback(IndicationCallback callback) = 0;

    virtual std::uint64_t receivedFrames() const = 0;
    virtual std::uint64_t suppressedTransmissions() const = 0;

    /**
     * false, solange das Interface fehlt (z.B. Funkkarte nicht gesteckt)
     */
    virtual bool isUp() const = 0;
};

} // namespace citsbike
