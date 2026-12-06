// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "geo.hpp"
#include "observations.hpp"
#include <cstdint>
#include <optional>

namespace citsbike
{

/**
 * Was eine CAM über die eigene Station meldet – ohne Vanetza, damit die Erzeugung
 * und ihre Regeln ohne ASN.1 prüfbar bleiben. Kodiert wird das in v2x/cam_encoder.hpp.
 *
 * Die Vorgaben der Vertrauensfelder entsprechen dem, was der Simulator bisher fest
 * gesetzt hat. Ein echter Sender überschreibt sie mit den Werten seiner Quelle.
 */
struct CamState
{
    std::uint32_t stationId = 0;
    StationType stationType = StationType::passengerCar;
    GeoPosition position;
    // Ohne Angabe meldet die CAM "nicht verfügbar" statt null – eine Null wäre eine Behauptung
    std::optional<double> headingDeg;
    std::optional<double> speedMps;
    double lengthMeters = 4.6;
    double widthMeters = 1.85;
    bool emergency = false;

    // Halbachsen der Positionsellipse; beim Rad die Genauigkeit des GNSS
    double positionConfidenceMeters = 3.0;
    // Vertrauen in Kurs und Geschwindigkeit, in Grad bzw. m/s
    double headingConfidenceDeg = 1.0;
    double speedConfidenceMps = 0.1;

    // Ohne Angabe meldet die CAM "nicht verfügbar", wie viele ältere Fahrzeuge
    std::optional<double> accelerationMps2;
    std::optional<double> yawRateDegPerSec;
    // Brems- und Gaspedal (accelerationControl); nullopt = Feld fehlt
    std::optional<bool> brakePedal;
    bool gasPedal = false;
    // Blinker (Low-Frequency-Container); nullopt = Container fehlt
    std::optional<bool> leftIndicator;
    bool rightIndicator = false;
};

/**
 * Zustand mit den Maßen, die der eigene Empfänger für diesen Stationstyp annimmt
 * (observations.cpp, defaultDimensions). Damit meldet die Station dasselbe, was sie selbst erwartet.
 * Typen ohne sinnvolle Maße (etwa roadSideUnit) behalten die Vorgaben.
 */
inline CamState camStateForType(StationType stationType)
{
    CamState state;
    state.stationType = stationType;
    const VehicleDimensions dimensions = defaultDimensions(stationType);
    if (dimensions.length > 0.0 && dimensions.width > 0.0) {
        state.lengthMeters = dimensions.length;
        state.widthMeters = dimensions.width;
    }
    return state;
}

/**
 * Ein Fahrrad mit Fahrer: 1,8 x 0,7 m
 */
inline CamState cyclistCamState()
{
    return camStateForType(StationType::cyclist);
}

} // namespace citsbike
