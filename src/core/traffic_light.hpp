// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "geo.hpp"
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace citsbike
{

/**
 * Zustand einer Signalgruppe. Werte wie MovementPhaseState (SAE J2735 / ISO 19091),
 * damit sie unverändert durchs Protokoll gehen.
 */
enum class SignalPhase : int
{
    unavailable = 0,
    dark = 1,
    flashingRed = 2,        // stop-Then-Proceed
    red = 3,                // stop-And-Remain
    redAmber = 4,           // pre-Movement
    greenPermissive = 5,    // Grün, aber bedingt verträglich (z.B. Abbiegen mit Gegenverkehr)
    green = 6,              // protected-Movement-Allowed
    amberPermissive = 7,
    amber = 8,              // protected-clearance
    flashingAmber = 9,      // caution-Conflicting-Traffic
};

SignalPhase toSignalPhase(long rawValue);
std::string_view signalPhaseKey(SignalPhase phase);

/**
 * Fahrtrichtung über die Kreuzung. Werte = Bitposition in AllowedManeuvers.
 */
enum class Maneuver : int
{
    straight = 0,
    left = 1,
    right = 2,
};

std::string_view maneuverKey(Maneuver maneuver);

constexpr unsigned maneuverBit(Maneuver maneuver)
{
    return 1u << static_cast<unsigned>(maneuver);
}

/**
 * Als was der Nutzer unterwegs ist – bestimmt, welche Signale einer Kreuzung für ihn gelten.
 * Werte gehen unverändert durchs Protokoll.
 */
enum class RoadUserRole : int
{
    cyclist = 0,
    car = 1,
    pedestrian = 2,
};

std::string_view roadUserRoleKey(RoadUserRole role);
std::optional<RoadUserRole> toRoadUserRole(long rawValue);
std::optional<RoadUserRole> roadUserRoleFromKey(std::string_view key);

struct LaneConnection
{
    int signalGroup = 0;
    // Bitmaske aus maneuverBit(); 0 = in der MAPEM nicht angegeben
    unsigned maneuvers = 0;
    // Fahrstreifen, auf den die Verbindung führt (bei Furten: das andere Ende)
    int connectingLaneId = 0;
};

/**
 * Zufahrts-Fahrstreifen einer Kreuzung (nur diese sind für die Ampelzuordnung relevant)
 */
struct MapLane
{
    int laneId = 0;
    std::optional<int> approachId;
    bool cyclistAllowed = false;
    // Für den allgemeinen Kfz-Verkehr freigegeben (also z.B. keine reine Busspur)
    bool motorAllowed = false;
    // Eigener Radfahrstreifen (LaneType bikeLane)
    bool isBikeLane = false;
    // Knoten relativ zum Referenzpunkt in Metern; der erste liegt an der Haltlinie bzw. am Bordstein
    std::vector<LocalPoint> nodes;
    std::vector<LaneConnection> connections;
};

/**
 * Ausfahrt-Fahrstreifen: wohin ein Abbiegeweg führt (für die Frage, welche Furt er kreuzt)
 */
struct EgressLane
{
    int laneId = 0;
    // Beginn an der Kreuzung und Richtung, in die der Fahrstreifen von dort wegführt
    LocalPoint start;
    std::optional<double> headingDeg;
};

struct IntersectionGeometry
{
    std::uint32_t intersectionId = 0;
    int revision = 0;
    GeoPosition referencePoint;
    std::vector<MapLane> ingressLanes;
    // Fußgängerfurten: je Ende ein Fahrstreifen, verbunden über connectingLaneId
    std::vector<MapLane> crosswalkLanes;
    std::vector<EgressLane> egressLanes;
    // Manche Anlagen senden ihre Geometrie in mehreren MAPEM (layerID); 0 = nicht angegeben
    int layerId = 0;
};

/**
 * Dekodierte, ASN.1-freie Sicht auf eine MAPEM
 */
struct MapObservation
{
    std::uint32_t stationId = 0;
    std::vector<IntersectionGeometry> intersections;
};

/**
 * Restzeit des aktuellen Signalzustands, wie sie die Anlage ankündigt
 */
struct RemainingTime
{
    double seconds = 0.0;
    // true: nur eine Untergrenze (frühestes Ende) – der Zustand kann länger dauern
    bool isMinimum = false;

    bool operator==(const RemainingTime&) const = default;
};

/**
 * Restzeit aus einer TimeMark der SPATEM und dem Zeitstempel derselben Nachricht.
 *
 * TimeMark zählt Zehntelsekunden seit Beginn der laufenden Stunde (UTC). Gerechnet wird gegen den
 * Zeitstempel der Anlage, nicht gegen die eigene Uhr – die muss dafür also nicht stimmen.
 *
 * @param timeMark Zehntelsekunden in der Stunde (0..35999); 36000 und 36001 bedeuten "unbekannt"
 * @param minuteOfYear Minute des Jahres laut Anlage (moy)
 * @param millisecondOfMinute Millisekunde in der Minute laut Anlage (DSecond, bis 60999 bei Schaltsekunde)
 * @return Sekunden bis zur TimeMark; nullopt bei unbekannten oder unplausiblen Werten
 */
std::optional<double> secondsUntilTimeMark(long timeMark, long minuteOfYear, long millisecondOfMinute);

struct SignalGroupState
{
    int signalGroup = 0;
    SignalPhase phase = SignalPhase::unavailable;
    // Nur wenn die Anlage Restzeiten sendet; gültig zum Empfangszeitpunkt
    std::optional<RemainingTime> remaining = std::nullopt;
};

struct IntersectionSignalState
{
    std::uint32_t intersectionId = 0;
    std::vector<SignalGroupState> groups;
    // Zeitstempel der Anlage (moy und timeStamp) in Millisekunden seit Jahresbeginn. Die Restzeiten beziehen sich
    // darauf; manche Anlagen aktualisieren ihn nur einmal pro Sekunde, senden aber öfter.
    std::optional<std::int64_t> stationTimeMs = std::nullopt;
};

/**
 * Dekodierte, ASN.1-freie Sicht auf eine SPATEM
 */
struct SpatObservation
{
    std::uint32_t stationId = 0;
    std::vector<IntersectionSignalState> intersections;
};

struct SignalReport
{
    Maneuver maneuver = Maneuver::straight;
    SignalPhase phase = SignalPhase::unavailable;
    std::optional<RemainingTime> remaining = std::nullopt;
    // true: Auf diesem Weg kreuzt man eine Fußgängerfurt, die gerade Grün zeigt, und das eigene Signal ist nicht Rot
    bool pedestriansCrossing = false;
};

/**
 * Die Ampel, auf die das Rad gerade zufährt
 */
struct TrafficLightReport
{
    std::uint32_t stationId = 0;
    std::uint32_t intersectionId = 0;
    // Entfernung bis zur Haltlinie entlang der Zufahrt
    double distanceMeters = 0.0;
    // Je Fahrtrichtung ein Signal, Reihenfolge links – geradeaus – rechts
    std::vector<SignalReport> signalReports;
    // true: Fußgängerfurt (ein Signal, Entfernung bis zum Bordstein) statt Zufahrt
    bool crosswalk = false;
    // Fahrstreifen der Zufahrt bzw. beide Enden der Furt – zum Wiederfinden in der Kreuzungssicht
    std::vector<int> laneIds;
};

/**
 * Art eines Elements der Kreuzungssicht. Werte gehen unverändert durchs Protokoll.
 */
enum class JunctionElementKind : int
{
    // Fahrstreifen für den allgemeinen Kfz-Verkehr (auch: MAPEM macht keine Angabe)
    motor = 0,
    // Radfahrstreifen oder nur für den Radverkehr freigegeben
    cycle = 1,
    // Weder Kfz noch Rad, z.B. reine Busspur
    other = 2,
    crosswalk = 3,
};

std::string_view junctionElementKindKey(JunctionElementKind kind);

struct JunctionSignal
{
    Maneuver maneuver = Maneuver::straight;
    SignalPhase phase = SignalPhase::unavailable;
};

/**
 * Ein Zufahrts-Fahrstreifen oder eine Fußgängerfurt mit dem aktuellen Signal
 */
struct JunctionElement
{
    JunctionElementKind kind = JunctionElementKind::motor;
    // Linienzug relativ zum Referenzpunkt in Metern. Zufahrt: der erste Punkt liegt an der Haltlinie.
    // Furt: von Bordstein zu Bordstein.
    std::vector<LocalPoint> points;
    // Zufahrt: je Fahrtrichtung ein Signal, Reihenfolge links – geradeaus – rechts. Furt: genau eines.
    std::vector<JunctionSignal> signalStates;
    // Gehört zur Zufahrt bzw. Furt, deren Ampel als die eigene gemeldet wird
    bool own = false;
};

/**
 * Alle Zufahrten und Furten der nächstgelegenen Kreuzung – unabhängig von Rolle und eigener Fahrtrichtung
 */
struct JunctionReport
{
    std::uint32_t stationId = 0;
    std::uint32_t intersectionId = 0;
    // Ändert sich mit jeder neuen Geometrie. Bei gleichem Wert sind Anzahl, Reihenfolge, Art und Punkte
    // der Elemente unverändert – nur die Signale wechseln.
    std::uint32_t geometryVersion = 0;
    GeoPosition referencePoint;
    // Entfernung zum Referenzpunkt
    double distanceMeters = 0.0;
    std::vector<JunctionElement> elements;
};

} // namespace citsbike
