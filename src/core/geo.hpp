// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

namespace citsbike
{

struct GeoPosition
{
    double latitudeDeg = 0.0;
    double longitudeDeg = 0.0;
};

/**
 * Punkt in einer lokalen Tangentialebene (ENU ohne Höhe), Einheit Meter
 */
struct LocalPoint
{
    double east = 0.0;
    double north = 0.0;
};

/**
 * Äquirektangulare Projektion um einen Ursprung.
 *
 * Für die hier relevanten Distanzen (< wenige km) ist der Fehler
 * gegenüber einer echten ENU-Transformation vernachlässigbar.
 */
class LocalProjection
{
public:
    explicit LocalProjection(const GeoPosition& origin);

    /**
     * @param position WGS84-Position
     * @return Position relativ zum Ursprung in Metern
     */
    LocalPoint project(const GeoPosition& position) const;

    /**
     * @param point Position relativ zum Ursprung in Metern
     * @return WGS84-Position
     */
    GeoPosition unproject(const LocalPoint& point) const;

private:
    GeoPosition origin_;
    double metersPerDegreeLatitude_;
    double metersPerDegreeLongitude_;
};

/**
 * @param headingDeg Kurs im Uhrzeigersinn ab Nord
 * @return Einheitsvektor in Fahrtrichtung
 */
LocalPoint headingToUnitVector(double headingDeg);

/**
 * @return Winkel auf [-180, 180) normalisiert
 */
double normalizeAngleDeg(double angleDeg);

/**
 * @return Peilung von `from` nach `to`, im Uhrzeigersinn ab Nord, [0, 360)
 */
double bearingDeg(const LocalPoint& from, const LocalPoint& to);

double distance(const LocalPoint& a, const LocalPoint& b);

} // namespace citsbike
