// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "ego_report.hpp"
#include <gtest/gtest.h>
#include <cmath>

using namespace citsbike;

namespace
{

EgoReport validReport()
{
    EgoReport report;
    report.position = { 52.5163, 13.3777 };
    report.speedMps = 5.0;
    report.headingDeg = 90.0;
    report.accuracyMeters = 4.0;
    report.ageSeconds = 0.3;
    return report;
}

} // namespace

TEST(EgoReport, AcceptsPlausibleReport)
{
    EXPECT_FALSE(validateEgoReport(validReport(), {}).has_value());
}

TEST(EgoReport, OptionalFieldsMayBeMissing)
{
    EgoReport report = validReport();
    report.speedMps.reset();
    report.headingDeg.reset();
    report.accuracyMeters.reset();
    EXPECT_FALSE(validateEgoReport(report, {}).has_value());
}

TEST(EgoReport, RejectsOutOfRangeValues)
{
    EgoReport report = validReport();
    report.position.latitudeDeg = 91.0;
    EXPECT_EQ(validateEgoReport(report, {}), "latitude");

    report = validReport();
    report.position.longitudeDeg = std::nan("");
    EXPECT_EQ(validateEgoReport(report, {}), "longitude");

    report = validReport();
    report.headingDeg = 400.0;
    EXPECT_EQ(validateEgoReport(report, {}), "heading");

    report = validReport();
    report.speedMps = -1.0;
    EXPECT_EQ(validateEgoReport(report, {}), "speed");
}

TEST(EgoReport, RejectsStaleOrInaccuratePositions)
{
    EgoReport report = validReport();
    report.ageSeconds = 10.0;
    EXPECT_EQ(validateEgoReport(report, {}), "age");

    report = validReport();
    report.ageSeconds = -0.5;
    EXPECT_EQ(validateEgoReport(report, {}), "age");

    report = validReport();
    report.accuracyMeters = 120.0;
    EXPECT_EQ(validateEgoReport(report, {}), "accuracy");
}

TEST(EgoReport, ValidatesYawRate)
{
    EgoReport report;
    report.position = { 52.5163, 13.3777 };
    report.yawRateDegPerSec = -35.0;
    EXPECT_FALSE(validateEgoReport(report, {}).has_value());

    report.yawRateDegPerSec = 500.0;
    EXPECT_EQ(validateEgoReport(report, {}), "yaw-rate");
    report.yawRateDegPerSec = std::nan("");
    EXPECT_EQ(validateEgoReport(report, {}), "yaw-rate");
}

TEST(EgoReport, ValidatesAcceleration)
{
    EgoReport report;
    report.position = { 52.5163, 13.3777 };
    report.accelerationMps2 = -3.2;
    EXPECT_FALSE(validateEgoReport(report, {}).has_value());

    report.accelerationMps2 = 40.0;
    EXPECT_EQ(validateEgoReport(report, {}), "acceleration");
    report.accelerationMps2 = std::nan("");
    EXPECT_EQ(validateEgoReport(report, {}), "acceleration");
}
