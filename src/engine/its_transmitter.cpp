// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "its_transmitter.hpp"
#include "cam_encoder.hpp"
#include "dot11_frame.hpp"
#include <vanetza/access/data_request.hpp>
#include <vanetza/access/ethertype.hpp>
#include <vanetza/access/interface.hpp>
#include <vanetza/btp/header.hpp>
#include <vanetza/btp/header_conversion.hpp>
#include <vanetza/btp/ports.hpp>
#include <vanetza/common/its_aid.hpp>
#include <vanetza/geonet/data_confirm.hpp>
#include <vanetza/geonet/data_request.hpp>
#include <vanetza/net/ethernet_header.hpp>
#include <vanetza/net/osi_layer.hpp>
#include <vanetza/net/packet.hpp>
#include <vanetza/security/delegating_security_entity.hpp>
#include <vanetza/security/v3/sign_service.hpp>
#include <vanetza/security/verify_service.hpp>
#include <chrono>

namespace citsbike
{

namespace
{

/**
 * GeoNetworking-StationType hat dieselben Werte wie der CDD-StationType, kennt aber nur
 * 0 bis 11 und 15. Alles andere gilt als unbekannt.
 */
vanetza::geonet::StationType toGeonetStationType(StationType stationType)
{
    const int value = static_cast<int>(stationType);
    const bool known = (value >= 0 && value <= 11) || value == static_cast<int>(StationType::roadSideUnit);
    return known ? static_cast<vanetza::geonet::StationType>(value) : vanetza::geonet::StationType::Unknown;
}

std::unique_ptr<vanetza::security::SecurityEntity> createSecurityEntity(const vanetza::Runtime& runtime)
{
    namespace security = vanetza::security;
    // Dummy-Signatur im v3-Format (TS 103 097) – aufgebaut wie eine echte, aber ohne gültige Kette
    return std::make_unique<security::DelegatingSecurityEntity>(
        std::make_unique<security::v3::DummySignService>(runtime),
        std::make_unique<security::DummyVerifyService>(security::VerificationReport::Success,
                                                       security::CertificateValidity::valid()));
}

std::int64_t itsTimestampMs(const vanetza::Runtime& runtime)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(runtime.now().time_since_epoch()).count();
}

} // namespace

vanetza::MacAddress macFromStationId(std::uint32_t stationId)
{
    return vanetza::MacAddress { 0x02, 0x00, static_cast<std::uint8_t>(stationId >> 24),
                                 static_cast<std::uint8_t>(stationId >> 16),
                                 static_cast<std::uint8_t>(stationId >> 8),
                                 static_cast<std::uint8_t>(stationId) };
}

StationType stationTypeForRole(RoadUserRole role)
{
    switch (role) {
        case RoadUserRole::cyclist: return StationType::cyclist;
        case RoadUserRole::car: return StationType::passengerCar;
        case RoadUserRole::pedestrian: return StationType::pedestrian;
    }
    return StationType::unknown;
}

/**
 * Unterste Schicht: aus dem Paket wird ein Ethernet-Rahmen und daraus ein 802.11-Rahmen
 */
class ItsTransmitter::Dot11Link : public vanetza::access::Interface
{
public:
    explicit Dot11Link(FrameSink sink, ItsTransmitterStatistics& statistics) :
        sink_(std::move(sink)),
        statistics_(statistics)
    {
    }

    void request(const vanetza::access::DataRequest& request, std::unique_ptr<vanetza::ChunkPacket> packet) override
    {
        using namespace vanetza;
        packet->layer(OsiLayer::Link) =
            create_ethernet_header(request.destination_addr, request.source_addr, request.ether_type);

        std::vector<std::uint8_t> ethernet;
        for (auto layer : osi_layer_range<OsiLayer::Physical, OsiLayer::Application>()) {
            ByteBuffer buffer;
            packet->layer(layer).convert(buffer);
            ethernet.insert(ethernet.end(), buffer.begin(), buffer.end());
        }

        /*
         * Ohne FCS: Die Funkschnittstelle ergänzt sie selbst. Und ohne QoS, weil der Sendeweg über
         * den ESP führt und esp_wifi_80211_tx() QoS-Data ablehnt – gemessen 0 von 250 Rahmen
         * (docs/senden.md). Für ITS-G5 ist das ein Konformitätsmangel neben DCC und der fehlenden
         * Signatur; im TX-Testmodus, dem einzigen, in dem gesendet wird, fällt er nicht auf.
         */
        std::vector<std::uint8_t> frame = ethernetToDot11(ethernet, false, Dot11DataFrame::nonQos);
        if (frame.empty()) {
            return;
        }
        ++statistics_.framesOut;
        if (sink_) {
            sink_(std::move(frame));
        }
    }

private:
    FrameSink sink_;
    ItsTransmitterStatistics& statistics_;
};

ItsTransmitter::ItsTransmitter(RuntimeDriver& trigger, FrameSink sink, const ItsTransmitterSettings& settings) :
    trigger_(trigger),
    settings_(settings),
    link_(std::make_unique<Dot11Link>(std::move(sink), statistics_)),
    rateControl_(stateMachine_, trigger.runtime()),
    flowControl_(std::make_unique<vanetza::dcc::FlowControl>(trigger.runtime(), rateControl_, *link_))
{
    flowControl_->queue_length(settings_.queueLength);
    flowControl_->set_packet_drop_hook([this](vanetza::access::AccessCategory, const vanetza::ChunkPacket*) {
        ++statistics_.droppedByDcc;
    });

    mib_.itsGnLocalGnAddr.mid(settings_.macAddress);
    mib_.itsGnLocalGnAddr.station_type(toGeonetStationType(settings_.stationType));
    mib_.itsGnLocalGnAddr.is_manually_configured(true);
    mib_.itsGnLocalAddrConfMethod = vanetza::geonet::AddrConfMethod::Managed;
    mib_.itsGnProtocolVersion = 1;
    mib_.itsGnSecurity = true;
    // Beacons würden ohne Zutun senden; gesendet wird nur, was sendCam() anstößt
    mib_.vanetzaDisableBeaconing = true;

    securityEntity_ = createSecurityEntity(trigger.runtime());
    router_ = std::make_unique<vanetza::geonet::Router>(trigger.runtime(), mib_);
    router_->set_address(mib_.itsGnLocalGnAddr);
    router_->set_security_entity(securityEntity_.get());
    router_->set_access_interface(flowControl_.get());
}

ItsTransmitter::~ItsTransmitter() = default;

bool ItsTransmitter::sendCam(const CamState& state)
{
    vanetza::asn1::r1::Cam message = encodeCam(state, itsTimestampMs(trigger_.runtime()));
    std::string error;
    if (!message.validate(error)) {
        ++statistics_.rejected;
        return false;
    }

    /*
     * Die eigene Stelle gehört in den GeoNetworking-Kopf, nicht nur in die CAM: Der Router
     * trägt sie in den Long-Position-Vector ein, und Empfänger bewerten danach.
     */
    using namespace vanetza::units;
    vanetza::PositionFix fix;
    fix.timestamp = trigger_.runtime().now();
    fix.latitude = state.position.latitudeDeg * degree;
    fix.longitude = state.position.longitudeDeg * degree;
    fix.confidence.semi_major = state.positionConfidenceMeters * si::meter;
    fix.confidence.semi_minor = state.positionConfidenceMeters * si::meter;
    if (state.speedMps) {
        fix.speed = *state.speedMps * si::meter_per_second;
    }
    if (state.headingDeg) {
        // TrueNorth ist ein absoluter Winkel, deshalb from_value statt einer Multiplikation
        fix.course = vanetza::units::TrueNorth::from_value(*state.headingDeg);
    }
    router_->update_position(fix);

    auto packet = std::make_unique<vanetza::DownPacket>();
    packet->layer(vanetza::OsiLayer::Application) = std::move(message);

    vanetza::btp::HeaderB btpHeader;
    btpHeader.destination_port = vanetza::btp::ports::CAM;
    btpHeader.destination_port_info = vanetza::host_cast<std::uint16_t>(0);
    packet->layer(vanetza::OsiLayer::Transport) = btpHeader;

    vanetza::geonet::ShbDataRequest request(mib_);
    request.upper_protocol = vanetza::geonet::UpperProtocol::BTP_B;
    request.communication_profile = vanetza::geonet::CommunicationProfile::ITS_G5;
    request.its_aid = vanetza::aid::CA;

    const auto confirm = router_->request(request, std::move(packet));
    if (!confirm.accepted()) {
        ++statistics_.rejected;
        return false;
    }
    ++statistics_.accepted;
    return true;
}

void ItsTransmitter::updateChannelLoad(unsigned busyProbes, unsigned totalProbes)
{
    if (totalProbes == 0) {
        return;
    }
    stateMachine_.update(vanetza::dcc::ChannelLoad(busyProbes, totalProbes));
    // Wartende Nachrichten dürfen bei entspannterem Kanal früher raus
    flowControl_->reschedule();
}

ItsTransmitterStatistics ItsTransmitter::statistics() const
{
    ItsTransmitterStatistics result = statistics_;
    result.dccIntervalMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(stateMachine_.transmission_interval()).count();
    result.dccState = stateMachine_.state().name();
    return result;
}

} // namespace citsbike
