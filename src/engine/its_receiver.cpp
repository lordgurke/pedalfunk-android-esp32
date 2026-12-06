// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "its_receiver.hpp"
#include "message_decoder.hpp"
#include <vanetza/access/ethertype.hpp>
#include <vanetza/btp/ports.hpp>
// create_byte_view für PacketVariant liegt wegen ADL im Namespace boost
#include <vanetza/net/packet_variant.hpp>
#include <vanetza/security/delegating_security_entity.hpp>
#include <vanetza/security/v3/sign_service.hpp>
#include <vanetza/security/verify_service.hpp>
#include <iostream>
#include <random>
#include <string_view>

namespace citsbike
{

namespace
{

/*
 * TimestampIts zählt ab 2004-01-01 inkl. Schaltsekunden, Vanetzas Clock
 * wird hier mit UTC gespeist. Seit 2004 gab es 5 Schaltsekunden.
 */
constexpr std::int64_t leapSecondsSince2004Ms = 5000;
constexpr double maximumPlausibleLatencySeconds = 5.0;

vanetza::MacAddress randomLocallyAdministeredMac()
{
    std::random_device randomDevice;
    std::uniform_int_distribution<int> byteDistribution(0, 255);
    vanetza::MacAddress address;
    for (auto& octet : address.octets) {
        octet = static_cast<std::uint8_t>(byteDistribution(randomDevice));
    }
    // Unicast + lokal administriert
    address.octets[0] = static_cast<std::uint8_t>((address.octets[0] & 0xFC) | 0x02);
    return address;
}

std::unique_ptr<vanetza::security::SecurityEntity> createAcceptAllSecurityEntity(const vanetza::Runtime& runtime)
{
    namespace security = vanetza::security;
    auto signService = std::make_unique<security::v3::DummySignService>(runtime);
    auto verifyService = std::make_unique<security::DummyVerifyService>(
        security::VerificationReport::Success, security::CertificateValidity::valid());
    return std::make_unique<security::DelegatingSecurityEntity>(std::move(signService), std::move(verifyService));
}

vanetza::geonet::MIB createReceiverMib()
{
    vanetza::geonet::MIB mib;
    mib.itsGnLocalGnAddr.mid(randomLocallyAdministeredMac());
    mib.itsGnLocalGnAddr.is_manually_configured(true);
    mib.itsGnLocalAddrConfMethod = vanetza::geonet::AddrConfMethod::Managed;
    mib.itsGnProtocolVersion = 1;
    // Security-Entity nötig zum Entpacken, Non_Strict lässt auch Unsignierte durch
    mib.itsGnSecurity = true;
    mib.itsGnSnDecapResultHandling = vanetza::geonet::SecurityDecapHandling::Non_Strict;
    // Reiner Empfänger: keine Beacons, GBC auch außerhalb des Zielgebiets hochreichen
    mib.vanetzaDisableBeaconing = true;
    mib.vanetzaGbcPassUpOutsideDestination = true;
    return mib;
}

} // namespace

class ItsReceiver::PortHandler : public vanetza::btp::IndicationInterface
{
public:
    using Callback = std::function<void(const vanetza::UpPacket&)>;

    explicit PortHandler(Callback callback) : callback_(std::move(callback)) {}

    void indicate(const vanetza::btp::DataIndication&, std::unique_ptr<vanetza::UpPacket> packet) override
    {
        if (packet) {
            callback_(*packet);
        }
    }

private:
    Callback callback_;
};

/**
 * Sieht jedes BTP-Paket, bevor es an einen Handler geht oder mangels Handler verworfen wird
 */
class ItsReceiver::PortTap : public vanetza::btp::PortDispatcher::PromiscuousHook
{
public:
    PortTap(BtpPortCounter& counter, const BtpHandler& handler) : counter_(counter), handler_(handler) {}

    void tap_packet(const vanetza::btp::DataIndication& indication, const vanetza::UpPacket&) override
    {
        const std::uint16_t port = indication.destination_port.host();
        if (handler_) {
            BtpIndication btp;
            btp.destinationPort = port;
            btp.sourceMid = indication.source_position.gn_addr.mid();
            btp.sourceStationType = static_cast<int>(indication.source_position.gn_addr.station_type());
            // 1/10 Mikrograd
            btp.sourcePosition = GeoPosition { indication.source_position.latitude.value() * 1e-7,
                                               indication.source_position.longitude.value() * 1e-7 };
            handler_(btp);
        }
        if (counter_.count(port)) {
            // Einmal je Port und Lauf: zeigt im Log, was im Empfangsbereich überhaupt gesendet wird
            const std::string_view name = btpPortName(port);
            std::cout << "BTP: erster Empfang auf Port " << port;
            if (!name.empty()) {
                std::cout << " (" << name << ")";
            }
            std::cout << "\n";
        }
    }

private:
    BtpPortCounter& counter_;
    const BtpHandler& handler_;
};

ItsReceiver::ItsReceiver(RuntimeDriver& trigger, FrameLink& link, vanetza::PositionProvider& positioning, bool useGenerationTime) :
    trigger_(trigger),
    link_(link),
    positioning_(positioning),
    useGenerationTime_(useGenerationTime),
    mib_(createReceiverMib()),
    securityEntity_(createAcceptAllSecurityEntity(trigger.runtime())),
    // Router hält eine Referenz auf mib_ – daher muss mib_ vorher deklariert sein
    router_(trigger.runtime(), mib_)
{
    router_.packet_dropped = [this](vanetza::geonet::Router::PacketDropReason) { ++routerDrops_; };
    router_.set_address(mib_.itsGnLocalGnAddr);
    router_.set_security_entity(securityEntity_.get());
    router_.set_transport_handler(vanetza::geonet::UpperProtocol::BTP_B, &dispatcher_);
    router_.set_access_interface(&link_);

    camPortHandler_ = std::make_unique<PortHandler>([this](const auto& packet) { handleCam(packet); });
    denmPortHandler_ = std::make_unique<PortHandler>([this](const auto& packet) { handleDenm(packet); });
    dispatcher_.set_non_interactive_handler(vanetza::btp::ports::CAM, camPortHandler_.get());
    dispatcher_.set_non_interactive_handler(vanetza::btp::ports::DENM, denmPortHandler_.get());
    spatemPortHandler_ = std::make_unique<PortHandler>([this](const auto& packet) { handleSpatem(packet); });
    mapemPortHandler_ = std::make_unique<PortHandler>([this](const auto& packet) { handleMapem(packet); });
    dispatcher_.set_non_interactive_handler(vanetza::btp::ports::SPAT, spatemPortHandler_.get());
    dispatcher_.set_non_interactive_handler(vanetza::btp::ports::TOPO, mapemPortHandler_.get());

    portTap_ = std::make_unique<PortTap>(portCounter_, btpHandler_);
    dispatcher_.add_promiscuous_hook(portTap_.get());

    link_.setIndicationCallback([this](vanetza::CohesivePacket&& packet, const vanetza::EthernetHeader& header) {
        indicate(std::move(packet), header);
    });

    updatePositionVector();
}

ItsReceiver::~ItsReceiver()
{
    /*
     * Die Runtime kann den Receiver überleben
     * (z.B. neuer Receiver nach Wiederanstecken des Funkmoduls)
     */
    trigger_.runtime().cancel(this);
    link_.setIndicationCallback(nullptr);
    dispatcher_.remove_promiscuous_hook(portTap_.get());
    dispatcher_.set_non_interactive_handler(vanetza::btp::ports::CAM, nullptr);
    dispatcher_.set_non_interactive_handler(vanetza::btp::ports::DENM, nullptr);
    dispatcher_.set_non_interactive_handler(vanetza::btp::ports::SPAT, nullptr);
    dispatcher_.set_non_interactive_handler(vanetza::btp::ports::TOPO, nullptr);
}

ReceiverStatistics ItsReceiver::statistics() const
{
    ReceiverStatistics statistics;
    statistics.receivedFrames = link_.receivedFrames();
    statistics.suppressedTransmissions = link_.suppressedTransmissions();
    statistics.camCount = camCount_;
    statistics.denmCount = denmCount_;
    statistics.spatemCount = spatemCount_;
    statistics.mapemCount = mapemCount_;
    statistics.undecodableCount = undecodableCount_;
    statistics.routerDrops = routerDrops_;
    statistics.btpPorts = portCounter_.counts();
    statistics.btpOtherPorts = portCounter_.otherPorts();
    return statistics;
}

void ItsReceiver::indicate(vanetza::CohesivePacket&& packet, const vanetza::EthernetHeader& header)
{
    if (header.type != vanetza::access::ethertype::GeoNetworking) {
        return;
    }
    auto upPacket = std::make_unique<vanetza::PacketVariant>(std::move(packet));
    // Uhr aktualisieren, damit Security/Lifetime-Prüfungen mit aktueller Zeit laufen
    trigger_.schedule();
    router_.indicate(std::move(upPacket), header.source, header.destination);
    trigger_.schedule();
}

void ItsReceiver::updatePositionVector()
{
    router_.update_position(positioning_.position_fix());
    trigger_.runtime().schedule(std::chrono::seconds(1), [this](vanetza::Clock::time_point) { updatePositionVector(); }, this);
    trigger_.schedule();
}

double ItsReceiver::latencyFromGenerationDeltaTime(std::uint16_t generationDeltaTime) const
{
    if (!useGenerationTime_) {
        return 0.0;
    }
    const auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        trigger_.runtime().now().time_since_epoch()).count() + leapSecondsSince2004Ms;
    const auto nowDeltaTime = static_cast<std::uint16_t>(nowMs & 0xFFFF);
    const std::uint16_t latencyMs = static_cast<std::uint16_t>(nowDeltaTime - generationDeltaTime);
    const double latencySeconds = latencyMs / 1000.0;

    // Unplausibel (Uhr nicht synchron oder Zeitstempel "in der Zukunft") -> ignorieren
    return latencySeconds <= maximumPlausibleLatencySeconds ? latencySeconds : 0.0;
}

void ItsReceiver::handleCam(const vanetza::UpPacket& packet)
{
    const auto payload = boost::create_byte_view(packet, vanetza::OsiLayer::Session, vanetza::OsiLayer::Application);
    const auto observation = decodeCam(payload.begin().raw(), payload.size());
    if (!observation) {
        ++undecodableCount_;
        return;
    }
    ++camCount_;
    if (camHandler_) {
        camHandler_(*observation, latencyFromGenerationDeltaTime(observation->generationDeltaTime));
    }
}

void ItsReceiver::handleDenm(const vanetza::UpPacket& packet)
{
    const auto payload = boost::create_byte_view(packet, vanetza::OsiLayer::Session, vanetza::OsiLayer::Application);
    const auto observation = decodeDenm(payload.begin().raw(), payload.size());
    if (!observation) {
        ++undecodableCount_;
        return;
    }
    ++denmCount_;
    if (denmHandler_) {
        denmHandler_(*observation);
    }
}

void ItsReceiver::handleSpatem(const vanetza::UpPacket& packet)
{
    const auto payload = boost::create_byte_view(packet, vanetza::OsiLayer::Session, vanetza::OsiLayer::Application);
    const auto observation = decodeSpatem(payload.begin().raw(), payload.size());
    if (!observation) {
        ++undecodableCount_;
        return;
    }
    ++spatemCount_;
    if (spatHandler_) {
        spatHandler_(*observation);
    }
}

void ItsReceiver::handleMapem(const vanetza::UpPacket& packet)
{
    const auto payload = boost::create_byte_view(packet, vanetza::OsiLayer::Session, vanetza::OsiLayer::Application);
    const auto observation = decodeMapem(payload.begin().raw(), payload.size());
    if (!observation) {
        ++undecodableCount_;
        return;
    }
    ++mapemCount_;
    if (mapHandler_) {
        mapHandler_(*observation);
    }
}

} // namespace citsbike
