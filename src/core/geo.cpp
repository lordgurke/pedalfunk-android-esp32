// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "geo.hpp"
#include <cmath>
#include <numbers>

namespace citsbike
{

namespace
{

// Mittlerer Erdradius (IUGG)
constexpr double earthRadiusMeters = 6371008.8;
constexpr double degToRad = std::numbers::pi / 180.0;

} // namespace

LocalProjection::LocalProjection(const GeoPosition& origin) :
    origin_(origin),
    metersPerDegreeLatitude_(earthRadiusMeters * degToRad),
    metersPerDegreeLongitude_(earthRadiusMeters * degToRad * std::cos(origin.latitudeDeg * degToRad))
{
}

LocalPoint LocalProjection::project(const GeoPosition& position) const
{
    // Datumsgrenze: Längendifferenz auf [-180, 180) bringen
    const double deltaLongitude = normalizeAngleDeg(position.longitudeDeg - origin_.longitudeDeg);
    return LocalPoint {
        deltaLongitude * metersPerDegreeLongitude_,
        (position.latitudeDeg - origin_.latitudeDeg) * metersPerDegreeLatitude_
    };
}

GeoPosition LocalProjection::unproject(const LocalPoint& point) const
{
    return GeoPosition {
        origin_.latitudeDeg + point.north / metersPerDegreeLatitude_,
        normalizeAngleDeg(origin_.longitudeDeg + point.east / metersPerDegreeLongitude_)
    };
}

LocalPoint headingToUnitVector(double headingDeg)
{
    const double headingRad = headingDeg * degToRad;
    return LocalPoint { std::sin(headingRad), std::cos(headingRad) };
}

double normalizeAngleDeg(double angleDeg)
{
    double normalized = std::fmod(angleDeg + 180.0, 360.0);
    if (normalized < 0.0) {
        normalized += 360.0;
    }
    return normalized - 180.0;
}

double bearingDeg(const LocalPoint& from, const LocalPoint& to)
{
    const double bearing = std::atan2(to.east - from.east, to.north - from.north) / degToRad;
    return bearing < 0.0 ? bearing + 360.0 : bearing;
}

double distance(const LocalPoint& a, const LocalPoint& b)
{
    return std::hypot(a.east - b.east, a.north - b.north);
}

} // namespace citsbike
