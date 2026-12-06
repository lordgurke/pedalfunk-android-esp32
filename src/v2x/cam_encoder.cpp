// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "cam_encoder.hpp"
#include "asn1_bits.hpp"
#include <vanetza/facilities/cam_functions.hpp>
#include <vanetza/units/angle.hpp>
#include <vanetza/units/length.hpp>
#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace citsbike
{

namespace
{

/**
 * Rechnet einen Messwert in ein ETSI-Vertrauensfeld um.
 *
 * @param value Messwert in der Einheit des Feldes (z.B. Grad oder m/s)
 * @param unit Schrittweite des Feldes (z.B. 0,1 Grad)
 * @param outOfRange Wert für "größer als der Bereich"
 * @param unavailable Wert für "nicht verfügbar"
 */
long confidenceValue(double value, double unit, long outOfRange, long unavailable)
{
    if (!std::isfinite(value) || value <= 0.0) {
        return unavailable;
    }
    const long steps = std::lround(value / unit);
    if (steps < 1) {
        // Genauer als das Feld auflösen kann – der kleinste Wert ist die ehrlichste Angabe
        return 1;
    }
    return steps >= outOfRange ? outOfRange : steps;
}

/**
 * Längenmaß in die ETSI-Einheit 0,1 m bringen.
 *
 * Ein zu großer Wert wird als "outOfRange" gemeldet und nicht beschnitten – genau dafür sieht die
 * Norm diesen Wert vor, und ein beschnittenes Maß wäre eine falsche Angabe. Der eigene Decoder
 * nimmt outOfRange als "keine Angabe".
 */
long dimensionValue(double meters, long outOfRange)
{
    if (!std::isfinite(meters)) {
        return outOfRange;
    }
    const long steps = std::lround(meters * 10.0);
    if (steps < 1) {
        return 1;
    }
    return steps >= outOfRange ? outOfRange : steps;
}

/**
 * Kurs auf die ETSI-Einheit 0,1 Grad im Bereich 0 bis 3599 bringen
 */
long headingTenthDegrees(double headingDeg)
{
    long tenths = std::lround(headingDeg * 10.0) % 3600;
    if (tenths < 0) {
        tenths += 3600;
    }
    return tenths;
}

vanetza::PositionFix positionFix(const CamState& state)
{
    using namespace vanetza::units;
    vanetza::PositionFix fix;
    fix.latitude = state.position.latitudeDeg * degree;
    fix.longitude = state.position.longitudeDeg * degree;
    fix.confidence.semi_major = state.positionConfidenceMeters * si::meter;
    fix.confidence.semi_minor = state.positionConfidenceMeters * si::meter;
    return fix;
}

} // namespace

vanetza::asn1::r1::Cam encodeCam(const CamState& state, std::int64_t itsTimestampMs)
{
    vanetza::asn1::r1::Cam message;
    message->header.protocolVersion = 2;
    message->header.messageID = ItsPduHeader__messageID_cam;
    message->header.stationID = state.stationId;

    CoopAwareness_t& cam = message->cam;
    cam.generationDeltaTime = static_cast<long>(itsTimestampMs & 0xFFFF);
    cam.camParameters.basicContainer.stationType = static_cast<long>(state.stationType);
    vanetza::facilities::copy(positionFix(state), cam.camParameters.basicContainer.referencePosition);

    cam.camParameters.highFrequencyContainer.present = HighFrequencyContainer_PR_basicVehicleContainerHighFrequency;
    auto& highFrequency = cam.camParameters.highFrequencyContainer.choice.basicVehicleContainerHighFrequency;
    if (state.headingDeg) {
        highFrequency.heading.headingValue = headingTenthDegrees(*state.headingDeg);
        highFrequency.heading.headingConfidence =
            confidenceValue(state.headingConfidenceDeg, 0.1, HeadingConfidence_outOfRange, HeadingConfidence_unavailable);
    } else {
        highFrequency.heading.headingValue = HeadingValue_unavailable;
        highFrequency.heading.headingConfidence = HeadingConfidence_unavailable;
    }
    if (state.speedMps) {
        highFrequency.speed.speedValue =
            std::clamp(std::lround(*state.speedMps * 100.0), 0L, static_cast<long>(SpeedValue_unavailable) - 1);
        highFrequency.speed.speedConfidence =
            confidenceValue(state.speedConfidenceMps, 0.01, SpeedConfidence_outOfRange, SpeedConfidence_unavailable);
    } else {
        highFrequency.speed.speedValue = SpeedValue_unavailable;
        highFrequency.speed.speedConfidence = SpeedConfidence_unavailable;
    }
    highFrequency.driveDirection = DriveDirection_forward;
    highFrequency.vehicleLength.vehicleLengthValue =
        dimensionValue(state.lengthMeters, VehicleLengthValue_outOfRange);
    highFrequency.vehicleLength.vehicleLengthConfidenceIndication = VehicleLengthConfidenceIndication_noTrailerPresent;
    highFrequency.vehicleWidth = dimensionValue(state.widthMeters, VehicleWidth_outOfRange);
    if (state.accelerationMps2) {
        highFrequency.longitudinalAcceleration.longitudinalAccelerationValue =
            std::clamp(std::lround(*state.accelerationMps2 * 10.0),
                       -(static_cast<long>(LongitudinalAccelerationValue_unavailable) - 1),
                       static_cast<long>(LongitudinalAccelerationValue_unavailable) - 1);
        highFrequency.longitudinalAcceleration.longitudinalAccelerationConfidence = 10;
    } else {
        highFrequency.longitudinalAcceleration.longitudinalAccelerationValue = LongitudinalAccelerationValue_unavailable;
        highFrequency.longitudinalAcceleration.longitudinalAccelerationConfidence = AccelerationConfidence_unavailable;
    }
    highFrequency.curvature.curvatureValue = CurvatureValue_unavailable;
    highFrequency.curvature.curvatureConfidence = CurvatureConfidence_unavailable;
    highFrequency.curvatureCalculationMode = CurvatureCalculationMode_yawRateUsed;
    // 0,01 Grad/s, positiv = gegen den Uhrzeigersinn
    if (state.yawRateDegPerSec) {
        highFrequency.yawRate.yawRateValue =
            std::clamp(std::lround(*state.yawRateDegPerSec * 100.0),
                       -(static_cast<long>(YawRateValue_unavailable) - 1),
                       static_cast<long>(YawRateValue_unavailable) - 1);
        highFrequency.yawRate.yawRateConfidence = YawRateConfidence_degSec_001_00;
    } else {
        highFrequency.yawRate.yawRateValue = YawRateValue_unavailable;
        highFrequency.yawRate.yawRateConfidence = YawRateConfidence_unavailable;
    }
    if (state.brakePedal) {
        auto* control = vanetza::asn1::allocate<AccelerationControl_t>();
        control->buf = static_cast<std::uint8_t*>(vanetza::asn1::allocate(1));
        control->size = 1;
        control->bits_unused = 1;
        // Bit 0 = brakePedalEngaged, Bit 1 = gasPedalEngaged
        control->buf[0] = static_cast<std::uint8_t>((*state.brakePedal ? 0x80 : 0x00) | (state.gasPedal ? 0x40 : 0x00));
        highFrequency.accelerationControl = control;
    }

    if (state.leftIndicator) {
        auto* lowFrequency = vanetza::asn1::allocate<LowFrequencyContainer_t>();
        lowFrequency->present = LowFrequencyContainer_PR_basicVehicleContainerLowFrequency;
        auto& vehicleLowFrequency = lowFrequency->choice.basicVehicleContainerLowFrequency;
        vehicleLowFrequency.vehicleRole = VehicleRole_default;
        // ExteriorLights: Bit 2 Blinker links, Bit 3 Blinker rechts
        std::initializer_list<unsigned> none {};
        std::initializer_list<unsigned> left { 2u };
        std::initializer_list<unsigned> right { 3u };
        std::initializer_list<unsigned> both { 2u, 3u };
        setBits(vehicleLowFrequency.exteriorLights, 8,
            *state.leftIndicator ? (state.rightIndicator ? both : left) : (state.rightIndicator ? right : none));
        cam.camParameters.lowFrequencyContainer = lowFrequency;
    }

    if (state.emergency) {
        auto* special = vanetza::asn1::allocate<SpecialVehicleContainer_t>();
        special->present = SpecialVehicleContainer_PR_emergencyContainer;
        auto& lightBarSiren = special->choice.emergencyContainer.lightBarSirenInUse;
        lightBarSiren.buf = static_cast<std::uint8_t*>(vanetza::asn1::allocate(1));
        lightBarSiren.size = 1;
        lightBarSiren.bits_unused = 6;
        // Bit 0 = lightBarActivated, Bit 1 = sirenActivated
        lightBarSiren.buf[0] = 0xC0;
        cam.camParameters.specialVehicleContainer = special;
    }

    return message;
}

std::string encodeCamToUper(const CamState& state, std::int64_t itsTimestampMs, std::string& error)
{
    const vanetza::asn1::r1::Cam message = encodeCam(state, itsTimestampMs);
    if (!message.validate(error)) {
        return {};
    }
    const vanetza::ByteBuffer buffer = message.encode();
    return std::string(buffer.begin(), buffer.end());
}

} // namespace citsbike
