// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "geo.hpp"
#include <cstdint>
#include <optional>
#include <string_view>

namespace citsbike
{

/**
 * StationType nach ETSI TS 102 894-2 (r1) bzw. TrafficParticipantType (r2).
 * Werte 0..11 sind in beiden Releases identisch.
 */
enum class StationType : int
{
    unknown = 0,
    pedestrian = 1,
    cyclist = 2,
    moped = 3,
    motorcycle = 4,
    passengerCar = 5,
    bus = 6,
    lightTruck = 7,
    heavyTruck = 8,
    trailer = 9,
    specialVehicle = 10,
    tram = 11,
    lightVruVehicle = 12,
    animal = 13,
    agricultural = 14,
    roadSideUnit = 15,
};

StationType toStationType(long rawValue);
std::string_view stationTypeKey(StationType type);

struct VehicleDimensions
{
    double length = 0.0;
    double width = 0.0;
};

/**
 * Plausible Default-Abmessungen, falls die CAM keine liefert
 */
VehicleDimensions defaultDimensions(StationType type);

/**
 * Außenbeleuchtung aus dem Low-Frequency-Container der CAM
 */
struct ExteriorLights
{
    bool leftTurnSignal = false;
    bool rightTurnSignal = false;
    bool lowBeam = false;
};

/**
 * Dekodierte, ASN.1-freie Sicht auf eine CAM
 */
struct CamObservation
{
    std::uint32_t stationId = 0;
    int protocolVersion = 0;
    StationType stationType = StationType::unknown;
    std::uint16_t generationDeltaTime = 0;
    GeoPosition position;
    std::optional<double> headingDeg;
    std::optional<double> speedMps;
    // Positiv = gegen den Uhrzeigersinn (nach links), wie in ETSI YawRate definiert
    std::optional<double> yawRateDegPerSec;
    std::optional<double> lengthMeters;
    std::optional<double> widthMeters;
    bool lightBarActive = false;
    bool sirenActive = false;
    // Positiv = beschleunigt, negativ = verzögert
    std::optional<double> longitudinalAccelerationMps2;
    // nullopt, wenn das Fahrzeug die Fahrtrichtung nicht meldet
    std::optional<bool> reversing;
    bool brakePedal = false;
    bool gasPedal = false;
    // Nur in CAMs mit Low-Frequency-Container (höchstens alle 500 ms)
    std::optional<ExteriorLights> exteriorLights;
};

/**
 * Dekodierte, ASN.1-freie Sicht auf eine DENM
 */
struct DenmObservation
{
    std::uint32_t originatingStationId = 0;
    std::uint16_t sequenceNumber = 0;
    int protocolVersion = 0;
    StationType stationType = StationType::unknown;
    GeoPosition eventPosition;
    std::optional<int> causeCode;
    std::optional<int> subCauseCode;
    std::uint32_t validityDurationSeconds = 600;
    bool isTermination = false;
};

/**
 * Kurzbezeichner der Hauptursache (DENM causeCode), leer wenn unbekannt
 */
std::string_view causeCodeKey(int causeCode);

} // namespace citsbike
