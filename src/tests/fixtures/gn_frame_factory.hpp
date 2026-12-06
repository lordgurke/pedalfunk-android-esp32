// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "geo.hpp"
#include <vanetza/btp/header.hpp>
#include <vanetza/btp/header_conversion.hpp>
#include <vanetza/btp/ports.hpp>
#include <vanetza/common/its_aid.hpp>
#include <vanetza/common/manual_runtime.hpp>
#include <vanetza/dcc/data_request.hpp>
#include <vanetza/dcc/interface.hpp>
#include <vanetza/geonet/data_confirm.hpp>
#include <vanetza/geonet/data_request.hpp>
#include <vanetza/geonet/mib.hpp>
#include <vanetza/geonet/router.hpp>
#include <vanetza/net/ethernet_header.hpp>
#include <vanetza/net/packet.hpp>
#include <vanetza/security/delegating_security_entity.hpp>
#include <vanetza/security/v3/sign_service.hpp>
#include <vanetza/security/verify_service.hpp>
#include <vanetza/units/angle.hpp>
#include <vanetza/units/length.hpp>
#include <boost/date_time/posix_time/posix_time.hpp>
#include <gtest/gtest.h>
#include <cmath>
#include <ctime>
#include <memory>
#include <string>
#include <vector>

namespace citsbike::fixtures
{

/**
 * Erzeugt GeoNetworking-Rahmen wie ein echter Sender: Vanetza-Router mit Dummy-Signatur (v3), SHB, BTP-B
 */
class FrameFactory
{
public:
    explicit FrameFactory(double startTime) :
        runtime_(clockAt(startTime)),
        mib_(createMib()),
        securityEntity_(std::make_unique<vanetza::security::DelegatingSecurityEntity>(
            std::make_unique<vanetza::security::v3::DummySignService>(runtime_),
            std::make_unique<vanetza::security::DummyVerifyService>(vanetza::security::VerificationReport::Success,
                                                                    vanetza::security::CertificateValidity::valid()))),
        router_(runtime_, mib_)
    {
        router_.set_address(mib_.itsGnLocalGnAddr);
        router_.set_security_entity(securityEntity_.get());
        router_.set_access_interface(&link_);
    }

    std::string frame(double time, const GeoPosition& senderPosition, const std::vector<std::uint8_t>& message,
                      vanetza::btp::port_type port, vanetza::ItsAid itsAid)
    {
        runtime_.trigger(clockAt(time));
        using namespace vanetza::units;
        vanetza::PositionFix fix;
        fix.timestamp = runtime_.now();
        fix.latitude = senderPosition.latitudeDeg * degree;
        fix.longitude = senderPosition.longitudeDeg * degree;
        fix.confidence.semi_major = 3.0 * si::meter;
        fix.confidence.semi_minor = 3.0 * si::meter;
        router_.update_position(fix);

        auto packet = std::make_unique<vanetza::DownPacket>();
        packet->layer(vanetza::OsiLayer::Application) = vanetza::ByteBuffer(message.begin(), message.end());
        vanetza::btp::HeaderB btpHeader;
        btpHeader.destination_port = port;
        btpHeader.destination_port_info = vanetza::host_cast<std::uint16_t>(0);
        packet->layer(vanetza::OsiLayer::Transport) = btpHeader;
        vanetza::geonet::ShbDataRequest request(mib_);
        request.upper_protocol = vanetza::geonet::UpperProtocol::BTP_B;
        request.communication_profile = vanetza::geonet::CommunicationProfile::ITS_G5;
        request.its_aid = itsAid;
        link_.frames.clear();
        EXPECT_TRUE(router_.request(request, std::move(packet)).accepted());
        EXPECT_EQ(link_.frames.size(), 1u);
        return link_.frames.empty() ? std::string() : link_.frames.front();
    }

    static vanetza::Clock::time_point clockAt(double utcSeconds)
    {
        const auto whole = static_cast<std::time_t>(std::floor(utcSeconds));
        const auto microseconds = std::lround((utcSeconds - static_cast<double>(whole)) * 1e6);
        return vanetza::Clock::at(boost::posix_time::from_time_t(whole) + boost::posix_time::microseconds(microseconds));
    }

private:
    class CapturingLink : public vanetza::dcc::RequestInterface
    {
    public:
        void request(const vanetza::dcc::DataRequest& request, std::unique_ptr<vanetza::ChunkPacket> packet) override
        {
            packet->layer(vanetza::OsiLayer::Link) = vanetza::create_ethernet_header(request.destination, request.source, request.ether_type);
            std::string frame;
            for (auto layer : vanetza::osi_layer_range<vanetza::OsiLayer::Physical, vanetza::OsiLayer::Application>()) {
                vanetza::ByteBuffer buffer;
                packet->layer(layer).convert(buffer);
                frame.append(buffer.begin(), buffer.end());
            }
            frames.push_back(std::move(frame));
        }

        std::vector<std::string> frames;
    };

    static vanetza::geonet::MIB createMib()
    {
        vanetza::geonet::MIB mib;
        mib.itsGnLocalGnAddr.mid(vanetza::MacAddress { 0x02, 0x00, 0x5E, 0x10, 0x00, 0x01 });
        mib.itsGnLocalGnAddr.station_type(vanetza::geonet::StationType::RSU);
        mib.itsGnLocalGnAddr.is_manually_configured(true);
        mib.itsGnLocalAddrConfMethod = vanetza::geonet::AddrConfMethod::Managed;
        mib.itsGnProtocolVersion = 1;
        mib.itsGnSecurity = true;
        mib.vanetzaDisableBeaconing = true;
        return mib;
    }

    vanetza::ManualRuntime runtime_;
    vanetza::geonet::MIB mib_;
    CapturingLink link_;
    std::unique_ptr<vanetza::security::SecurityEntity> securityEntity_;
    vanetza::geonet::Router router_;
};

} // namespace citsbike::fixtures
