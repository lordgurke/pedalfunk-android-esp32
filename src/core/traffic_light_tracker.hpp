// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "situation_tracker.hpp"
#include "traffic_light.hpp"
#include <cstdint>
#include <map>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace citsbike
{

struct TrafficLightParameters
{
    // Ampeln erst ab dieser Entfernung zur Haltlinie anzeigen
    double maxDistanceMeters = 250.0;
    // Nach der Haltlinie noch so weit anzeigen (GNSS-Fehler beim Warten an der Linie)
    double passedToleranceMeters = 8.0;
    // Kurs des Rads muss so genau zur Zufahrtsrichtung passen
    double headingToleranceDeg = 45.0;
    // Erlaubter Querabstand zur Zufahrtsachse: Sockel plus Anteil der Entfernung (Straße muss nicht gerade sein)
    double lateralBaseMeters = 15.0;
    double lateralPerMeter = 0.25;
    // So weit wird in der Karte nach einer eingetragenen Ampel gesucht, um die Ebene der Kreuzung zu
    // bestimmen (gemessen: an zwei Anlagen lagen sie 3 bis 14 m vom Referenzpunkt)
    double signalSearchMeters = 30.0;
    // Fußgänger: so weit vor dem Bordstein und so weit seitlich der Furt gilt deren Signal schon
    double crosswalkApproachMeters = 15.0;
    double crosswalkLateralMeters = 10.0;
    // Fußgänger gelten ab dieser Geschwindigkeit als gehend (dann zählt die Gehrichtung)
    double pedestrianMinSpeedMps = 0.5;
    // Ohne frische SPATEM keine Anzeige – ein veralteter Zustand wäre gefährlicher als keiner
    double maxSpatAgeSeconds = 2.0;
    double maxMapAgeSeconds = 600.0;
    // Teil einer mehrteiligen MAPEM (layerID), der so lange nicht mehr kam, gehört nicht mehr zur Kreuzung
    double maxLayerAgeSeconds = 60.0;
    // Bleibt der Zeitstempel der Anlage länger stehen, läuft ihre Uhr nicht im Sekundentakt – dann zählt das Alter der SPATEM
    double maxStationClockStallSeconds = 3.0;
    std::size_t maxLayersPerIntersection = 8;
    // Kreuzungssicht: nur Kreuzungen, deren Referenzpunkt so nah liegt
    double maxJunctionDistanceMeters = 150.0;
    // Grenzen für die Kreuzungssicht (Nachrichtengröße über BLE). Von langen Fahrstreifen zählt das Stück an der Haltlinie.
    std::size_t maxJunctionElements = 48;
    std::size_t maxJunctionPoints = 6;
    // Schutz gegen Speicherverbrauch durch (gefälschte) Nachrichten
    std::size_t maxIntersections = 64;
};

/**
 * Erste Bedingung, an der die Anzeige einer Kreuzung scheitert – in der Reihenfolge, in der evaluate() prüft
 */
enum class ApproachCheck : int
{
    passed = 0,
    noFix,
    // Keine MAPEM, also keine Zufahrten
    noGeometry,
    // Keine oder zu alte SPATEM
    staleSignals,
    // Kein Kurs (zu langsam)
    noHeading,
    // MAPEM ohne Zufahrt für die eingestellte Rolle
    noApproaches,
    // Kurs passt zu keiner Zufahrt
    heading,
    // Zu weit vor der Haltlinie oder zu weit dahinter
    distance,
    // Zu weit neben der Zufahrtsachse
    lateral,
    // Die Zufahrt liegt laut Karte auf einer anderen Ebene (Brücke, Unterführung) – zuletzt geprüft,
    // weil es die Straßenkarte befragt
    differentLevel,
};

std::string_view approachCheckKey(ApproachCheck check);

/**
 * Wie nah eine Kreuzung an der Anzeige war – für die Auswertung von Mitschnitten.
 *
 * Die Werte der Zufahrt stammen von der, die die meisten Bedingungen erfüllt; bei Gleichstand von der mit der
 * kleinsten Kursabweichung. Ohne Kurs werden die Abstände trotzdem berechnet.
 */
struct IntersectionDiagnosis
{
    std::uint32_t stationId = 0;
    std::uint32_t intersectionId = 0;
    bool hasGeometry = false;
    GeoPosition referencePoint;
    std::optional<double> referenceDistanceMeters;
    std::optional<double> signalAgeSeconds;
    std::size_t approachCount = 0;
    std::vector<int> approachLaneIds;
    std::optional<double> approachHeadingDeg;
    std::optional<double> headingDifferenceDeg;
    // Abstand zur Haltlinie in Zufahrtsrichtung (negativ = schon dahinter) und quer zur Zufahrtsachse
    std::optional<double> alongMeters;
    std::optional<double> acrossMeters;
    std::optional<double> allowedAcrossMeters;
    ApproachCheck failed = ApproachCheck::passed;
};

/**
 * Hält Kreuzungsgeometrien (MAPEM) und Signalzustände (SPATEM) und bestimmt
 * aus Position und Kurs die Zufahrt, auf der das Rad unterwegs ist.
 *
 * Es wird nur die Zufahrt bestimmt, nicht der Fahrstreifen – dafür ist GNSS am Rad
 * zu ungenau. Je Fahrtrichtung (links/geradeaus/rechts) ergibt sich ein Signal.
 *
 * Die Rolle bestimmt die Auswahl: Rad = Fahrstreifen mit Radverkehr bevorzugt, Auto = Fahrstreifen
 * für den allgemeinen Kfz-Verkehr bevorzugt (keine Rad- und reinen Busstreifen), Fußgänger = Furten.
 * Bei Furten zählt die Position am Bordstein, nicht die Zufahrt.
 *
 * Schlüssel ist (stationId, intersectionId): in der Praxis senden benachbarte
 * Anlagen dieselbe IntersectionID.
 *
 * Große Kreuzungen kommen in mehreren MAPEM (gleiche Kreuzung, verschiedene layerID); die Teile werden
 * zu einer Geometrie zusammengeführt.
 */
class TrafficLightTracker
{
public:
    explicit TrafficLightTracker(const TrafficLightParameters& parameters = {});

    void updateMap(const MapObservation& observation, TimePoint receptionTime);
    void updateSpat(const SpatObservation& observation, TimePoint receptionTime);

    void setRole(RoadUserRole role);
    RoadUserRole role() const { return role_; }

    /**
     * Auskunft aus der Straßenkarte, auf welcher Ebene ein Punkt liegt. Ohne sie bleibt eine Kreuzung
     * auf einer Brücke über dem eigenen Radweg eine Kreuzung wie jede andere – die MAPEM selbst
     * tragen keine Höhe (docs/ampeln.md).
     */
    void setRoadLevelCheck(RoadLevelCheck* check) { roadLevel_ = check; }

    /**
     * @return Ampel der Zufahrt, auf der sich das Rad befindet; nullopt ohne Fix, ohne Kurs
     *         oder wenn keine Zufahrt mit frischem Signalzustand passt
     */
    std::optional<TrafficLightReport> evaluate(const EgoState& ego, TimePoint now);

    /**
     * Kreuzungssicht: alle Zufahrten und Furten der nächstgelegenen Kreuzung mit frischem Signalzustand.
     * Braucht keinen Kurs und hängt nicht von der Rolle ab.
     *
     * @param ownLight Ergebnis von evaluate() – dessen Zufahrt bzw. Furt wird als die eigene markiert
     * @return nullopt ohne Fix oder wenn keine solche Kreuzung in Reichweite ist
     */
    std::optional<JunctionReport> evaluateJunction(const EgoState& ego, TimePoint now,
                                                   const std::optional<TrafficLightReport>& ownLight = std::nullopt) const;

    /**
     * Für jede bekannte Kreuzung, woran die Anzeige scheitert. Nur für Rad und Auto (Zufahrten), nicht für Furten.
     * Vergisst nichts – vorher evaluate() aufrufen, damit Abgelaufenes wie im Betrieb fehlt.
     */
    std::vector<IntersectionDiagnosis> diagnose(const EgoState& ego, TimePoint now) const;

    std::size_t knownIntersectionCount() const { return intersections_.size(); }

private:
    using Key = std::pair<std::uint32_t, std::uint32_t>;

    RoadLevelCheck* roadLevel_ = nullptr;

    struct ManeuverSignal
    {
        Maneuver maneuver = Maneuver::straight;
        std::vector<int> signalGroups;
        // Signalgruppen der Fußgängerfurten, die man auf diesem Weg kreuzt
        std::vector<int> pedestrianGroups;
    };

    struct Approach
    {
        // Haltlinie relativ zum Referenzpunkt
        LocalPoint stopLine;
        double headingDeg = 0.0;
        std::vector<ManeuverSignal> maneuverSignals;
        std::vector<int> laneIds;
    };

    // Fußgängerfurt in einer Gehrichtung: vom eigenen Bordstein zum gegenüberliegenden
    struct Crossing
    {
        LocalPoint start;
        LocalPoint end;
        int signalGroup = 0;
        int laneId = 0;
        int oppositeLaneId = 0;
    };

    // Element der Kreuzungssicht ohne Signalzustand: ein Zufahrts-Fahrstreifen oder eine Furt (beide Gehrichtungen)
    struct JunctionPart
    {
        JunctionElementKind kind = JunctionElementKind::motor;
        std::vector<LocalPoint> points;
        std::vector<ManeuverSignal> maneuverSignals;
        std::vector<int> laneIds;
    };

    // Lage des Rads zu einer Zufahrt und welche Bedingungen erfüllt sind
    struct ApproachFit
    {
        std::optional<double> headingDifferenceDeg;
        double alongMeters = 0.0;
        double acrossMeters = 0.0;
        double allowedAcrossMeters = 0.0;
        bool headingMatches = false;
        bool distanceMatches = false;
        bool lateralMatches = false;
    };

    struct MapLayer
    {
        IntersectionGeometry geometry;
        TimePoint lastSeen;
    };

    struct Intersection
    {
        bool hasGeometry = false;
        // Teile der Geometrie je layerID (0 = MAPEM ohne Angabe)
        std::map<int, MapLayer> layers;
        // Alle Teile zusammen; aufbewahrt, um die Zufahrten bei einem Rollenwechsel neu zu bilden
        IntersectionGeometry geometry;
        std::vector<Approach> approaches;
        std::vector<Crossing> crossings;
        std::vector<JunctionPart> junctionParts;
        std::uint32_t geometryVersion = 0;
        TimePoint mapTime;
        std::map<int, SignalGroupState> groups;
        std::optional<TimePoint> spatTime;
        // Zeitstempel der Anlage und wann er zum ersten Mal ankam
        std::optional<std::int64_t> stationTimeMs;
        TimePoint stationTimeSeen;
    };

    static IntersectionGeometry mergeLayers(const std::map<int, MapLayer>& layers);
    double signalAgeSeconds(const Intersection& intersection, TimePoint now) const;

    static std::vector<Approach> buildApproaches(const IntersectionGeometry& geometry, const std::vector<Crossing>& crossings,
                                                 RoadUserRole role);
    static std::vector<Crossing> buildCrossings(const IntersectionGeometry& geometry);
    std::vector<JunctionPart> buildJunctionParts(const IntersectionGeometry& geometry, const std::vector<Crossing>& crossings) const;
    static std::vector<int> crossedPedestrianGroups(const LocalPoint& stopLine, const EgressLane& egress,
                                                    const std::vector<Crossing>& crossings);
    std::optional<SignalReport> signalFor(const Intersection& intersection, Maneuver maneuver,
                                          const std::vector<int>& signalGroups, TimePoint now) const;
    bool pedestriansHaveGreen(const Intersection& intersection, const std::vector<int>& pedestrianGroups) const;
    ApproachFit fitApproach(const Approach& approach, const LocalPoint& egoPoint, std::optional<double> egoHeadingDeg) const;
    /**
     * Liegt dieser Punkt laut Karte auf einer anderen Ebene als der eigene Weg? Ohne Karte, ohne
     * eigenen Kurs oder ohne Zuordnung nein – im Zweifel wird angezeigt.
     *
     * @param targetHeadingDeg Richtung der Fahrbahn dort; die Karte ordnet richtungsabhängig zu
     */
    bool onDifferentLevel(const GeoPosition& target, double targetHeadingDeg, const EgoState& ego) const;

    std::optional<TrafficLightReport> evaluateApproaches(const EgoState& ego, TimePoint now) const;
    std::optional<TrafficLightReport> evaluateCrossings(const EgoState& ego, TimePoint now) const;
    bool hasFreshSignals(const Intersection& intersection, TimePoint now) const;
    Intersection* slot(const Key& key, TimePoint now);
    void expire(TimePoint now);

    TrafficLightParameters parameters_;
    RoadUserRole role_ = RoadUserRole::cyclist;
    std::map<Key, Intersection> intersections_;
    // Über alle Kreuzungen fortlaufend: Eine vergessene und neu gelernte Kreuzung bekommt nie eine alte Nummer
    std::uint32_t lastGeometryVersion_ = 0;
};

} // namespace citsbike
