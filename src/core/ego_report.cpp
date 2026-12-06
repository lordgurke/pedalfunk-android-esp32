// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "ego_report.hpp"
#include <cmath>

namespace citsbike
{

namespace
{

bool isFiniteInRange(double value, double minimum, double maximum)
{
    return std::isfinite(value) && value >= minimum && value <= maximum;
}

} // namespace

std::optional<std::string_view> validateEgoReport(const EgoReport& report, const EgoReportLimits& limits)
{
    if (!isFiniteInRange(report.position.latitudeDeg, -90.0, 90.0)) {
        return "latitude";
    }
    if (!isFiniteInRange(report.position.longitudeDeg, -180.0, 180.0)) {
        return "longitude";
    }
    if (report.speedMps && !isFiniteInRange(*report.speedMps, 0.0, limits.maxSpeedMps)) {
        return "speed";
    }
    if (report.headingDeg && !isFiniteInRange(*report.headingDeg, 0.0, 360.0)) {
        return "heading";
    }
    if (report.accuracyMeters && !isFiniteInRange(*report.accuracyMeters, 0.0, limits.maxAccuracyMeters)) {
        return "accuracy";
    }
    if (report.yawRateDegPerSec
        && !isFiniteInRange(*report.yawRateDegPerSec, -limits.maxYawRateDegPerSec, limits.maxYawRateDegPerSec)) {
        return "yaw-rate";
    }
    if (report.accelerationMps2
        && !isFiniteInRange(*report.accelerationMps2, -limits.maxAccelerationMps2, limits.maxAccelerationMps2)) {
        return "acceleration";
    }
    if (report.speedAccuracyMps
        && !isFiniteInRange(*report.speedAccuracyMps, 0.0, limits.maxSpeedAccuracyMps)) {
        return "speed-accuracy";
    }
    if (report.headingAccuracyDeg
        && !isFiniteInRange(*report.headingAccuracyDeg, 0.0, limits.maxHeadingAccuracyDeg)) {
        return "heading-accuracy";
    }
    if (!isFiniteInRange(report.ageSeconds, 0.0, limits.maxAgeSeconds)) {
        return "age";
    }
    return std::nullopt;
}

} // namespace citsbike
