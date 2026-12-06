// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "fixtures/cam_messages.hpp"
#include "fixtures/hex.hpp"
#include "message_decoder.hpp"
#include <vanetza/asn1/cam.hpp>
#include <vanetza/asn1/denm.hpp>
#include <gtest/gtest.h>

using namespace citsbike;

namespace
{

vanetza::ByteBuffer encodeR1Cam(bool withEmergency)
{
    vanetza::asn1::r1::Cam message;
    message->header.protocolVersion = 2;
    message->header.messageID = ItsPduHeader__messageID_cam;
    message->header.stationID = 4711;

    auto& cam = message->cam;
    cam.generationDeltaTime = 1234;
    cam.camParameters.basicContainer.stationType = StationType_passengerCar;
    auto& reference = cam.camParameters.basicContainer.referencePosition;
    reference.latitude = 525163000;
    reference.longitude = 133777000;
    reference.positionConfidenceEllipse.semiMajorConfidence = SemiAxisLength_unavailable;
    reference.positionConfidenceEllipse.semiMinorConfidence = SemiAxisLength_unavailable;
    reference.positionConfidenceEllipse.semiMajorOrientation = HeadingValue_unavailable;
    reference.altitude.altitudeValue = AltitudeValue_unavailable;
    reference.altitude.altitudeConfidence = AltitudeConfidence_unavailable;

    cam.camParameters.highFrequencyContainer.present = HighFrequencyContainer_PR_basicVehicleContainerHighFrequency;
    auto& vehicle = cam.camParameters.highFrequencyContainer.choice.basicVehicleContainerHighFrequency;
    vehicle.heading.headingValue = 905;
    vehicle.heading.headingConfidence = 10;
    vehicle.speed.speedValue = 1389;
    vehicle.speed.speedConfidence = 10;
    vehicle.driveDirection = DriveDirection_forward;
    vehicle.vehicleLength.vehicleLengthValue = 46;
    vehicle.vehicleLength.vehicleLengthConfidenceIndication = VehicleLengthConfidenceIndication_noTrailerPresent;
    vehicle.vehicleWidth = 19;
    vehicle.longitudinalAcceleration.longitudinalAccelerationValue = LongitudinalAccelerationValue_unavailable;
    vehicle.longitudinalAcceleration.longitudinalAccelerationConfidence = AccelerationConfidence_unavailable;
    vehicle.curvature.curvatureValue = 0;
    vehicle.curvature.curvatureConfidence = CurvatureConfidence_unavailable;
    vehicle.curvatureCalculationMode = CurvatureCalculationMode_yawRateUsed;
    vehicle.yawRate.yawRateValue = -250;
    vehicle.yawRate.yawRateConfidence = YawRateConfidence_unavailable;

    if (withEmergency) {
        auto* special = vanetza::asn1::allocate<SpecialVehicleContainer_t>();
        special->present = SpecialVehicleContainer_PR_emergencyContainer;
        auto& lightBarSiren = special->choice.emergencyContainer.lightBarSirenInUse;
        lightBarSiren.buf = static_cast<std::uint8_t*>(vanetza::asn1::allocate(1));
        lightBarSiren.size = 1;
        lightBarSiren.bits_unused = 6;
        lightBarSiren.buf[0] = 0x80;
        cam.camParameters.specialVehicleContainer = special;
    }

    std::string error;
    EXPECT_TRUE(message.validate(error)) << error;
    return message.encode();
}

} // namespace

TEST(MessageDecoder, DecodesR1Cam)
{
    const auto encoded = encodeR1Cam(false);
    const auto observation = decodeCam(encoded.data(), encoded.size());
    ASSERT_TRUE(observation.has_value());
    EXPECT_EQ(observation->stationId, 4711u);
    EXPECT_EQ(observation->protocolVersion, 2);
    EXPECT_EQ(observation->stationType, citsbike::StationType::passengerCar);
    EXPECT_EQ(observation->generationDeltaTime, 1234);
    EXPECT_NEAR(observation->position.latitudeDeg, 52.5163, 1e-9);
    EXPECT_NEAR(observation->position.longitudeDeg, 13.3777, 1e-9);
    ASSERT_TRUE(observation->headingDeg);
    EXPECT_NEAR(*observation->headingDeg, 90.5, 1e-9);
    ASSERT_TRUE(observation->speedMps);
    EXPECT_NEAR(*observation->speedMps, 13.89, 1e-9);
    ASSERT_TRUE(observation->yawRateDegPerSec);
    EXPECT_NEAR(*observation->yawRateDegPerSec, -2.5, 1e-9);
    ASSERT_TRUE(observation->lengthMeters);
    EXPECT_NEAR(*observation->lengthMeters, 4.6, 1e-9);
    ASSERT_TRUE(observation->widthMeters);
    EXPECT_NEAR(*observation->widthMeters, 1.9, 1e-9);
    EXPECT_FALSE(observation->lightBarActive);
}

TEST(MessageDecoder, DecodesEmergencyLightBar)
{
    const auto encoded = encodeR1Cam(true);
    const auto observation = decodeCam(encoded.data(), encoded.size());
    ASSERT_TRUE(observation.has_value());
    EXPECT_TRUE(observation->lightBarActive);
    EXPECT_FALSE(observation->sirenActive);
}

TEST(MessageDecoder, RejectsGarbageAndWrongMessageType)
{
    const std::uint8_t garbage[] = { 0x02, 0x02, 0xFF, 0xFF };
    EXPECT_FALSE(decodeCam(garbage, sizeof(garbage)).has_value());
    EXPECT_FALSE(decodeCam(nullptr, 0).has_value());

    const auto encoded = encodeR1Cam(false);
    EXPECT_FALSE(decodeDenm(encoded.data(), encoded.size()).has_value());
}

TEST(MessageDecoder, DecodesR1Denm)
{
    vanetza::asn1::r1::Denm message;
    message->header.protocolVersion = 2;
    message->header.messageID = ItsPduHeader__messageID_denm;
    message->header.stationID = 99;

    auto& management = message->denm.management;
    management.actionID.originatingStationID = 99;
    management.actionID.sequenceNumber = 7;
    asn_int642INTEGER(&management.detectionTime, 600000000000);
    asn_int642INTEGER(&management.referenceTime, 600000000000);
    management.eventPosition.latitude = 525000000;
    management.eventPosition.longitude = 133000000;
    management.eventPosition.positionConfidenceEllipse.semiMajorConfidence = SemiAxisLength_unavailable;
    management.eventPosition.positionConfidenceEllipse.semiMinorConfidence = SemiAxisLength_unavailable;
    management.eventPosition.positionConfidenceEllipse.semiMajorOrientation = HeadingValue_unavailable;
    management.eventPosition.altitude.altitudeValue = AltitudeValue_unavailable;
    management.eventPosition.altitude.altitudeConfidence = AltitudeConfidence_unavailable;
    management.stationType = StationType_roadSideUnit;

    auto* situation = vanetza::asn1::allocate<SituationContainer_t>();
    situation->informationQuality = 3;
    situation->eventType.causeCode = CauseCodeType_roadworks;
    situation->eventType.subCauseCode = 4;
    message->denm.situation = situation;

    std::string error;
    ASSERT_TRUE(message.validate(error)) << error;
    const auto encoded = message.encode();

    const auto observation = decodeDenm(encoded.data(), encoded.size());
    ASSERT_TRUE(observation.has_value());
    EXPECT_EQ(observation->originatingStationId, 99u);
    EXPECT_EQ(observation->sequenceNumber, 7);
    EXPECT_EQ(observation->stationType, citsbike::StationType::roadSideUnit);
    EXPECT_EQ(observation->causeCode, 3);
    EXPECT_EQ(observation->subCauseCode, 4);
    EXPECT_EQ(observation->validityDurationSeconds, 600u);
    EXPECT_FALSE(observation->isTermination);
    EXPECT_NEAR(observation->eventPosition.latitudeDeg, 52.5, 1e-9);
}

namespace
{

vanetza::ByteBuffer realCarCam()
{
    return citsbike::fixtures::fromHex(citsbike::fixtures::realCarCamHex);
}

} // namespace

TEST(MessageDecoder, DecodesVehicleSignalsOfRealCam)
{
    const auto encoded = realCarCam();
    const auto observation = decodeCam(encoded.data(), encoded.size());
    ASSERT_TRUE(observation.has_value());
    EXPECT_EQ(observation->stationId, 1002002u);
    EXPECT_NEAR(*observation->speedMps, 8.31, 1e-9);
    EXPECT_NEAR(*observation->longitudinalAccelerationMps2, 0.4, 1e-9);
    EXPECT_EQ(observation->reversing, false);
    EXPECT_TRUE(observation->gasPedal);
    EXPECT_FALSE(observation->brakePedal);
    // Low-Frequency-Container vorhanden: nur Tagfahrlicht
    ASSERT_TRUE(observation->exteriorLights.has_value());
    EXPECT_FALSE(observation->exteriorLights->leftTurnSignal);
    EXPECT_FALSE(observation->exteriorLights->rightTurnSignal);
    EXPECT_FALSE(observation->exteriorLights->lowBeam);
}

TEST(MessageDecoder, DecodesBrakeIndicatorsAndReverse)
{
    // Echte CAM, Bits umgesetzt: Bremse statt Gas, Abblendlicht + Blinker rechts, rückwärts
    const auto original = realCarCam();
    vanetza::asn1::r1::Cam message;
    ASSERT_TRUE(message.decode(original));
    auto& vehicle = message->cam.camParameters.highFrequencyContainer.choice.basicVehicleContainerHighFrequency;
    ASSERT_NE(vehicle.accelerationControl, nullptr);
    vehicle.accelerationControl->buf[0] = 0x80;
    vehicle.driveDirection = DriveDirection_backward;
    vehicle.longitudinalAcceleration.longitudinalAccelerationValue = -23;
    ASSERT_NE(message->cam.camParameters.lowFrequencyContainer, nullptr);
    auto& lights = message->cam.camParameters.lowFrequencyContainer->choice.basicVehicleContainerLowFrequency.exteriorLights;
    lights.buf[0] = 0x80 | 0x10;

    const auto encoded = message.encode();
    const auto observation = decodeCam(encoded.data(), encoded.size());
    ASSERT_TRUE(observation.has_value());
    EXPECT_TRUE(observation->brakePedal);
    EXPECT_FALSE(observation->gasPedal);
    EXPECT_EQ(observation->reversing, true);
    EXPECT_NEAR(*observation->longitudinalAccelerationMps2, -2.3, 1e-9);
    ASSERT_TRUE(observation->exteriorLights.has_value());
    EXPECT_TRUE(observation->exteriorLights->lowBeam);
    EXPECT_TRUE(observation->exteriorLights->rightTurnSignal);
    EXPECT_FALSE(observation->exteriorLights->leftTurnSignal);
}

TEST(MessageDecoder, CamWithoutOptionalSignals)
{
    // Selbst gebaute CAM ohne Pedale und ohne Low-Frequency-Container
    const auto encoded = encodeR1Cam(false);
    const auto observation = decodeCam(encoded.data(), encoded.size());
    ASSERT_TRUE(observation.has_value());
    EXPECT_FALSE(observation->exteriorLights.has_value());
    EXPECT_FALSE(observation->brakePedal);
    EXPECT_FALSE(observation->gasPedal);
    EXPECT_FALSE(observation->longitudinalAccelerationMps2.has_value());
    EXPECT_EQ(observation->reversing, false);
}
