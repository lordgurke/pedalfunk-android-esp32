// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "frame_link.hpp"
#include <vanetza/dcc/data_request.hpp>
#include <vanetza/net/chunk_packet.hpp>
#include <boost/asio/generic/raw_protocol.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/steady_timer.hpp>
#include <atomic>
#include <cstdint>
#include <string>

namespace citsbike
{

/**
 * Link-Layer, der ausschließlich empfängt.
 *
 * Alle Sendeanforderungen des GN-Routers (Beacons, Forwarding) werden verworfen –
 * es geht garantiert nichts auf den Kanal. Empfangen wird per AF_PACKET-Raw-Socket,
 * gefiltert auf EtherType 0x8947 (GeoNetworking).
 *
 * Fehlt das Interface (Karte nicht gesteckt, Treiber noch nicht geladen), läuft its-rx
 * trotzdem weiter und versucht es periodisch erneut – BLE/Status bleiben erreichbar.
 */
class RxOnlyLink : public FrameLink
{
public:
    RxOnlyLink(boost::asio::io_context& ioContext, const std::string& interfaceName);

    /**
     * Verwirft das Paket (Empfangsbetrieb)
     */
    void request(const vanetza::dcc::DataRequest& request, std::unique_ptr<vanetza::ChunkPacket> packet) override;

    void setIndicationCallback(IndicationCallback callback) override;

    std::uint64_t receivedFrames() const override { return receivedFrames_; }
    std::uint64_t suppressedTransmissions() const override { return suppressedTransmissions_; }

    /**
     * false, solange das Interface fehlt (z.B. Funkkarte nicht gesteckt) – es wird weiter versucht
     */
    bool isUp() const override { return up_; }

private:
    void tryOpen();
    void scheduleReopen();
    void startReceive();
    void onReceive(const boost::system::error_code& errorCode, std::size_t receivedBytes);

    std::string interfaceName_;
    bool up_ = false;
    bool downReported_ = false;
    boost::asio::generic::raw_protocol::socket socket_;
    boost::asio::steady_timer retryTimer_;
    boost::asio::generic::raw_protocol::endpoint senderEndpoint_;
    vanetza::ByteBuffer receiveBuffer_;
    IndicationCallback callback_;
    std::atomic<std::uint64_t> receivedFrames_ { 0 };
    std::atomic<std::uint64_t> suppressedTransmissions_ { 0 };
};

} // namespace citsbike
