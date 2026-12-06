// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "cam_encoder.hpp"
#include "fixtures/cyclist_cam.hpp"
#include "fixtures/hex.hpp"
#include "message_decoder.hpp"
#include <gtest/gtest.h>
#include <cstdint>
#include <cstdio>
#include <iostream>

using namespace citsbike;

namespace
{

constexpr std::int64_t itsTime = 1762000000000;

std::optional<CamObservation> roundTrip(const CamState& state, std::int64_t timestampMs = itsTime)
{
    std::string error;
    const std::string uper = encodeCamToUper(state, timestampMs, error);
    EXPECT_TRUE(error.empty()) << error;
    if (uper.empty()) {
        return std::nullopt;
    }
    return decodeCam(reinterpret_cast<const std::uint8_t*>(uper.data()), uper.size());
}

/**
 * Die Parameter der Fixture in fixtures/cyclist_cam.hpp – nur hier beschrieben
 */
CamState fixtureState()
{
    CamState state = cyclistCamState();
    state.stationId = 0x50EDA1FC;
    state.position = { 51.2580566, 7.1545078 };
    state.headingDeg = 305.9;
    state.speedMps = 5.0;
    state.positionConfidenceMeters = 4.0;
    state.headingConfidenceDeg = 5.0;
    state.speedConfidenceMps = 0.5;
    state.yawRateDegPerSec = 0.0;
    return state;
}

constexpr std::int64_t fixtureTimestamp = 0x0000ABCD;

} // namespace

/**
 * Der eigentliche Zweck: ein Rad meldet sich als Radfahrer und der eigene Decoder erkennt es
 */
TEST(CamEncoder, CyclistIsDecodedAsCyclist)
{
    CamState state = cyclistCamState();
    state.stationId = 0xBEEF;
    state.position = { 52.5163, 13.3777 };
    state.headingDeg = 90.5;
    state.speedMps = 5.25;

    const auto observation = roundTrip(state);
    ASSERT_TRUE(observation.has_value());
    EXPECT_EQ(observation->stationId, 0xBEEFu);
    EXPECT_EQ(observation->stationType, citsbike::StationType::cyclist);
    EXPECT_NEAR(observation->position.latitudeDeg, 52.5163, 1e-6);
    EXPECT_NEAR(observation->position.longitudeDeg, 13.3777, 1e-6);
    ASSERT_TRUE(observation->headingDeg.has_value());
    EXPECT_NEAR(*observation->headingDeg, 90.5, 0.05);
    ASSERT_TRUE(observation->speedMps.has_value());
    EXPECT_NEAR(*observation->speedMps, 5.25, 0.005);
    // Maße eines Rades mit Fahrer, wie der Empfänger sie auch selbst annimmt
    ASSERT_TRUE(observation->lengthMeters.has_value());
    EXPECT_NEAR(*observation->lengthMeters, 1.8, 0.05);
    ASSERT_TRUE(observation->widthMeters.has_value());
    EXPECT_NEAR(*observation->widthMeters, 0.7, 0.05);
}

TEST(CamEncoder, GenerationDeltaTimeIsLowerSixteenBits)
{
    CamState state = cyclistCamState();
    state.position = { 52.5, 13.4 };

    const auto observation = roundTrip(state, 0x1234ABCD);
    ASSERT_TRUE(observation.has_value());
    EXPECT_EQ(observation->generationDeltaTime, 0xABCD);
}

/**
 * Ohne Angabe muss "nicht verfügbar" herauskommen und nicht etwa Null
 */
TEST(CamEncoder, OptionalFieldsAreUnavailableWhenUnset)
{
    CamState state = cyclistCamState();
    state.position = { 52.5, 13.4 };

    const auto observation = roundTrip(state);
    ASSERT_TRUE(observation.has_value());
    EXPECT_FALSE(observation->headingDeg.has_value());
    EXPECT_FALSE(observation->speedMps.has_value());
    EXPECT_FALSE(observation->yawRateDegPerSec.has_value());
    EXPECT_FALSE(observation->longitudinalAccelerationMps2.has_value());
    EXPECT_FALSE(observation->brakePedal);
    EXPECT_FALSE(observation->gasPedal);
    EXPECT_FALSE(observation->exteriorLights.has_value());
    EXPECT_FALSE(observation->lightBarActive);
    EXPECT_FALSE(observation->sirenActive);
}

TEST(CamEncoder, YawRateSurvivesRoundTrip)
{
    CamState state = cyclistCamState();
    state.position = { 52.5, 13.4 };
    state.yawRateDegPerSec = -12.34;

    const auto observation = roundTrip(state);
    ASSERT_TRUE(observation.has_value());
    ASSERT_TRUE(observation->yawRateDegPerSec.has_value());
    EXPECT_NEAR(*observation->yawRateDegPerSec, -12.34, 0.005);
}

TEST(CamEncoder, PedalsAndIndicatorsSurviveRoundTrip)
{
    CamState state;
    state.position = { 52.5, 13.4 };
    state.brakePedal = true;
    state.gasPedal = false;
    state.leftIndicator = false;
    state.rightIndicator = true;
    state.accelerationMps2 = -3.5;

    const auto observation = roundTrip(state);
    ASSERT_TRUE(observation.has_value());
    EXPECT_TRUE(observation->brakePedal);
    EXPECT_FALSE(observation->gasPedal);
    ASSERT_TRUE(observation->exteriorLights.has_value());
    EXPECT_FALSE(observation->exteriorLights->leftTurnSignal);
    EXPECT_TRUE(observation->exteriorLights->rightTurnSignal);
    ASSERT_TRUE(observation->longitudinalAccelerationMps2.has_value());
    EXPECT_NEAR(*observation->longitudinalAccelerationMps2, -3.5, 0.05);
}

TEST(CamEncoder, EmergencyVehicleSetsLightBarAndSiren)
{
    CamState state;
    state.position = { 52.5, 13.4 };
    state.emergency = true;

    const auto observation = roundTrip(state);
    ASSERT_TRUE(observation.has_value());
    EXPECT_TRUE(observation->lightBarActive);
    EXPECT_TRUE(observation->sirenActive);
}

/**
 * Negative und über 360 Grad hinausgehende Kurse müssen im erlaubten Bereich landen,
 * sonst lehnt die Kodierung sie ab
 */
TEST(CamEncoder, HeadingIsNormalised)
{
    for (const auto [input, expected] : { std::pair { -90.0, 270.0 }, std::pair { 450.0, 90.0 },
                                          std::pair { 359.99, 0.0 }, std::pair { 0.0, 0.0 } }) {
        CamState state = cyclistCamState();
        state.position = { 52.5, 13.4 };
        state.headingDeg = input;

        const auto observation = roundTrip(state);
        ASSERT_TRUE(observation.has_value()) << "Kurs " << input;
        ASSERT_TRUE(observation->headingDeg.has_value()) << "Kurs " << input;
        EXPECT_NEAR(*observation->headingDeg, expected, 0.05) << "Kurs " << input;
    }
}

/**
 * Die Maßfelder der CAM enden bei 6,0 m Breite und 102,1 m Länge. Ein größerer Wert wird als
 * "outOfRange" gemeldet – die Nachricht bleibt gültig, der Empfänger kennt das Maß nur nicht.
 */
TEST(CamEncoder, OversizedDimensionsReportOutOfRange)
{
    CamState state;
    state.position = { 52.5, 13.4 };
    state.lengthMeters = 180.0;
    state.widthMeters = 12.0;

    const auto observation = roundTrip(state);
    ASSERT_TRUE(observation.has_value());
    EXPECT_FALSE(observation->widthMeters.has_value());
    EXPECT_FALSE(observation->lengthMeters.has_value());
}

/**
 * Der größte noch darstellbare Wert muss dagegen ankommen
 */
TEST(CamEncoder, LargestRepresentableDimensionsSurvive)
{
    CamState state;
    state.position = { 52.5, 13.4 };
    state.lengthMeters = 102.1;
    state.widthMeters = 6.0;

    const auto observation = roundTrip(state);
    ASSERT_TRUE(observation.has_value());
    ASSERT_TRUE(observation->widthMeters.has_value());
    EXPECT_NEAR(*observation->widthMeters, 6.0, 0.01);
    ASSERT_TRUE(observation->lengthMeters.has_value());
    EXPECT_NEAR(*observation->lengthMeters, 102.1, 0.01);
}

/**
 * Die gemeldete Positionsgüte ist für ein Rad der wichtigste Zusatzwert – sie muss ankommen
 */
TEST(CamEncoder, PositionConfidenceIsEncoded)
{
    CamState state = cyclistCamState();
    state.position = { 52.5, 13.4 };
    state.positionConfidenceMeters = 7.5;

    std::string error;
    const std::string uper = encodeCamToUper(state, itsTime, error);
    ASSERT_TRUE(error.empty()) << error;
    ASSERT_FALSE(uper.empty());

    vanetza::asn1::r1::Cam decoded;
    ASSERT_TRUE(decoded.decode(vanetza::ByteBuffer(uper.begin(), uper.end())));
    const auto& ellipse = decoded->cam.camParameters.basicContainer.referencePosition.positionConfidenceEllipse;
    // SemiAxisLength zählt in Zentimetern
    EXPECT_EQ(ellipse.semiMajorConfidence, 750);
    EXPECT_EQ(ellipse.semiMinorConfidence, 750);
}

/**
 * Erzeugt die Hex-Darstellung der Fixture-CAM eines Rades. Nur zum Nachziehen der Fixture
 * gedacht, siehe die Regenerierung in cyclist_cam.hpp.
 */
TEST(CamEncoder, DISABLED_PrintCyclistFixture)
{
    const CamState state = fixtureState();

    std::string error;
    const std::string uper = encodeCamToUper(state, 0x0000ABCD, error);
    ASSERT_TRUE(error.empty()) << error;
    std::string hex;
    for (const unsigned char byte : uper) {
        char buffer[3];
        std::snprintf(buffer, sizeof(buffer), "%02x", byte);
        hex += buffer;
    }
    std::cout << "CYCLIST_CAM_HEX=" << hex << "\n";
}

/**
 * Die Fixture hält die Kodierung fest: ändert sie sich, fällt das hier auf und nicht erst,
 * wenn die Bytes über die Luft gehen. Dieselben Bytes nutzen auch das Python-Werkzeug für den
 * HackRF und die Kotlin-Tests.
 */
TEST(CamEncoder, MatchesCyclistFixture)
{
    std::string error;
    const std::string uper = encodeCamToUper(fixtureState(), fixtureTimestamp, error);
    ASSERT_TRUE(error.empty()) << error;

    const auto expected = fixtures::fromHex(fixtures::cyclistCamHex);
    const std::vector<std::uint8_t> actual(uper.begin(), uper.end());
    EXPECT_EQ(actual, expected);
}

/**
 * Und der eigene Decoder muss die Fixture lesen können
 */
TEST(CamEncoder, FixtureDecodesToCyclist)
{
    const auto bytes = fixtures::fromHex(fixtures::cyclistCamHex);
    const auto observation = decodeCam(bytes.data(), bytes.size());
    ASSERT_TRUE(observation.has_value());
    EXPECT_EQ(observation->stationType, citsbike::StationType::cyclist);
    EXPECT_EQ(observation->stationId, 0x50EDA1FCu);
    ASSERT_TRUE(observation->speedMps.has_value());
    EXPECT_NEAR(*observation->speedMps, 5.0, 0.005);
    ASSERT_TRUE(observation->headingDeg.has_value());
    EXPECT_NEAR(*observation->headingDeg, 305.9, 0.05);
}
