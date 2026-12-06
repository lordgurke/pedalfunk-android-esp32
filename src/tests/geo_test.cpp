// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "geo.hpp"
#include <gtest/gtest.h>

using namespace citsbike;

TEST(Geo, ProjectAndUnprojectRoundTrip)
{
    const LocalProjection projection({ 52.5163, 13.3777 });
    const GeoPosition original { 52.5200, 13.3700 };
    const GeoPosition restored = projection.unproject(projection.project(original));
    EXPECT_NEAR(restored.latitudeDeg, original.latitudeDeg, 1e-9);
    EXPECT_NEAR(restored.longitudeDeg, original.longitudeDeg, 1e-9);
}

TEST(Geo, OneArcMinuteLatitudeIsAboutOneNauticalMile)
{
    const LocalProjection projection({ 50.0, 8.0 });
    const LocalPoint point = projection.project({ 50.0 + 1.0 / 60.0, 8.0 });
    EXPECT_NEAR(point.north, 1853.0, 5.0);
    EXPECT_NEAR(point.east, 0.0, 1e-6);
}

TEST(Geo, BearingIsClockwiseFromNorth)
{
    const LocalPoint origin {};
    EXPECT_NEAR(bearingDeg(origin, { 0.0, 10.0 }), 0.0, 1e-9);
    EXPECT_NEAR(bearingDeg(origin, { 10.0, 0.0 }), 90.0, 1e-9);
    EXPECT_NEAR(bearingDeg(origin, { 0.0, -10.0 }), 180.0, 1e-9);
    EXPECT_NEAR(bearingDeg(origin, { -10.0, 0.0 }), 270.0, 1e-9);
}

TEST(Geo, NormalizeAngle)
{
    EXPECT_DOUBLE_EQ(normalizeAngleDeg(190.0), -170.0);
    EXPECT_DOUBLE_EQ(normalizeAngleDeg(-190.0), 170.0);
    EXPECT_DOUBLE_EQ(normalizeAngleDeg(360.0), 0.0);
}
