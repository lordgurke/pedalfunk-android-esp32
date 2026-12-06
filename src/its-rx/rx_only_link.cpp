// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "rx_only_link.hpp"
#include <vanetza/access/ethertype.hpp>
#include <linux/if_packet.h>
#include <net/if.h>
#include <sys/socket.h>
#include <chrono>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace citsbike
{

namespace
{

constexpr std::size_t maximumFrameSize = 2048;
constexpr auto reopenInterval = std::chrono::seconds(5);

boost::asio::generic::raw_protocol::endpoint createEndpoint(const std::string& interfaceName)
{
    const unsigned interfaceIndex = if_nametoindex(interfaceName.c_str());
    if (interfaceIndex == 0) {
        throw std::runtime_error(std::string("Unbekanntes Netzwerk-Interface: ") + interfaceName);
    }

    sockaddr_ll address {};
    address.sll_family = AF_PACKET;
    // net() liefert den Wert bereits in Netzwerk-Byte-Order
    address.sll_protocol = vanetza::access::ethertype::GeoNetworking.net();
    address.sll_ifindex = static_cast<int>(interfaceIndex);
    return boost::asio::generic::raw_protocol::endpoint(&address, sizeof(address));
}

} // namespace

RxOnlyLink::RxOnlyLink(boost::asio::io_context& ioContext, const std::string& interfaceName) :
    interfaceName_(interfaceName),
    socket_(ioContext),
    retryTimer_(ioContext),
    receiveBuffer_(maximumFrameSize, 0x00)
{
    tryOpen();
}

void RxOnlyLink::tryOpen()
{
    try {
        const auto endpoint = createEndpoint(interfaceName_);
        socket_.open(boost::asio::generic::raw_protocol(AF_PACKET, vanetza::access::ethertype::GeoNetworking.net()));
        socket_.bind(endpoint);
        up_ = true;
        if (downReported_) {
            std::cerr << "Funk-Interface " << interfaceName_ << " ist jetzt verfügbar\n";
            downReported_ = false;
        }
        startReceive();
    } catch (const std::exception& exception) {
        // Nur beim Zustandswechsel melden, nicht bei jedem Versuch
        if (!downReported_) {
            std::cerr << "Funk-Interface nicht verfügbar (" << exception.what() << ") – versuche es weiter\n";
            downReported_ = true;
        }
        scheduleReopen();
    }
}

void RxOnlyLink::scheduleReopen()
{
    up_ = false;
    boost::system::error_code ignored;
    socket_.close(ignored);
    retryTimer_.expires_after(reopenInterval);
    retryTimer_.async_wait([this](const boost::system::error_code& timerError) {
        if (!timerError) {
            tryOpen();
        }
    });
}

void RxOnlyLink::request(const vanetza::dcc::DataRequest&, std::unique_ptr<vanetza::ChunkPacket>)
{
    ++suppressedTransmissions_;
}

void RxOnlyLink::setIndicationCallback(IndicationCallback callback)
{
    callback_ = std::move(callback);
}

void RxOnlyLink::startReceive()
{
    socket_.async_receive_from(
        boost::asio::buffer(receiveBuffer_), senderEndpoint_,
        [this](const boost::system::error_code& errorCode, std::size_t receivedBytes) {
            onReceive(errorCode, receivedBytes);
        });
}

void RxOnlyLink::onReceive(const boost::system::error_code& errorCode, std::size_t receivedBytes)
{
    if (errorCode == boost::asio::error::operation_aborted) {
        return;
    }

    if (errorCode) {
        // Interface down oder verschwunden: Socket neu aufbauen statt busy-loopen
        if (!downReported_) {
            std::cerr << "Funk-Interface " << interfaceName_ << " ausgefallen (" << errorCode.message() << ") – versuche es weiter\n";
            downReported_ = true;
        }
        scheduleReopen();
        return;
    }

    // Eigene ausgehende Frames (z.B. auf lo doppelt sichtbar) ignorieren
    sockaddr_ll senderAddress {};
    std::memcpy(&senderAddress, senderEndpoint_.data(), std::min<std::size_t>(senderEndpoint_.size(), sizeof(senderAddress)));
    const bool isOutgoing = senderAddress.sll_pkttype == PACKET_OUTGOING;

    if (!isOutgoing && receivedBytes >= vanetza::EthernetHeader::length_bytes) {
        ++receivedFrames_;
        vanetza::ByteBuffer frame(receiveBuffer_.begin(), receiveBuffer_.begin() + receivedBytes);
        vanetza::CohesivePacket packet(std::move(frame), vanetza::OsiLayer::Physical);
        packet.set_boundary(vanetza::OsiLayer::Physical, 0);
        packet.set_boundary(vanetza::OsiLayer::Link, vanetza::EthernetHeader::length_bytes);

        const auto linkRange = packet[vanetza::OsiLayer::Link];
        const vanetza::EthernetHeader header = vanetza::decode_ethernet_header(linkRange.begin(), linkRange.end());
        if (callback_) {
            callback_(std::move(packet), header);
        }
    }

    startReceive();
}

} // namespace citsbike
