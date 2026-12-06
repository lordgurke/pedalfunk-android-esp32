// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "btp_port_counter.hpp"
#include "frame_link.hpp"
#include "geo.hpp"
#include "observations.hpp"
#include "traffic_light.hpp"
#include "receiver_statistics.hpp"
#include "runtime_driver.hpp"
#include <vanetza/btp/data_interface.hpp>
#include <vanetza/btp/port_dispatcher.hpp>
#include <vanetza/common/position_provider.hpp>
#include <vanetza/geonet/mib.hpp>
#include <vanetza/geonet/router.hpp>
#include <vanetza/net/mac_address.hpp>
#include <vanetza/net/packet.hpp>
#include <vanetza/security/security_entity.hpp>
#include <cstdint>
#include <functional>
#include <memory>

namespace citsbike
{

/**
 * Ein BTP-Paket, wie es aus dem GN-Router kommt – vor der Dekodierung der Nachricht
 */
struct BtpIndication
{
    std::uint16_t destinationPort = 0;
    // GN-Adresse des Absenders: MID (meist die MAC) und Stationstyp laut GeoNetworking-Kopf
    vanetza::MacAddress sourceMid;
    int sourceStationType = 0;
    // Position des Absenders laut GeoNetworking-Kopf
    GeoPosition sourcePosition;
};

/**
 * GN-Router (ohne Beacons, ohne Senden) + BTP-Dispatcher für CAM, DENM, SPATEM und MAPEM.
 *
 * Signaturen werden aktuell NICHT geprüft (Dummy-Verify), die Nachrichten
 * sind aber trotzdem korrekt entpackt.
 */
class ItsReceiver
{
public:
    using CamHandler = std::function<void(const CamObservation&, double latencySeconds)>;
    using DenmHandler = std::function<void(const DenmObservation&)>;
    using SpatHandler = std::function<void(const SpatObservation&)>;
    using MapHandler = std::function<void(const MapObservation&)>;
    using BtpHandler = std::function<void(const BtpIndication&)>;

    ItsReceiver(RuntimeDriver& trigger, FrameLink& link, vanetza::PositionProvider& positioning, bool useGenerationTime);
    ~ItsReceiver();

    void onCam(CamHandler handler) { camHandler_ = std::move(handler); }
    void onDenm(DenmHandler handler) { denmHandler_ = std::move(handler); }
    void onSpat(SpatHandler handler) { spatHandler_ = std::move(handler); }
    void onMap(MapHandler handler) { mapHandler_ = std::move(handler); }
    /**
     * Jedes BTP-Paket, auch auf Ports ohne Handler – vor den Handlern der Nachricht
     */
    void onBtp(BtpHandler handler) { btpHandler_ = std::move(handler); }

    ReceiverStatistics statistics() const;
    bool radioUp() const { return link_.isUp(); }

private:
    class PortHandler;
    class PortTap;

    void indicate(vanetza::CohesivePacket&& packet, const vanetza::EthernetHeader& header);
    void updatePositionVector();
    void handleCam(const vanetza::UpPacket& packet);
    void handleDenm(const vanetza::UpPacket& packet);
    void handleSpatem(const vanetza::UpPacket& packet);
    void handleMapem(const vanetza::UpPacket& packet);
    double latencyFromGenerationDeltaTime(std::uint16_t generationDeltaTime) const;

    RuntimeDriver& trigger_;
    FrameLink& link_;
    vanetza::PositionProvider& positioning_;
    bool useGenerationTime_;
    vanetza::geonet::MIB mib_;
    std::unique_ptr<vanetza::security::SecurityEntity> securityEntity_;
    vanetza::geonet::Router router_;
    vanetza::btp::PortDispatcher dispatcher_;
    std::unique_ptr<PortHandler> camPortHandler_;
    std::unique_ptr<PortHandler> denmPortHandler_;
    std::unique_ptr<PortHandler> spatemPortHandler_;
    std::unique_ptr<PortHandler> mapemPortHandler_;
    // Zählt alle BTP-Pakete je Zielport, auch die ohne Handler
    BtpPortCounter portCounter_;
    std::unique_ptr<PortTap> portTap_;
    CamHandler camHandler_;
    DenmHandler denmHandler_;
    SpatHandler spatHandler_;
    MapHandler mapHandler_;
    BtpHandler btpHandler_;

    std::uint64_t camCount_ = 0;
    std::uint64_t denmCount_ = 0;
    std::uint64_t spatemCount_ = 0;
    std::uint64_t mapemCount_ = 0;
    std::uint64_t undecodableCount_ = 0;
    std::uint64_t routerDrops_ = 0;
};

} // namespace citsbike
