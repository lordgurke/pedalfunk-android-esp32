// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

/*
 * its-sim – erzeugt synthetische CAMs/DENMs für Bench-Tests von its-rx.
 *
 * Zwei Betriebsarten: das eingebaute Kreuzungsszenario um eine feste Position, oder mit --play eine
 * Zeitleiste aus tools/scenario (aufgezeichnete Fahrt des Rads plus Fahrzeuge). Beim Abspielen bekommt
 * its-rx auch die Position des Rads, über denselben WebSocket wie von einem Smartphone.
 *
 * Sendet ausschließlich auf kabelgebundenen/virtuellen Interfaces (lo, veth, ...).
 * WLAN-Interfaces werden verweigert, damit nie versehentlich auf 5,9 GHz gefunkt wird.
 */
#include "geo.hpp"
#include "timeline.hpp"
#include "time_trigger.hpp"
#include <vanetza/access/ethertype.hpp>
#include "asn1_bits.hpp"
#include "cam_encoder.hpp"
#include "cam_state.hpp"
#include <vanetza/asn1/cam.hpp>
#include <vanetza/asn1/denm.hpp>
#include <vanetza/asn1/mapem.hpp>
#include <vanetza/asn1/spatem.hpp>
// asn1c deklariert verschachtelte Typen nur vorwärts – hier vollständig einbinden
#include <vanetza/asn1/its/Connection.h>
#include <vanetza/asn1/its/ConnectsToList.h>
#include <vanetza/asn1/its/GenericLane.h>
#include <vanetza/asn1/its/IntersectionGeometry.h>
#include <vanetza/asn1/its/IntersectionGeometryList.h>
#include <vanetza/asn1/its/IntersectionState.h>
#include <vanetza/asn1/its/MovementEvent.h>
#include <vanetza/asn1/its/MovementState.h>
#include <vanetza/asn1/its/NodeOffsetPointXY.h>
#include <vanetza/asn1/its/NodeSetXY.h>
#include <vanetza/asn1/its/NodeXY.h>
#include <vanetza/asn1/its/TimeChangeDetails.h>
#include <vanetza/btp/header.hpp>
#include <vanetza/btp/header_conversion.hpp>
#include <vanetza/btp/ports.hpp>
#include <vanetza/common/its_aid.hpp>
#include <vanetza/dcc/data_request.hpp>
#include <vanetza/dcc/interface.hpp>
#include <vanetza/facilities/cam_functions.hpp>
#include <vanetza/geonet/data_confirm.hpp>
#include <vanetza/geonet/data_request.hpp>
#include <vanetza/geonet/mib.hpp>
#include <vanetza/geonet/router.hpp>
#include <vanetza/net/packet.hpp>
#include <vanetza/net/ethernet_header.hpp>
#include <vanetza/net/osi_layer.hpp>
#include <vanetza/security/delegating_security_entity.hpp>
#include <vanetza/security/v3/sign_service.hpp>
#include <vanetza/security/verify_service.hpp>
#include <boost/asio/generic/raw_protocol.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/json.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/signal_set.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/program_options.hpp>
#include <linux/if_packet.h>
#include <net/if.h>
#include <sys/socket.h>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <optional>
#include <regex>
#include <vector>

using namespace citsbike;
namespace po = boost::program_options;

namespace
{

constexpr std::int64_t leapSecondsSince2004Ms = 5000;
constexpr auto camInterval = std::chrono::milliseconds(100);
constexpr int denmEveryNthTick = 10;

/**
 * Interface-Name validieren und WLAN ausschließen
 */
void ensureWiredInterface(const std::string& interfaceName)
{
    // Strenges Muster verhindert u.a. Pfad-Tricks beim sysfs-Lookup
    static const std::regex validName("^[A-Za-z0-9_.-]{1,15}$");
    if (!std::regex_match(interfaceName, validName)) {
        throw std::invalid_argument("Ungültiger Interface-Name");
    }
    const std::filesystem::path sysfs = std::filesystem::path("/sys/class/net") / interfaceName;
    if (std::filesystem::exists(sysfs / "wireless") || std::filesystem::exists(sysfs / "phy80211")) {
        throw std::invalid_argument("its-sim sendet nicht auf WLAN-Interfaces: " + interfaceName);
    }
}

/**
 * Sende-Link für den Simulator: Ethernet-Frames per AF_PACKET
 */
class RawTxLink : public vanetza::dcc::RequestInterface
{
public:
    RawTxLink(boost::asio::io_context& ioContext, const std::string& interfaceName) :
        socket_(ioContext)
    {
        const unsigned interfaceIndex = if_nametoindex(interfaceName.c_str());
        if (interfaceIndex == 0) {
            throw std::runtime_error("Unbekanntes Interface: " + interfaceName);
        }
        sockaddr_ll address {};
        address.sll_family = AF_PACKET;
        address.sll_protocol = vanetza::access::ethertype::GeoNetworking.net();
        address.sll_ifindex = static_cast<int>(interfaceIndex);
        socket_.open(boost::asio::generic::raw_protocol(AF_PACKET, vanetza::access::ethertype::GeoNetworking.net()));
        socket_.bind(boost::asio::generic::raw_protocol::endpoint(&address, sizeof(address)));
    }

    void request(const vanetza::dcc::DataRequest& request, std::unique_ptr<vanetza::ChunkPacket> packet) override
    {
        using namespace vanetza;
        packet->layer(OsiLayer::Link) = create_ethernet_header(request.destination, request.source, request.ether_type);

        std::array<ByteBuffer, layerCount> layerBuffers;
        std::array<boost::asio::const_buffer, layerCount> constBuffers;
        for (auto layer : osi_layer_range<OsiLayer::Physical, OsiLayer::Application>()) {
            const auto index = distance(OsiLayer::Physical, layer);
            packet->layer(layer).convert(layerBuffers[index]);
            constBuffers[index] = boost::asio::buffer(layerBuffers[index]);
        }
        socket_.send(constBuffers);
    }

private:
    static constexpr std::size_t layerCount = vanetza::num_osi_layers(vanetza::OsiLayer::Physical, vanetza::OsiLayer::Application);
    boost::asio::generic::raw_protocol::socket socket_;
};

/**
 * GeoNetworking-Router samt Kodierung der Nachrichten
 */
class Transmitter
{
public:
    Transmitter(TimeTrigger& trigger, RawTxLink& link, const GeoPosition& origin) :
        trigger_(trigger),
        mib_(createMib()),
        securityEntity_(createSecurityEntity(trigger.runtime())),
        router_(trigger.runtime(), mib_)
    {
        router_.set_address(mib_.itsGnLocalGnAddr);
        router_.set_security_entity(securityEntity_.get());
        router_.set_access_interface(&link);
        // Startwert; die Position je Nachricht setzt send() aus der Stelle der sendenden Station
        router_.update_position(positionFix(origin));
    }

    void sendCam(const CamState& state)
    {
        vanetza::asn1::r1::Cam message = encodeCam(state, timestampIts());
        std::string error;
        if (!message.validate(error)) {
            throw std::runtime_error("Ungültige CAM: " + error);
        }
        send(std::move(message), vanetza::btp::ports::CAM, vanetza::aid::CA, state.position);
    }

    /**
     * Baustellen-Meldung einer Straßenstation an der angegebenen Stelle
     */
    void sendDenm(const GeoPosition& eventPosition)
    {
        vanetza::asn1::r1::Denm message;
        message->header.protocolVersion = 2;
        message->header.messageID = ItsPduHeader__messageID_denm;
        message->header.stationID = 2001;

        auto& management = message->denm.management;
        management.actionID.originatingStationID = 2001;
        management.actionID.sequenceNumber = 1;
        asn_int642INTEGER(&management.detectionTime, timestampIts());
        asn_int642INTEGER(&management.referenceTime, timestampIts());
        vanetza::facilities::copy(positionFix(eventPosition), management.eventPosition);
        management.stationType = StationType_roadSideUnit;

        auto* situation = vanetza::asn1::allocate<SituationContainer_t>();
        situation->informationQuality = 3;
        situation->eventType.causeCode = CauseCodeType_roadworks;
        situation->eventType.subCauseCode = 0;
        message->denm.situation = situation;

        std::string error;
        if (!message.validate(error)) {
            throw std::runtime_error("Ungültige DENM: " + error);
        }
        send(std::move(message), vanetza::btp::ports::DENM, vanetza::aid::DEN, eventPosition);
    }

    /**
     * Geometrie einer simulierten Ampel: eine Zufahrt mit einem Fahrstreifen, je Fahrtrichtung eine Ausfahrt.
     * Der Referenzpunkt liegt in der Kreuzungsmitte, die Haltlinie davor.
     */
    /**
     * Mitte der Kreuzung, ein Stück hinter der Haltlinie: Referenzpunkt der Geometrie und die Stelle,
     * an der die Anlage im Szenario sendet
     */
    static GeoPosition intersectionCenter(const TimelineTrafficLight& light)
    {
        const LocalPoint ahead = headingToUnitVector(light.approachHeadingDeg);
        const LocalProjection atStopLine(light.stopLine);
        return atStopLine.unproject(LocalPoint { ahead.east * centerDistanceMeters, ahead.north * centerDistanceMeters });
    }

    void sendMapem(const TimelineTrafficLight& light)
    {
        const LocalPoint ahead = headingToUnitVector(light.approachHeadingDeg);
        const LocalProjection atStopLine(light.stopLine);
        const GeoPosition center = intersectionCenter(light);

        vanetza::asn1::Mapem message;
        message->header.protocolVersion = 2;
        message->header.messageID = ItsPduHeader__messageID_mapem;
        message->header.stationID = light.stationId;
        message->map.msgIssueRevision = 1;

        auto* intersection = vanetza::asn1::allocate<IntersectionGeometry_t>();
        intersection->id.id = light.intersectionId;
        intersection->revision = 1;
        intersection->refPoint.lat = std::lround(center.latitudeDeg * 1e7);
        intersection->refPoint.Long = std::lround(center.longitudeDeg * 1e7);

        // Fahrstreifen als zwei Knoten: Beginn relativ zur Mitte, dann ein Stück in `direction` weiter
        const auto addLane = [intersection](long laneId, bool ingress, const LocalPoint& start, const LocalPoint& direction) {
            auto* lane = vanetza::asn1::allocate<GenericLane_t>();
            lane->laneID = laneId;
            // LaneDirection: Bit 0 Zufahrt, Bit 1 Ausfahrt; LaneSharing: Bit 3 Kfz, Bit 7 Radverkehr
            setBits(lane->laneAttributes.directionalUse, 2, { ingress ? 0u : 1u });
            setBits(lane->laneAttributes.sharedWith, 10, { 3u, 7u });
            lane->laneAttributes.laneType.present = LaneTypeAttributes_PR_vehicle;
            setBits(lane->laneAttributes.laneType.choice.vehicle, 8, {});
            lane->nodeList.present = NodeListXY_PR_nodes;
            for (const LocalPoint& offset : { start, LocalPoint { direction.east * laneLengthMeters, direction.north * laneLengthMeters } }) {
                auto* node = vanetza::asn1::allocate<NodeXY_t>();
                node->delta.present = NodeOffsetPointXY_PR_node_XY6;
                node->delta.choice.node_XY6.x = std::lround(offset.east * 100.0);
                node->delta.choice.node_XY6.y = std::lround(offset.north * 100.0);
                ASN_SEQUENCE_ADD(&lane->nodeList.choice.nodes, node);
            }
            ASN_SEQUENCE_ADD(&intersection->laneSet, lane);
            return lane;
        };

        GenericLane_t* ingress = addLane(ingressLaneId, true,
            LocalPoint { -ahead.east * centerDistanceMeters, -ahead.north * centerDistanceMeters },
            LocalPoint { -ahead.east, -ahead.north });
        ingress->ingressApproach = vanetza::asn1::allocate<ApproachID_t>();
        *ingress->ingressApproach = 1;
        ingress->connectsTo = vanetza::asn1::allocate<ConnectsToList_t>();

        // AllowedManeuvers: Bit 0 geradeaus, Bit 1 links, Bit 2 rechts
        struct Exit
        {
            unsigned flag;
            unsigned maneuverBit;
            double turnDeg;
        };
        long egressLaneId = ingressLaneId + 1;
        for (const Exit& exit : { Exit { timelineManeuverLeft, 1, -90.0 }, Exit { timelineManeuverStraight, 0, 0.0 },
                                  Exit { timelineManeuverRight, 2, 90.0 } }) {
            if ((light.maneuvers & exit.flag) == 0) {
                continue;
            }
            const LocalPoint direction = headingToUnitVector(light.approachHeadingDeg + exit.turnDeg);
            addLane(egressLaneId, false,
                LocalPoint { direction.east * centerDistanceMeters, direction.north * centerDistanceMeters }, direction);

            auto* connection = vanetza::asn1::allocate<Connection_t>();
            connection->connectingLane.lane = egressLaneId;
            connection->connectingLane.maneuver = vanetza::asn1::allocate<AllowedManeuvers_t>();
            setBits(*connection->connectingLane.maneuver, 12, { exit.maneuverBit });
            connection->signalGroup = vanetza::asn1::allocate<SignalGroupID_t>();
            *connection->signalGroup = signalGroupId;
            ASN_SEQUENCE_ADD(ingress->connectsTo, connection);
            ++egressLaneId;
        }

        message->map.intersections = vanetza::asn1::allocate<IntersectionGeometryList_t>();
        ASN_SEQUENCE_ADD(message->map.intersections, intersection);

        std::string error;
        if (!message.validate(error)) {
            throw std::runtime_error("Ungültige MAPEM: " + error);
        }
        send(std::move(message), vanetza::btp::ports::TOPO, vanetza::aid::RLT, center);
    }

    /**
     * Signalzustand einer simulierten Ampel, je nach Einstellung mit Restzeit.
     * Die Restzeit steht als Zeitmarke gegen die Uhr der Anlage in der Nachricht – hier die Systemuhr.
     */
    void sendSpatem(const TimelineTrafficLight& light, const TimelineTrafficLight::State& state)
    {
        using namespace std::chrono;
        const auto now = system_clock::now();
        const auto today = floor<days>(now);
        const year_month_day date { today };
        const auto yearStart = sys_days { date.year() / January / 1 };
        const long minuteOfYear = static_cast<long>(duration_cast<minutes>(now - yearStart).count());
        const long millisecondOfMinute = static_cast<long>(duration_cast<milliseconds>(now - floor<minutes>(now)).count());

        vanetza::asn1::Spatem message;
        message->header.protocolVersion = 2;
        message->header.messageID = ItsPduHeader__messageID_spatem;
        message->header.stationID = light.stationId;

        auto* intersection = vanetza::asn1::allocate<IntersectionState_t>();
        intersection->id.id = light.intersectionId;
        intersection->revision = 1;
        setBits(intersection->status, 16, {});
        intersection->moy = vanetza::asn1::allocate<MinuteOfTheYear_t>();
        *intersection->moy = minuteOfYear;
        intersection->timeStamp = vanetza::asn1::allocate<DSecond_t>();
        *intersection->timeStamp = millisecondOfMinute;

        auto* movement = vanetza::asn1::allocate<MovementState_t>();
        movement->signalGroup = signalGroupId;
        auto* event = vanetza::asn1::allocate<MovementEvent_t>();
        event->eventState = static_cast<long>(state.signal);
        if (light.countdown != TimelineCountdown::none) {
            // TimeMark: Zehntelsekunden seit Beginn der laufenden Stunde
            const auto end = now + duration_cast<system_clock::duration>(duration<double>(state.remainingSeconds));
            const long endTenths = static_cast<long>(duration_cast<milliseconds>(end - floor<hours>(end)).count() / 100);
            event->timing = vanetza::asn1::allocate<TimeChangeDetails_t>();
            event->timing->minEndTime = endTenths;
            if (light.countdown == TimelineCountdown::exact) {
                event->timing->maxEndTime = vanetza::asn1::allocate<TimeMark_t>();
                *event->timing->maxEndTime = endTenths;
            }
        }
        ASN_SEQUENCE_ADD(&movement->state_time_speed, event);
        ASN_SEQUENCE_ADD(&intersection->states, movement);
        ASN_SEQUENCE_ADD(&message->spat.intersections, intersection);

        std::string error;
        if (!message.validate(error)) {
            throw std::runtime_error("Ungültige SPATEM: " + error);
        }
        send(std::move(message), vanetza::btp::ports::SPAT, vanetza::aid::TLM, intersectionCenter(light));
    }

private:
    // Simulierte Ampeln: Haltlinie so weit vor der Kreuzungsmitte, Fahrstreifen so lang
    static constexpr double centerDistanceMeters = 12.0;
    static constexpr double laneLengthMeters = 40.0;
    static constexpr long ingressLaneId = 1;
    static constexpr long signalGroupId = 1;

    static vanetza::geonet::MIB createMib()
    {
        vanetza::geonet::MIB mib;
        vanetza::MacAddress address { 0x02, 0x00, 0x5E, 0x10, 0x00, 0x01 };
        mib.itsGnLocalGnAddr.mid(address);
        mib.itsGnLocalGnAddr.is_manually_configured(true);
        mib.itsGnLocalAddrConfMethod = vanetza::geonet::AddrConfMethod::Managed;
        mib.itsGnProtocolVersion = 1;
        mib.itsGnSecurity = true;
        mib.vanetzaDisableBeaconing = true;
        return mib;
    }

    static std::unique_ptr<vanetza::security::SecurityEntity> createSecurityEntity(const vanetza::Runtime& runtime)
    {
        namespace security = vanetza::security;
        // Dummy-Signatur im v3-Format (TS 103 097 v1.3.1) – wie reale Nachrichten, nur ohne gültige Kette
        return std::make_unique<security::DelegatingSecurityEntity>(
            std::make_unique<security::v3::DummySignService>(runtime),
            std::make_unique<security::DummyVerifyService>(security::VerificationReport::Success, security::CertificateValidity::valid()));
    }

    vanetza::PositionFix positionFix(const GeoPosition& position) const
    {
        using namespace vanetza::units;
        vanetza::PositionFix fix;
        fix.timestamp = trigger_.runtime().now();
        fix.latitude = position.latitudeDeg * degree;
        fix.longitude = position.longitudeDeg * degree;
        fix.confidence.semi_major = 3.0 * si::meter;
        fix.confidence.semi_minor = 3.0 * si::meter;
        return fix;
    }

    std::int64_t timestampIts() const
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            trigger_.runtime().now().time_since_epoch()).count() + leapSecondsSince2004Ms;
    }

    /**
     * @param senderPosition Stelle, an der die sendende Station steht – sie steht im GeoNetworking-Kopf.
     *        Ein Router bedient hier alle Stationen des Szenarios, also gehört sie zu jeder Nachricht
     *        einzeln und nicht an den Router als Ganzes.
     */
    template<typename Message>
    void send(Message&& message, vanetza::btp::port_type port, vanetza::ItsAid itsAid,
              const GeoPosition& senderPosition)
    {
        router_.update_position(positionFix(senderPosition));

        auto packet = std::make_unique<vanetza::DownPacket>();
        packet->layer(vanetza::OsiLayer::Application) = std::move(message);

        vanetza::btp::HeaderB btpHeader;
        btpHeader.destination_port = port;
        btpHeader.destination_port_info = vanetza::host_cast<std::uint16_t>(0);
        packet->layer(vanetza::OsiLayer::Transport) = btpHeader;

        vanetza::geonet::ShbDataRequest request(mib_);
        request.upper_protocol = vanetza::geonet::UpperProtocol::BTP_B;
        request.communication_profile = vanetza::geonet::CommunicationProfile::ITS_G5;
        request.its_aid = itsAid;

        const auto confirm = router_.request(request, std::move(packet));
        if (!confirm.accepted()) {
            std::cerr << "Router hat Sendeanforderung abgelehnt\n";
        }
    }

    TimeTrigger& trigger_;
    vanetza::geonet::MIB mib_;
    std::unique_ptr<vanetza::security::SecurityEntity> securityEntity_;
    vanetza::geonet::Router router_;
};

struct SimulatedVehicle
{
    std::uint32_t stationId;
    long stationType;
    LocalPoint start;
    double headingDeg;
    double speedMps;
    double lengthMeters;
    double widthMeters;
    bool emergency;
};

/**
 * Eingebautes Szenario: vier Fahrzeuge und eine Baustelle um eine feste Position, in Schleife
 */
class Simulator
{
public:
    Simulator(boost::asio::io_context& ioContext, TimeTrigger& trigger, Transmitter& transmitter,
              const GeoPosition& origin, double periodSeconds, bool withDenm) :
        timer_(ioContext), trigger_(trigger), transmitter_(transmitter), projection_(origin), origin_(origin),
        periodSeconds_(periodSeconds), withDenm_(withDenm),
        startTime_(std::chrono::steady_clock::now())
    {
        vehicles_ = {
            // Kreuzt von Westen kommend genau die Ego-Position (50 km/h)
            { 1001, StationType_passengerCar, { -120.0, 0.0 }, 90.0, 13.9, 4.6, 1.85, false },
            // Parallelstraße 25 m nördlich, Gegenrichtung – kein Konflikt
            { 1002, StationType_passengerCar, { 150.0, 25.0 }, 270.0, 13.9, 4.6, 1.85, false },
            // Rettungswagen mit Blaulicht, passiert 8 m östlich
            { 1003, StationType_specialVehicles, { 8.0, -150.0 }, 0.0, 16.0, 7.0, 2.3, true },
            // LKW kreuzt von rechts, knapp vor dem Rad (~17 s nach Periodenbeginn)
            { 1004, StationType_heavyTruck, { 200.0, -2.0 }, 270.0, 12.0, 16.5, 2.55, false },
        };
        schedule();
    }

private:
    void schedule()
    {
        timer_.expires_after(camInterval);
        timer_.async_wait([this](const boost::system::error_code& errorCode) {
            if (errorCode) {
                return;
            }
            tick();
            schedule();
        });
    }

    void tick()
    {
        trigger_.schedule();
        const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - startTime_).count();
        const double scenarioTime = std::fmod(elapsed, periodSeconds_);

        for (const auto& vehicle : vehicles_) {
            const LocalPoint direction = headingToUnitVector(vehicle.headingDeg);
            CamState state;
            state.stationId = vehicle.stationId;
            state.stationType = toStationType(vehicle.stationType);
            state.position = projection_.unproject(LocalPoint {
                vehicle.start.east + direction.east * vehicle.speedMps * scenarioTime,
                vehicle.start.north + direction.north * vehicle.speedMps * scenarioTime });
            state.headingDeg = vehicle.headingDeg;
            state.speedMps = vehicle.speedMps;
            state.lengthMeters = vehicle.lengthMeters;
            state.widthMeters = vehicle.widthMeters;
            state.emergency = vehicle.emergency;
            // Die Fahrzeuge des eingebauten Szenarios fahren geradeaus; ohne Angabe meldete
            // die CAM "nicht verfügbar" statt der Drehrate null
            state.yawRateDegPerSec = 0.0;
            transmitter_.sendCam(state);
        }
        if (withDenm_ && (tickCount_++ % denmEveryNthTick) == 0) {
            // Baustelle 150 m nördlich der Ego-Position
            transmitter_.sendDenm(projection_.unproject(LocalPoint { 0.0, 150.0 }));
        }
        trigger_.schedule();
    }

    boost::asio::steady_timer timer_;
    TimeTrigger& trigger_;
    Transmitter& transmitter_;
    LocalProjection projection_;
    GeoPosition origin_;
    double periodSeconds_;
    bool withDenm_;
    std::vector<SimulatedVehicle> vehicles_;
    std::chrono::steady_clock::time_point startTime_;
    unsigned tickCount_ = 0;
};

/**
 * Schickt its-rx die Position des Rads über dessen WebSocket – derselbe Weg wie vom Smartphone (Nachricht "ego").
 *
 * Fehlt die Verbindung, wird sie höchstens einmal pro Sekunde neu versucht; die Simulation läuft weiter.
 */
class EgoFeed
{
public:
    /**
     * @param withYawRate Drehrate mitschicken, wie ein Smartphone mit Gyroskop (its-rx rechnet die eigene Bahn dann als Bogen)
     */
    EgoFeed(boost::asio::io_context& ioContext, const std::string& host, std::uint16_t port, bool withYawRate) :
        ioContext_(ioContext),
        endpoint_(boost::asio::ip::make_address(host), port),
        hostHeader_(host + ":" + std::to_string(port)),
        withYawRate_(withYawRate)
    {
    }

    void send(const TimelineEgoSample& sample)
    {
        if (!connected_ && !connect()) {
            return;
        }
        boost::json::object message {
            { "type", "ego" },
            { "lat", sample.position.latitudeDeg },
            { "lon", sample.position.longitudeDeg },
            { "speed", sample.speedMps },
            { "heading", sample.headingDeg },
            { "accuracy", 2.0 },
            { "ageMs", 0 },
            // Kurs stammt aus der aufgezeichneten Spur und gilt auch im Stand
            { "headingTrusted", true },
        };
        if (withYawRate_) {
            message["yawRate"] = sample.yawRateDegPerSec;
        }
        boost::beast::error_code errorCode;
        stream_->write(boost::asio::buffer(boost::json::serialize(message)), errorCode);
        if (errorCode) {
            drop("Senden", errorCode);
        }
    }

    bool connected() const { return connected_; }

private:
    using Stream = boost::beast::websocket::stream<boost::asio::ip::tcp::socket>;

    bool connect()
    {
        const auto now = std::chrono::steady_clock::now();
        if (now < nextAttempt_) {
            return false;
        }
        nextAttempt_ = now + std::chrono::seconds(1);

        stream_ = std::make_shared<Stream>(ioContext_);
        boost::beast::error_code errorCode;
        stream_->next_layer().connect(endpoint_, errorCode);
        if (!errorCode) {
            stream_->handshake(hostHeader_, "/ws", errorCode);
        }
        if (errorCode) {
            if (!failureReported_) {
                std::cerr << "its-rx nicht erreichbar (" << hostHeader_ << "): " << errorCode.message() << " – versuche es weiter\n";
                failureReported_ = true;
            }
            return false;
        }
        connected_ = true;
        failureReported_ = false;
        std::cout << "Position des Rads geht an its-rx (" << hostHeader_ << ")\n";
        // Ohne Lagebild-Strom; was sonst kommt (Status, Events), wird gelesen und verworfen
        stream_->write(boost::asio::buffer(std::string(R"({"type":"subscribe","live":false})")), errorCode);
        drain(stream_);
        return !errorCode;
    }

    void drain(const std::shared_ptr<Stream>& stream)
    {
        auto buffer = std::make_shared<boost::beast::flat_buffer>();
        stream->async_read(*buffer, [this, stream, buffer](boost::beast::error_code errorCode, std::size_t) {
            if (errorCode) {
                if (stream == stream_ && connected_) {
                    drop("Verbindung", errorCode);
                }
                return;
            }
            drain(stream);
        });
    }

    void drop(const char* what, const boost::beast::error_code& errorCode)
    {
        std::cerr << "its-rx: " << what << " fehlgeschlagen (" << errorCode.message() << ")\n";
        connected_ = false;
        boost::beast::error_code ignored;
        stream_->next_layer().close(ignored);
    }

    boost::asio::io_context& ioContext_;
    boost::asio::ip::tcp::endpoint endpoint_;
    std::string hostHeader_;
    bool withYawRate_;
    std::shared_ptr<Stream> stream_;
    bool connected_ = false;
    bool failureReported_ = false;
    std::chrono::steady_clock::time_point nextAttempt_;
};

/**
 * Spielt eine Zeitleiste in Echtzeit ab: CAMs der Fahrzeuge aufs Interface, Position des Rads an its-rx
 */
class TimelinePlayer
{
public:
    TimelinePlayer(boost::asio::io_context& ioContext, TimeTrigger& trigger, Transmitter& transmitter, EgoFeed* egoFeed,
                   Timeline timeline, bool loop) :
        ioContext_(ioContext), timer_(ioContext), trigger_(trigger), transmitter_(transmitter), egoFeed_(egoFeed),
        timeline_(std::move(timeline)), loop_(loop), active_(timeline_.vehicles.size(), false),
        startTime_(std::chrono::steady_clock::now())
    {
        std::cout << "Szenario \"" << timeline_.name << "\": " << timeline_.durationSeconds << " s, "
                  << timeline_.vehicles.size() << " Fahrzeug(e), " << timeline_.trafficLights.size() << " Ampel(n)\n";
        schedule();
    }

private:
    void schedule()
    {
        timer_.expires_after(camInterval);
        timer_.async_wait([this](const boost::system::error_code& errorCode) {
            if (errorCode) {
                return;
            }
            if (tick()) {
                schedule();
            }
        });
    }

    /**
     * @return false, wenn das Szenario zu Ende ist
     */
    bool tick()
    {
        trigger_.schedule();
        double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - startTime_).count();
        if (seconds > timeline_.durationSeconds) {
            if (!loop_) {
                std::cout << "Szenario beendet\n";
                ioContext_.stop();
                return false;
            }
            std::cout << "Szenario beginnt von vorn\n";
            startTime_ = std::chrono::steady_clock::now();
            lastEgoIndex_ = -1;
            seconds = 0.0;
        }

        if (const TimelineEgoSample* ego = timeline_.egoAt(seconds)) {
            const long egoIndex = static_cast<long>(seconds / timeline_.egoIntervalSeconds);
            if (egoFeed_ && egoIndex != lastEgoIndex_) {
                lastEgoIndex_ = egoIndex;
                egoFeed_->send(*ego);
            }
        }

        for (std::size_t iFor1 = 0; iFor1 < timeline_.vehicles.size(); ++iFor1) {
            const TimelineVehicle& vehicle = timeline_.vehicles[iFor1];
            const TimelineVehicleSample* sample = vehicle.at(seconds);
            if ((sample != nullptr) != active_[iFor1]) {
                active_[iFor1] = sample != nullptr;
                std::cout << "t=" << std::lround(seconds) << " s: Fahrzeug " << vehicle.stationId
                          << (sample ? " fährt los" : " ist am Ziel") << "\n";
            }
            if (!sample) {
                continue;
            }
            CamState state;
            state.stationId = vehicle.stationId;
            state.stationType = toStationType(vehicle.stationType);
            state.position = sample->position;
            state.headingDeg = sample->headingDeg;
            state.speedMps = sample->speedMps;
            state.lengthMeters = vehicle.lengthMeters;
            state.widthMeters = vehicle.widthMeters;
            state.emergency = vehicle.emergency;
            state.accelerationMps2 = sample->accelerationMps2;
            state.yawRateDegPerSec = sample->yawRateDegPerSec;
            state.brakePedal = sample->brakePedal;
            state.gasPedal = sample->gasPedal;
            state.leftIndicator = sample->leftIndicator;
            state.rightIndicator = sample->rightIndicator;
            transmitter_.sendCam(state);
        }

        // Wie echte Anlagen: Zustand mehrmals pro Sekunde, Geometrie einmal pro Sekunde
        for (const TimelineTrafficLight& light : timeline_.trafficLights) {
            if (tickCount_ % spatemEveryNthTick == 0) {
                transmitter_.sendSpatem(light, light.at(seconds));
            }
            if (tickCount_ % mapemEveryNthTick == 0) {
                transmitter_.sendMapem(light);
            }
        }
        ++tickCount_;
        trigger_.schedule();
        return true;
    }

    static constexpr unsigned spatemEveryNthTick = 2;
    static constexpr unsigned mapemEveryNthTick = 10;

    boost::asio::io_context& ioContext_;
    boost::asio::steady_timer timer_;
    TimeTrigger& trigger_;
    Transmitter& transmitter_;
    EgoFeed* egoFeed_;
    Timeline timeline_;
    bool loop_;
    std::vector<bool> active_;
    std::chrono::steady_clock::time_point startTime_;
    long lastEgoIndex_ = -1;
    unsigned tickCount_ = 0;
};

} // namespace

int main(int argc, const char* argv[])
{
    std::string interfaceName;
    GeoPosition origin;
    double periodSeconds = 20.0;
    bool withoutDenm = false;
    std::string timelineFile;
    std::string egoHost;
    unsigned egoPort = 8765;
    bool withoutEgo = false;
    bool withoutYawRate = false;
    bool loop = false;

    po::options_description options("its-sim – synthetische CAMs/DENMs für Bench-Tests");
    options.add_options()
        ("help,h", "Hilfe anzeigen")
        ("interface,i", po::value(&interfaceName)->default_value("lo"), "Kabelgebundenes/virtuelles Interface")
        ("latitude", po::value(&origin.latitudeDeg)->default_value(52.5163), "Breite der Ego-Position")
        ("longitude", po::value(&origin.longitudeDeg)->default_value(13.3777), "Länge der Ego-Position")
        ("period", po::value(&periodSeconds)->default_value(periodSeconds), "Szenario-Periode [s]")
        ("no-denm", po::bool_switch(&withoutDenm), "Keine DENM senden")
        ("play", po::value(&timelineFile), "Zeitleiste abspielen (von tools/scenario) statt des eingebauten Szenarios")
        ("ego-host", po::value(&egoHost)->default_value("127.0.0.1"), "its-rx, das die Position des Rads bekommt (IP-Adresse)")
        ("ego-port", po::value(&egoPort)->default_value(egoPort), "WebSocket-Port von its-rx")
        ("no-ego", po::bool_switch(&withoutEgo), "Mit --play: Position des Rads nicht an its-rx schicken")
        ("no-ego-yaw-rate", po::bool_switch(&withoutYawRate), "Mit --play: Drehrate des Rads weglassen (Smartphone ohne Gyroskop)")
        ("loop", po::bool_switch(&loop), "Mit --play: Zeitleiste endlos wiederholen");

    try {
        po::variables_map variables;
        po::store(po::parse_command_line(argc, argv, options), variables);
        po::notify(variables);
        if (variables.count("help")) {
            std::cout << options << "\n";
            return 0;
        }
        if (periodSeconds < 5.0 || periodSeconds > 600.0) {
            throw std::invalid_argument("period muss zwischen 5 und 600 s liegen");
        }
        if (egoPort < 1 || egoPort > 65535) {
            throw std::invalid_argument("ego-port muss zwischen 1 und 65535 liegen");
        }

        ensureWiredInterface(interfaceName);

        boost::asio::io_context ioContext;
        TimeTrigger trigger(ioContext);
        RawTxLink link(ioContext, interfaceName);

        std::unique_ptr<Simulator> simulator;
        std::unique_ptr<EgoFeed> egoFeed;
        std::unique_ptr<TimelinePlayer> player;
        std::unique_ptr<Transmitter> transmitter;
        if (timelineFile.empty()) {
            transmitter = std::make_unique<Transmitter>(trigger, link, origin);
            simulator = std::make_unique<Simulator>(ioContext, trigger, *transmitter, origin, periodSeconds, !withoutDenm);
        } else {
            Timeline timeline = loadTimeline(timelineFile);
            transmitter = std::make_unique<Transmitter>(trigger, link, timeline.ego.front().position);
            if (!withoutEgo) {
                egoFeed = std::make_unique<EgoFeed>(ioContext, egoHost, static_cast<std::uint16_t>(egoPort), !withoutYawRate);
            }
            player = std::make_unique<TimelinePlayer>(ioContext, trigger, *transmitter, egoFeed.get(), std::move(timeline), loop);
        }

        boost::asio::signal_set signals(ioContext, SIGINT, SIGTERM);
        signals.async_wait([&ioContext](const boost::system::error_code&, int) { ioContext.stop(); });

        std::cout << "its-sim sendet auf " << interfaceName << "\n";
        ioContext.run();
    } catch (const std::exception& exception) {
        std::cerr << "Abbruch: " << exception.what() << "\n";
        return 1;
    }
    return 0;
}
