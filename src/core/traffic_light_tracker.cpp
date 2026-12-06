// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "traffic_light_tracker.hpp"
#include <algorithm>
#include <cmath>

namespace citsbike
{

namespace
{

constexpr Maneuver displayOrder[] = { Maneuver::left, Maneuver::straight, Maneuver::right };

double secondsBetween(TimePoint earlier, TimePoint later)
{
    return std::chrono::duration<double>(later - earlier).count();
}

/**
 * Je höher, desto einschränkender. Gelten für eine Fahrtrichtung mehrere Signalgruppen,
 * gewinnt die einschränkendste – Grün gibt es nur, wenn alle Grün zeigen.
 */
/**
 * Schneiden sich die Strecken a1–a2 und b1–b2?
 */
bool segmentsIntersect(const LocalPoint& a1, const LocalPoint& a2, const LocalPoint& b1, const LocalPoint& b2)
{
    const auto side = [](const LocalPoint& origin, const LocalPoint& target, const LocalPoint& point) {
        return (target.east - origin.east) * (point.north - origin.north) - (target.north - origin.north) * (point.east - origin.east);
    };
    const double d1 = side(b1, b2, a1);
    const double d2 = side(b1, b2, a2);
    const double d3 = side(a1, a2, b1);
    const double d4 = side(a1, a2, b2);
    return ((d1 > 0.0 && d2 < 0.0) || (d1 < 0.0 && d2 > 0.0)) && ((d3 > 0.0 && d4 < 0.0) || (d3 < 0.0 && d4 > 0.0));
}

bool isRedPhase(SignalPhase phase)
{
    return phase == SignalPhase::red || phase == SignalPhase::redAmber || phase == SignalPhase::flashingRed;
}

bool isGreenPhase(SignalPhase phase)
{
    return phase == SignalPhase::green || phase == SignalPhase::greenPermissive;
}

// Die Furt eines Arms liegt zwischen Kreuzungsmitte und dem Beginn des Ausfahrt-Fahrstreifens – so weit zurück suchen
constexpr double egressLookBackMeters = 15.0;

int restrictiveness(SignalPhase phase)
{
    switch (phase) {
        case SignalPhase::red: return 9;
        case SignalPhase::flashingRed: return 8;
        case SignalPhase::redAmber: return 7;
        case SignalPhase::amber: return 6;
        case SignalPhase::amberPermissive: return 5;
        case SignalPhase::flashingAmber: return 4;
        case SignalPhase::dark: return 3;
        case SignalPhase::unavailable: return 2;
        case SignalPhase::greenPermissive: return 1;
        case SignalPhase::green: return 0;
    }
    return 2;
}

/**
 * Abbiegerichtung aus der Geometrie, wenn die MAPEM sie nicht nennt: Winkel zwischen Fahrtrichtung
 * auf der Zufahrt und Richtung der Ausfahrt.
 */
Maneuver maneuverFromGeometry(double travelHeadingDeg, double egressHeadingDeg)
{
    constexpr double straightToleranceDeg = 45.0;
    const double turnDeg = normalizeAngleDeg(egressHeadingDeg - travelHeadingDeg);
    if (std::abs(turnDeg) <= straightToleranceDeg) {
        return Maneuver::straight;
    }
    return turnDeg > 0.0 ? Maneuver::right : Maneuver::left;
}

const EgressLane* findEgress(const IntersectionGeometry& geometry, int laneId)
{
    const auto egress = std::find_if(geometry.egressLanes.begin(), geometry.egressLanes.end(),
        [laneId](const EgressLane& candidate) { return candidate.laneId == laneId; });
    return egress != geometry.egressLanes.end() ? &*egress : nullptr;
}

/**
 * Fahrtrichtungen einer Verbindung als Bitmaske. Ohne Angabe in der MAPEM: aus der Lage der Ausfahrt
 * abgeleitet, ohne bekannte Ausfahrt gilt Geradeausfahrt.
 */
unsigned effectiveManeuvers(const LaneConnection& connection, double travelHeadingDeg, const EgressLane* egress)
{
    if (connection.maneuvers != 0) {
        return connection.maneuvers;
    }
    const bool egressKnown = egress && egress->headingDeg;
    return maneuverBit(egressKnown ? maneuverFromGeometry(travelHeadingDeg, *egress->headingDeg) : Maneuver::straight);
}

void addUnique(std::vector<int>& values, int value)
{
    if (std::find(values.begin(), values.end(), value) == values.end()) {
        values.push_back(value);
    }
}

void shiftLane(MapLane& lane, const LocalPoint& offset)
{
    for (LocalPoint& node : lane.nodes) {
        node.east += offset.east;
        node.north += offset.north;
    }
}

constexpr long tenthsPerHour = 36000;
constexpr long minutesPerHour = 60;
constexpr long tenthsPerMinute = 600;
constexpr long millisecondsPerTenth = 100;
constexpr long maximumMinuteOfYear = 527040;
constexpr long maximumMillisecondOfMinute = 60999;
// Eine knapp abgelaufene TimeMark (Anlage schaltet gleich) zählt als 0 statt als "in einer Stunde"
constexpr long expiredToleranceTenths = 50;

} // namespace

std::optional<double> secondsUntilTimeMark(long timeMark, long minuteOfYear, long millisecondOfMinute)
{
    if (timeMark < 0 || timeMark >= tenthsPerHour) {
        return std::nullopt;
    }
    if (minuteOfYear < 0 || minuteOfYear >= maximumMinuteOfYear
        || millisecondOfMinute < 0 || millisecondOfMinute > maximumMillisecondOfMinute) {
        return std::nullopt;
    }
    const long nowTenths = (minuteOfYear % minutesPerHour) * tenthsPerMinute + millisecondOfMinute / millisecondsPerTenth;
    long remainingTenths = timeMark - nowTenths;
    if (remainingTenths < -expiredToleranceTenths) {
        // TimeMark liegt in der nächsten Stunde
        remainingTenths += tenthsPerHour;
    }
    return std::max(remainingTenths, 0L) / 10.0;
}

SignalPhase toSignalPhase(long rawValue)
{
    if (rawValue < 0 || rawValue > static_cast<long>(SignalPhase::flashingAmber)) {
        return SignalPhase::unavailable;
    }
    return static_cast<SignalPhase>(rawValue);
}

std::string_view signalPhaseKey(SignalPhase phase)
{
    switch (phase) {
        case SignalPhase::unavailable: return "unavailable";
        case SignalPhase::dark: return "dark";
        case SignalPhase::flashingRed: return "flashing-red";
        case SignalPhase::red: return "red";
        case SignalPhase::redAmber: return "red-amber";
        case SignalPhase::greenPermissive: return "green-permissive";
        case SignalPhase::green: return "green";
        case SignalPhase::amberPermissive: return "amber-permissive";
        case SignalPhase::amber: return "amber";
        case SignalPhase::flashingAmber: return "flashing-amber";
    }
    return "unavailable";
}

std::string_view junctionElementKindKey(JunctionElementKind kind)
{
    switch (kind) {
        case JunctionElementKind::motor: return "motor";
        case JunctionElementKind::cycle: return "cycle";
        case JunctionElementKind::other: return "other";
        case JunctionElementKind::crosswalk: return "crosswalk";
    }
    return "motor";
}

std::string_view maneuverKey(Maneuver maneuver)
{
    switch (maneuver) {
        case Maneuver::straight: return "straight";
        case Maneuver::left: return "left";
        case Maneuver::right: return "right";
    }
    return "straight";
}

std::string_view roadUserRoleKey(RoadUserRole role)
{
    switch (role) {
        case RoadUserRole::cyclist: return "cyclist";
        case RoadUserRole::car: return "car";
        case RoadUserRole::pedestrian: return "pedestrian";
    }
    return "cyclist";
}

std::optional<RoadUserRole> toRoadUserRole(long rawValue)
{
    if (rawValue < 0 || rawValue > static_cast<long>(RoadUserRole::pedestrian)) {
        return std::nullopt;
    }
    return static_cast<RoadUserRole>(rawValue);
}

std::optional<RoadUserRole> roadUserRoleFromKey(std::string_view key)
{
    for (const RoadUserRole role : { RoadUserRole::cyclist, RoadUserRole::car, RoadUserRole::pedestrian }) {
        if (roadUserRoleKey(role) == key) {
            return role;
        }
    }
    return std::nullopt;
}

/**
 * Die Haltlinie als WGS84-Position – sie liegt auf der Fahrbahn der Zufahrt, anders als der
 * Referenzpunkt, der oft mitten in der Kreuzung liegt
 */
GeoPosition stopLinePosition(const IntersectionGeometry& geometry, const LocalPoint& stopLine)
{
    return LocalProjection(geometry.referencePoint).unproject(stopLine);
}

std::string_view approachCheckKey(ApproachCheck check)
{
    switch (check) {
        case ApproachCheck::passed: return "passed";
        case ApproachCheck::noFix: return "no-fix";
        case ApproachCheck::noGeometry: return "no-geometry";
        case ApproachCheck::staleSignals: return "stale-signals";
        case ApproachCheck::noHeading: return "no-heading";
        case ApproachCheck::noApproaches: return "no-approaches";
        case ApproachCheck::heading: return "heading";
        case ApproachCheck::distance: return "distance";
        case ApproachCheck::lateral: return "lateral";
        case ApproachCheck::differentLevel: return "different-level";
    }
    return "passed";
}

TrafficLightTracker::TrafficLightTracker(const TrafficLightParameters& parameters) :
    parameters_(parameters)
{
}

void TrafficLightTracker::setRole(RoadUserRole role)
{
    if (role == role_) {
        return;
    }
    role_ = role;
    for (auto& [key, intersection] : intersections_) {
        if (intersection.hasGeometry) {
            intersection.approaches = buildApproaches(intersection.geometry, intersection.crossings, role_);
        }
    }
}

std::vector<TrafficLightTracker::Crossing> TrafficLightTracker::buildCrossings(const IntersectionGeometry& geometry)
{
    // Kürzer ist keine Furt, sondern ein Datenfehler (beide Enden am selben Punkt)
    constexpr double minimumLengthMeters = 2.0;

    std::vector<Crossing> crossings;
    for (const MapLane& lane : geometry.crosswalkLanes) {
        if (lane.nodes.empty()) {
            continue;
        }
        for (const LaneConnection& connection : lane.connections) {
            const auto opposite = std::find_if(geometry.crosswalkLanes.begin(), geometry.crosswalkLanes.end(),
                [&connection](const MapLane& other) { return other.laneId == connection.connectingLaneId; });
            if (opposite == geometry.crosswalkLanes.end() || opposite->nodes.empty()) {
                continue;
            }
            if (distance(lane.nodes[0], opposite->nodes[0]) < minimumLengthMeters) {
                continue;
            }
            crossings.push_back(Crossing { lane.nodes[0], opposite->nodes[0], connection.signalGroup, lane.laneId, opposite->laneId });
        }
    }
    return crossings;
}

std::vector<int> TrafficLightTracker::crossedPedestrianGroups(const LocalPoint& stopLine, const EgressLane& egress,
                                                             const std::vector<Crossing>& crossings)
{
    /*
     * Der Abbiegeweg wird durch zwei Strecken angenähert: von der Haltlinie zum Beginn der Ausfahrt und
     * ein Stück rückwärts entlang der Ausfahrt in die Kreuzung hinein. Die zweite fängt Furten, die der
     * direkte Weg an der Ecke abschneidet.
     */
    std::optional<LocalPoint> lookBack;
    if (egress.headingDeg) {
        const LocalPoint direction = headingToUnitVector(*egress.headingDeg);
        lookBack = LocalPoint { egress.start.east - direction.east * egressLookBackMeters,
                                egress.start.north - direction.north * egressLookBackMeters };
    }
    std::vector<int> groups;
    for (const Crossing& crossing : crossings) {
        const bool crossed = segmentsIntersect(stopLine, egress.start, crossing.start, crossing.end)
            || (lookBack && segmentsIntersect(*lookBack, egress.start, crossing.start, crossing.end));
        if (crossed && std::find(groups.begin(), groups.end(), crossing.signalGroup) == groups.end()) {
            groups.push_back(crossing.signalGroup);
        }
    }
    return groups;
}

std::vector<TrafficLightTracker::Approach> TrafficLightTracker::buildApproaches(const IntersectionGeometry& geometry,
                                                                                const std::vector<Crossing>& crossings,
                                                                                RoadUserRole role)
{
    // Fahrstreifen ohne Zufahrts-ID bilden jeweils eine eigene Zufahrt (negativer Schlüssel)
    std::map<int, std::vector<const MapLane*>> lanesByApproach;
    for (const MapLane& lane : geometry.ingressLanes) {
        if (lane.nodes.size() < 2 || lane.connections.empty()) {
            continue;
        }
        // Auf einem Radfahrstreifen fährt kein Auto
        if (role == RoadUserRole::car && lane.isBikeLane) {
            continue;
        }
        const int key = lane.approachId ? *lane.approachId : -1 - lane.laneId;
        lanesByApproach[key].push_back(&lane);
    }

    /*
     * Manche Anlagen fassen unter einer Zufahrts-ID Fahrstreifen zusammen, die aus deutlich verschiedenen
     * Richtungen kommen und eigene Signale haben. Das sind für die Zuordnung getrennte Zufahrten.
     */
    constexpr double sameApproachToleranceDeg = 25.0;
    const auto travelHeading = [](const MapLane* lane) { return bearingDeg(lane->nodes[1], lane->nodes[0]); };
    std::vector<std::vector<const MapLane*>> laneGroups;
    for (const auto& [key, lanes] : lanesByApproach) {
        const std::size_t firstGroupOfApproach = laneGroups.size();
        for (const MapLane* lane : lanes) {
            const auto matching = std::find_if(laneGroups.begin() + static_cast<std::ptrdiff_t>(firstGroupOfApproach), laneGroups.end(),
                [&](const std::vector<const MapLane*>& group) {
                    return std::abs(normalizeAngleDeg(travelHeading(lane) - travelHeading(group.front()))) <= sameApproachToleranceDeg;
                });
            if (matching != laneGroups.end()) {
                matching->push_back(lane);
            } else {
                laneGroups.push_back({ lane });
            }
        }
    }

    std::vector<Approach> approaches;
    for (auto& lanes : laneGroups) {
        // Fahrstreifen, die für die Rolle ausdrücklich freigegeben sind, haben Vorrang
        // (Rad: keine reine Busspur; Auto: keine Bus- oder Radspur). Fehlt die Angabe überall, zählen alle.
        const auto isPreferred = [role](const MapLane* lane) {
            return role == RoadUserRole::car ? lane->motorAllowed : lane->cyclistAllowed;
        };
        if (std::any_of(lanes.begin(), lanes.end(), isPreferred)) {
            std::erase_if(lanes, [&isPreferred](const MapLane* lane) { return !isPreferred(lane); });
        }

        Approach approach;
        LocalPoint headingSum;
        std::map<Maneuver, std::vector<int>> groupsByManeuver;
        std::map<Maneuver, std::vector<int>> pedestrianGroupsByManeuver;
        for (const MapLane* lane : lanes) {
            approach.stopLine.east += lane->nodes[0].east / static_cast<double>(lanes.size());
            approach.stopLine.north += lane->nodes[0].north / static_cast<double>(lanes.size());
            // Knoten laufen von der Haltlinie weg – gefahren wird in Gegenrichtung
            const LocalPoint direction = headingToUnitVector(bearingDeg(lane->nodes[1], lane->nodes[0]));
            headingSum.east += direction.east;
            headingSum.north += direction.north;

            const double travelHeadingDeg = bearingDeg(lane->nodes[1], lane->nodes[0]);
            approach.laneIds.push_back(lane->laneId);
            for (const LaneConnection& connection : lane->connections) {
                const EgressLane* egress = findEgress(geometry, connection.connectingLaneId);
                const unsigned maneuvers = effectiveManeuvers(connection, travelHeadingDeg, egress);
                const std::vector<int> crossedGroups = egress
                    ? crossedPedestrianGroups(lane->nodes[0], *egress, crossings) : std::vector<int> {};
                for (const Maneuver maneuver : displayOrder) {
                    if ((maneuvers & maneuverBit(maneuver)) == 0) {
                        continue;
                    }
                    auto& groups = groupsByManeuver[maneuver];
                    if (std::find(groups.begin(), groups.end(), connection.signalGroup) == groups.end()) {
                        groups.push_back(connection.signalGroup);
                    }
                    auto& pedestrianGroups = pedestrianGroupsByManeuver[maneuver];
                    for (const int group : crossedGroups) {
                        if (std::find(pedestrianGroups.begin(), pedestrianGroups.end(), group) == pedestrianGroups.end()) {
                            pedestrianGroups.push_back(group);
                        }
                    }
                }
            }
        }
        approach.headingDeg = bearingDeg(LocalPoint {}, headingSum);
        for (const Maneuver maneuver : displayOrder) {
            if (!groupsByManeuver[maneuver].empty()) {
                approach.maneuverSignals.push_back(
                    ManeuverSignal { maneuver, groupsByManeuver[maneuver], pedestrianGroupsByManeuver[maneuver] });
            }
        }
        if (!approach.maneuverSignals.empty()) {
            approaches.push_back(std::move(approach));
        }
    }
    return approaches;
}

std::vector<TrafficLightTracker::JunctionPart> TrafficLightTracker::buildJunctionParts(const IntersectionGeometry& geometry,
                                                                                       const std::vector<Crossing>& crossings) const
{
    // Macht die MAPEM nirgends eine Angabe zur Nutzung, sind alle Fahrstreifen allgemeiner Verkehr – sonst wäre alles "Sonstiges"
    const bool usageKnown = std::any_of(geometry.ingressLanes.begin(), geometry.ingressLanes.end(),
        [](const MapLane& lane) { return lane.motorAllowed || lane.cyclistAllowed || lane.isBikeLane; });

    std::vector<JunctionPart> parts;
    for (const MapLane& lane : geometry.ingressLanes) {
        if (parts.size() >= parameters_.maxJunctionElements) {
            break;
        }
        if (lane.nodes.size() < 2 || lane.connections.empty()) {
            continue;
        }
        JunctionPart part;
        if (lane.isBikeLane || (lane.cyclistAllowed && !lane.motorAllowed)) {
            part.kind = JunctionElementKind::cycle;
        } else if (lane.motorAllowed || !usageKnown) {
            part.kind = JunctionElementKind::motor;
        } else {
            part.kind = JunctionElementKind::other;
        }
        part.points.assign(lane.nodes.begin(),
                           lane.nodes.begin() + static_cast<std::ptrdiff_t>(std::min(lane.nodes.size(), parameters_.maxJunctionPoints)));
        part.laneIds = { lane.laneId };

        const double travelHeadingDeg = bearingDeg(lane.nodes[1], lane.nodes[0]);
        std::map<Maneuver, std::vector<int>> groupsByManeuver;
        for (const LaneConnection& connection : lane.connections) {
            const unsigned maneuvers = effectiveManeuvers(connection, travelHeadingDeg, findEgress(geometry, connection.connectingLaneId));
            for (const Maneuver maneuver : displayOrder) {
                if ((maneuvers & maneuverBit(maneuver)) != 0) {
                    addUnique(groupsByManeuver[maneuver], connection.signalGroup);
                }
            }
        }
        for (const Maneuver maneuver : displayOrder) {
            if (!groupsByManeuver[maneuver].empty()) {
                part.maneuverSignals.push_back(ManeuverSignal { maneuver, groupsByManeuver[maneuver], {} });
            }
        }
        if (!part.maneuverSignals.empty()) {
            parts.push_back(std::move(part));
        }
    }

    // Eine Furt steht je Gehrichtung einmal in der Liste: zu einem Element zusammenfassen
    const std::size_t firstCrosswalk = parts.size();
    for (const Crossing& crossing : crossings) {
        const auto known = std::find_if(parts.begin() + static_cast<std::ptrdiff_t>(firstCrosswalk), parts.end(),
            [&crossing](const JunctionPart& part) {
                return std::find(part.laneIds.begin(), part.laneIds.end(), crossing.laneId) != part.laneIds.end()
                    && std::find(part.laneIds.begin(), part.laneIds.end(), crossing.oppositeLaneId) != part.laneIds.end();
            });
        if (known != parts.end()) {
            addUnique(known->maneuverSignals.front().signalGroups, crossing.signalGroup);
            continue;
        }
        if (parts.size() >= parameters_.maxJunctionElements) {
            break;
        }
        JunctionPart part;
        part.kind = JunctionElementKind::crosswalk;
        part.points = { crossing.start, crossing.end };
        part.laneIds = { crossing.laneId, crossing.oppositeLaneId };
        part.maneuverSignals = { ManeuverSignal { Maneuver::straight, { crossing.signalGroup }, {} } };
        parts.push_back(std::move(part));
    }
    return parts;
}

TrafficLightTracker::Intersection* TrafficLightTracker::slot(const Key& key, TimePoint now)
{
    if (const auto found = intersections_.find(key); found != intersections_.end()) {
        return &found->second;
    }
    if (intersections_.size() >= parameters_.maxIntersections) {
        expire(now);
    }
    if (intersections_.size() >= parameters_.maxIntersections) {
        // Voll: den am längsten nicht aktualisierten Eintrag verdrängen
        const auto lastActivity = [](const Intersection& intersection) {
            return intersection.spatTime ? std::max(*intersection.spatTime, intersection.mapTime) : intersection.mapTime;
        };
        const auto oldest = std::min_element(intersections_.begin(), intersections_.end(),
            [&lastActivity](const auto& a, const auto& b) { return lastActivity(a.second) < lastActivity(b.second); });
        intersections_.erase(oldest);
    }
    return &intersections_[key];
}

IntersectionGeometry TrafficLightTracker::mergeLayers(const std::map<int, MapLayer>& layers)
{
    IntersectionGeometry merged;
    bool first = true;
    for (const auto& [layerId, layer] : layers) {
        if (first) {
            merged = layer.geometry;
            first = false;
            continue;
        }
        // Knoten sind relativ zum Referenzpunkt ihres Teils – auf den des ersten Teils umrechnen
        const LocalPoint offset = LocalProjection(merged.referencePoint).project(layer.geometry.referencePoint);
        const auto append = [&offset](std::vector<MapLane>& target, const std::vector<MapLane>& source) {
            for (MapLane lane : source) {
                const bool known = std::any_of(target.begin(), target.end(),
                    [&lane](const MapLane& other) { return other.laneId == lane.laneId; });
                if (!known) {
                    shiftLane(lane, offset);
                    target.push_back(std::move(lane));
                }
            }
        };
        append(merged.ingressLanes, layer.geometry.ingressLanes);
        append(merged.crosswalkLanes, layer.geometry.crosswalkLanes);
        // Ausfahrten stehen oft in mehreren Teilen
        for (EgressLane egress : layer.geometry.egressLanes) {
            const bool known = std::any_of(merged.egressLanes.begin(), merged.egressLanes.end(),
                [&egress](const EgressLane& other) { return other.laneId == egress.laneId; });
            if (!known) {
                egress.start.east += offset.east;
                egress.start.north += offset.north;
                merged.egressLanes.push_back(egress);
            }
        }
    }
    return merged;
}

void TrafficLightTracker::updateMap(const MapObservation& observation, TimePoint receptionTime)
{
    for (const IntersectionGeometry& geometry : observation.intersections) {
        Intersection* intersection = slot(Key { observation.stationId, geometry.intersectionId }, receptionTime);
        intersection->mapTime = receptionTime;

        auto& layers = intersection->layers;
        const std::size_t layersBefore = layers.size();
        std::erase_if(layers, [this, receptionTime, &geometry](const auto& entry) {
            return entry.first != geometry.layerId
                && secondsBetween(entry.second.lastSeen, receptionTime) > parameters_.maxLayerAgeSeconds;
        });
        bool changed = layers.size() != layersBefore;

        const auto known = layers.find(geometry.layerId);
        if (known != layers.end()) {
            known->second.lastSeen = receptionTime;
            // MAPEM kommt etwa jede Sekunde unverändert – nur bei neuer Revision neu aufbauen
            if (known->second.geometry.revision != geometry.revision) {
                known->second.geometry = geometry;
                changed = true;
            }
        } else if (layers.size() < parameters_.maxLayersPerIntersection) {
            layers[geometry.layerId] = MapLayer { geometry, receptionTime };
            changed = true;
        }
        if (!changed) {
            continue;
        }
        intersection->hasGeometry = true;
        intersection->geometry = mergeLayers(layers);
        intersection->crossings = buildCrossings(intersection->geometry);
        intersection->approaches = buildApproaches(intersection->geometry, intersection->crossings, role_);
        intersection->junctionParts = buildJunctionParts(intersection->geometry, intersection->crossings);
        intersection->geometryVersion = ++lastGeometryVersion_;
    }
}

void TrafficLightTracker::updateSpat(const SpatObservation& observation, TimePoint receptionTime)
{
    for (const IntersectionSignalState& state : observation.intersections) {
        Intersection* intersection = slot(Key { observation.stationId, state.intersectionId }, receptionTime);
        if (!intersection->hasGeometry) {
            // Noch keine MAPEM: Eintrag altert über mapTime
            intersection->mapTime = receptionTime;
        }
        intersection->groups.clear();
        for (const SignalGroupState& group : state.groups) {
            intersection->groups[group.signalGroup] = group;
        }
        intersection->spatTime = receptionTime;
        if (state.stationTimeMs != intersection->stationTimeMs) {
            intersection->stationTimeMs = state.stationTimeMs;
            intersection->stationTimeSeen = receptionTime;
        }
    }
}

double TrafficLightTracker::signalAgeSeconds(const Intersection& intersection, TimePoint now) const
{
    /*
     * Restzeiten beziehen sich auf den Zeitstempel der Anlage. Manche Anlagen senden zehnmal pro Sekunde,
     * stellen ihn aber nur einmal pro Sekunde weiter: Dann zählt, wann der Zeitstempel zum ersten Mal ankam.
     */
    if (intersection.stationTimeMs) {
        const double sinceStationTime = secondsBetween(intersection.stationTimeSeen, now);
        if (sinceStationTime <= parameters_.maxStationClockStallSeconds) {
            return sinceStationTime;
        }
    }
    return secondsBetween(*intersection.spatTime, now);
}

void TrafficLightTracker::expire(TimePoint now)
{
    std::erase_if(intersections_, [this, now](const auto& entry) {
        return secondsBetween(entry.second.mapTime, now) > parameters_.maxMapAgeSeconds;
    });
}

bool TrafficLightTracker::pedestriansHaveGreen(const Intersection& intersection, const std::vector<int>& pedestrianGroups) const
{
    return std::any_of(pedestrianGroups.begin(), pedestrianGroups.end(), [&intersection](int signalGroup) {
        const auto found = intersection.groups.find(signalGroup);
        // Unbekannt oder dunkel (z.B. Anforderungsampel) zählt nicht als Grün
        return found != intersection.groups.end() && isGreenPhase(found->second.phase);
    });
}

bool TrafficLightTracker::hasFreshSignals(const Intersection& intersection, TimePoint now) const
{
    return intersection.hasGeometry && intersection.spatTime
        && secondsBetween(*intersection.spatTime, now) <= parameters_.maxSpatAgeSeconds;
}

std::optional<SignalReport> TrafficLightTracker::signalFor(const Intersection& intersection, Maneuver maneuver,
                                                           const std::vector<int>& signalGroups, TimePoint now) const
{
    if (signalGroups.empty() || !intersection.spatTime) {
        return std::nullopt;
    }
    // Die einschränkendste Signalgruppe bestimmt Zustand und Restzeit.
    // Eine in der SPATEM fehlende Gruppe zählt als "unbekannt".
    const SignalGroupState* decisive = nullptr;
    std::optional<SignalPhase> phase;
    for (const int signalGroup : signalGroups) {
        const auto found = intersection.groups.find(signalGroup);
        const SignalGroupState* group = found != intersection.groups.end() ? &found->second : nullptr;
        const SignalPhase groupPhase = group ? group->phase : SignalPhase::unavailable;
        if (!phase || restrictiveness(groupPhase) > restrictiveness(*phase)) {
            phase = groupPhase;
            decisive = group;
        }
    }
    SignalReport signalReport;
    signalReport.maneuver = maneuver;
    signalReport.phase = phase.value_or(SignalPhase::unavailable);
    if (decisive && decisive->remaining) {
        // Seit dem Empfang ist Zeit vergangen
        const double spatAgeSeconds = signalAgeSeconds(intersection, now);
        signalReport.remaining = RemainingTime {
            std::max(decisive->remaining->seconds - spatAgeSeconds, 0.0), decisive->remaining->isMinimum };
    }
    return signalReport;
}

std::optional<TrafficLightReport> TrafficLightTracker::evaluate(const EgoState& ego, TimePoint now)
{
    expire(now);
    if (!ego.hasFix) {
        return std::nullopt;
    }
    return role_ == RoadUserRole::pedestrian ? evaluateCrossings(ego, now) : evaluateApproaches(ego, now);
}

TrafficLightTracker::ApproachFit TrafficLightTracker::fitApproach(const Approach& approach, const LocalPoint& egoPoint,
                                                                 std::optional<double> egoHeadingDeg) const
{
    ApproachFit fit;
    if (egoHeadingDeg) {
        fit.headingDifferenceDeg = std::abs(normalizeAngleDeg(*egoHeadingDeg - approach.headingDeg));
        fit.headingMatches = *fit.headingDifferenceDeg <= parameters_.headingToleranceDeg;
    }
    const LocalPoint direction = headingToUnitVector(approach.headingDeg);
    const LocalPoint toStopLine { approach.stopLine.east - egoPoint.east, approach.stopLine.north - egoPoint.north };
    fit.alongMeters = toStopLine.east * direction.east + toStopLine.north * direction.north;
    fit.acrossMeters = toStopLine.east * direction.north - toStopLine.north * direction.east;
    fit.distanceMatches = fit.alongMeters >= -parameters_.passedToleranceMeters && fit.alongMeters <= parameters_.maxDistanceMeters;
    fit.allowedAcrossMeters = parameters_.lateralBaseMeters + parameters_.lateralPerMeter * std::max(fit.alongMeters, 0.0);
    fit.lateralMatches = std::abs(fit.acrossMeters) <= fit.allowedAcrossMeters;
    return fit;
}

std::vector<IntersectionDiagnosis> TrafficLightTracker::diagnose(const EgoState& ego, TimePoint now) const
{
    std::vector<IntersectionDiagnosis> diagnoses;
    for (const auto& [key, intersection] : intersections_) {
        IntersectionDiagnosis diagnosis;
        diagnosis.stationId = key.first;
        diagnosis.intersectionId = key.second;
        diagnosis.hasGeometry = intersection.hasGeometry;
        diagnosis.approachCount = intersection.approaches.size();
        if (intersection.spatTime) {
            diagnosis.signalAgeSeconds = secondsBetween(*intersection.spatTime, now);
        }

        if (!ego.hasFix) {
            diagnosis.failed = ApproachCheck::noFix;
        } else if (!intersection.hasGeometry) {
            diagnosis.failed = ApproachCheck::noGeometry;
        } else if (!hasFreshSignals(intersection, now)) {
            diagnosis.failed = ApproachCheck::staleSignals;
        } else if (!ego.headingDeg) {
            diagnosis.failed = ApproachCheck::noHeading;
        } else if (intersection.approaches.empty()) {
            diagnosis.failed = ApproachCheck::noApproaches;
        }

        if (intersection.hasGeometry) {
            diagnosis.referencePoint = intersection.geometry.referencePoint;
        }
        if (ego.hasFix && intersection.hasGeometry) {
            const LocalPoint egoPoint = LocalProjection(intersection.geometry.referencePoint).project(ego.position);
            diagnosis.referenceDistanceMeters = distance(LocalPoint {}, egoPoint);

            // Auch wenn schon vorher etwas fehlt: die Zufahrt zeigt, wie nah es war
            const Approach* bestApproach = nullptr;
            std::optional<ApproachFit> bestFit;
            int bestStage = -1;
            for (const Approach& approach : intersection.approaches) {
                const ApproachFit fit = fitApproach(approach, egoPoint, ego.headingDeg);
                // Ohne Kurs zählen nur die Abstände
                const bool headingMatches = fit.headingMatches || !ego.headingDeg;
                const int stage = !headingMatches ? 0
                    : !fit.distanceMatches ? 1
                    : !fit.lateralMatches ? 2
                    : onDifferentLevel(stopLinePosition(intersection.geometry, approach.stopLine),
                                       approach.headingDeg, ego) ? 3
                    : 4;
                const double tieBreak = fit.headingDifferenceDeg.value_or(std::abs(fit.alongMeters));
                const double bestTieBreak = bestFit ? bestFit->headingDifferenceDeg.value_or(std::abs(bestFit->alongMeters)) : 0.0;
                if (stage > bestStage || (stage == bestStage && tieBreak < bestTieBreak)) {
                    bestStage = stage;
                    bestFit = fit;
                    bestApproach = &approach;
                }
            }
            if (bestApproach) {
                diagnosis.approachLaneIds = bestApproach->laneIds;
                diagnosis.approachHeadingDeg = bestApproach->headingDeg;
                diagnosis.headingDifferenceDeg = bestFit->headingDifferenceDeg;
                diagnosis.alongMeters = bestFit->alongMeters;
                diagnosis.acrossMeters = bestFit->acrossMeters;
                diagnosis.allowedAcrossMeters = bestFit->allowedAcrossMeters;
                if (diagnosis.failed == ApproachCheck::passed) {
                    constexpr ApproachCheck byStage[] = { ApproachCheck::heading, ApproachCheck::distance,
                                                          ApproachCheck::lateral, ApproachCheck::differentLevel,
                                                          ApproachCheck::passed };
                    diagnosis.failed = byStage[bestStage];
                }
            }
        }
        diagnoses.push_back(std::move(diagnosis));
    }
    return diagnoses;
}

bool TrafficLightTracker::onDifferentLevel(const GeoPosition& target, double targetHeadingDeg,
                                           const EgoState& ego) const
{
    if (!roadLevel_ || !ego.headingDeg) {
        return false;
    }
    const std::optional<int> ownLevel = roadLevel_->levelAt(ego.position, *ego.headingDeg);
    if (!ownLevel) {
        return false;
    }
    /*
     * Zuerst die Ampeln der Karte: Sie stehen genau an der Kreuzung, während deren Referenzpunkt
     * zwischen den Fahrbahnen liegen kann und die Rampen einer Brücke ebenerdig beginnen. Führt die
     * Karte keine Ampeln (ältere Karte), bleibt die Zuordnung des Punktes zu einem Weg.
     */
    if (const std::optional<int> signalLevel = roadLevel_->signalLevelNear(target, parameters_.signalSearchMeters)) {
        return *signalLevel != *ownLevel;
    }
    const std::optional<int> targetLevel = roadLevel_->levelAt(target, targetHeadingDeg);
    // Kennt die Karte einen der beiden Punkte nicht, wird angezeigt
    return targetLevel && *targetLevel != *ownLevel;
}


std::optional<TrafficLightReport> TrafficLightTracker::evaluateApproaches(const EgoState& ego, TimePoint now) const
{
    if (!ego.headingDeg) {
        return std::nullopt;
    }

    std::optional<TrafficLightReport> best;
    double bestHeadingDifference = 0.0;
    for (const auto& [key, intersection] : intersections_) {
        if (!hasFreshSignals(intersection, now)) {
            continue;
        }
        const LocalProjection projection(intersection.geometry.referencePoint);
        const LocalPoint egoPoint = projection.project(ego.position);

        for (const Approach& approach : intersection.approaches) {
            const ApproachFit fit = fitApproach(approach, egoPoint, ego.headingDeg);
            if (!fit.headingMatches || !fit.distanceMatches || !fit.lateralMatches) {
                continue;
            }
            // Zuletzt, weil es die Straßenkarte befragt: eine Kreuzung auf der Brücke über uns ist nicht unsere
            if (onDifferentLevel(stopLinePosition(intersection.geometry, approach.stopLine), approach.headingDeg, ego)) {
                continue;
            }
            const double headingDifference = *fit.headingDifferenceDeg;
            const double distanceToStopLine = std::max(fit.alongMeters, 0.0);
            if (best) {
                // Zwei Zufahrten derselben Kreuzung laufen spitz zusammen: es gilt die, deren Richtung besser zum Kurs passt
                // (die Fahrstreifen liegen nebeneinander, die Position trennt sie nicht).
                // Sonst (hintereinander liegende Kreuzungen) die nähere Haltlinie.
                const bool sameIntersection = best->stationId == key.first && best->intersectionId == key.second;
                const bool better = sameIntersection ? headingDifference < bestHeadingDifference
                                                     : distanceToStopLine < best->distanceMeters;
                if (!better) {
                    continue;
                }
            }
            bestHeadingDifference = headingDifference;

            TrafficLightReport report;
            report.stationId = key.first;
            report.intersectionId = key.second;
            report.distanceMeters = distanceToStopLine;
            report.laneIds = approach.laneIds;
            for (const ManeuverSignal& maneuverSignal : approach.maneuverSignals) {
                if (auto signalReport = signalFor(intersection, maneuverSignal.maneuver, maneuverSignal.signalGroups, now)) {
                    // Bei eigenem Rot fährt man nicht – der Hinweis wäre nur Unruhe
                    signalReport->pedestriansCrossing = !isRedPhase(signalReport->phase)
                        && pedestriansHaveGreen(intersection, maneuverSignal.pedestrianGroups);
                    report.signalReports.push_back(*signalReport);
                }
            }
            best = std::move(report);
        }
    }
    return best;
}

std::optional<TrafficLightReport> TrafficLightTracker::evaluateCrossings(const EgoState& ego, TimePoint now) const
{
    const bool walking = ego.headingDeg && ego.speedMps >= parameters_.pedestrianMinSpeedMps;

    std::optional<TrafficLightReport> best;
    double bestScore = 0.0;
    for (const auto& [key, intersection] : intersections_) {
        if (!hasFreshSignals(intersection, now)) {
            continue;
        }
        const LocalProjection projection(intersection.geometry.referencePoint);
        const LocalPoint egoPoint = projection.project(ego.position);

        for (const Crossing& crossing : intersection.crossings) {
            const double length = distance(crossing.start, crossing.end);
            const double crossingBearing = bearingDeg(crossing.start, crossing.end);
            const LocalPoint direction = headingToUnitVector(crossingBearing);
            const LocalPoint fromStart { egoPoint.east - crossing.start.east, egoPoint.north - crossing.start.north };
            // along: Weg ab dem eigenen Bordstein in Gehrichtung (negativ = noch davor)
            const double along = fromStart.east * direction.east + fromStart.north * direction.north;
            const double across = fromStart.east * direction.north - fromStart.north * direction.east;
            if (std::abs(across) > parameters_.crosswalkLateralMeters
                || along < -parameters_.crosswalkApproachMeters || along > length + parameters_.passedToleranceMeters) {
                continue;
            }
            if (walking) {
                // Wer geht, will in Gehrichtung hinüber – das Signal der Gegenrichtung gilt nicht
                if (std::abs(normalizeAngleDeg(*ego.headingDeg - crossingBearing)) > 90.0) {
                    continue;
                }
            } else if (along > length / 2.0) {
                // Wer steht, wartet am näheren Bordstein
                continue;
            }

            const double distanceToCurb = std::max(-along, 0.0);
            const double score = std::hypot(distanceToCurb, across);
            if (best && bestScore <= score) {
                continue;
            }
            const auto signalReport = signalFor(intersection, Maneuver::straight, { crossing.signalGroup }, now);
            if (!signalReport) {
                continue;
            }
            TrafficLightReport report;
            report.stationId = key.first;
            report.intersectionId = key.second;
            report.distanceMeters = distanceToCurb;
            report.crosswalk = true;
            report.laneIds = { crossing.laneId, crossing.oppositeLaneId };
            report.signalReports.push_back(*signalReport);
            best = std::move(report);
            bestScore = score;
        }
    }
    return best;
}

std::optional<JunctionReport> TrafficLightTracker::evaluateJunction(const EgoState& ego, TimePoint now,
                                                                    const std::optional<TrafficLightReport>& ownLight) const
{
    if (!ego.hasFix) {
        return std::nullopt;
    }

    const Key* nearestKey = nullptr;
    const Intersection* nearest = nullptr;
    double nearestDistance = parameters_.maxJunctionDistanceMeters;
    for (const auto& [key, intersection] : intersections_) {
        if (!hasFreshSignals(intersection, now) || intersection.junctionParts.empty()) {
            continue;
        }
        const LocalPoint egoPoint = LocalProjection(intersection.geometry.referencePoint).project(ego.position);
        const double distanceToReference = distance(LocalPoint {}, egoPoint);
        if (distanceToReference <= nearestDistance) {
            nearestKey = &key;
            nearest = &intersection;
            nearestDistance = distanceToReference;
        }
    }
    if (!nearest) {
        return std::nullopt;
    }
    /*
     * Eine Kreuzung auf der Brücke über uns ist nicht unsere. Geprüft wird der Referenzpunkt, nicht
     * eine Haltlinie: Die Rampen einer Brücke beginnen ebenerdig, das Kreuzungszentrum liegt oben.
     * Die Richtung der nächstgelegenen Zufahrt dient nur der Zuordnung zur Fahrbahn.
     */
    if (roadLevel_ && ego.headingDeg && !nearest->approaches.empty()) {
        const LocalPoint egoPoint = LocalProjection(nearest->geometry.referencePoint).project(ego.position);
        const Approach* closest = &nearest->approaches.front();
        for (const Approach& approach : nearest->approaches) {
            if (distance(approach.stopLine, egoPoint) < distance(closest->stopLine, egoPoint)) {
                closest = &approach;
            }
        }
        if (onDifferentLevel(nearest->geometry.referencePoint, closest->headingDeg, ego)
            || onDifferentLevel(stopLinePosition(nearest->geometry, closest->stopLine), closest->headingDeg, ego)) {
            return std::nullopt;
        }
    }

    JunctionReport report;
    report.stationId = nearestKey->first;
    report.intersectionId = nearestKey->second;
    report.geometryVersion = nearest->geometryVersion;
    report.referencePoint = nearest->geometry.referencePoint;
    report.distanceMeters = nearestDistance;

    const bool ownLightHere = ownLight && ownLight->stationId == nearestKey->first && ownLight->intersectionId == nearestKey->second;
    for (const JunctionPart& part : nearest->junctionParts) {
        JunctionElement element;
        element.kind = part.kind;
        element.points = part.points;
        for (const ManeuverSignal& maneuverSignal : part.maneuverSignals) {
            const auto signalReport = signalFor(*nearest, maneuverSignal.maneuver, maneuverSignal.signalGroups, now);
            element.signalStates.push_back(
                JunctionSignal { maneuverSignal.maneuver, signalReport ? signalReport->phase : SignalPhase::unavailable });
        }
        // Eine Furt ist nur als Fußgänger die eigene, eine Zufahrt nur als Fahrender
        element.own = ownLightHere && ownLight->crosswalk == (part.kind == JunctionElementKind::crosswalk)
            && std::any_of(part.laneIds.begin(), part.laneIds.end(), [&ownLight](int laneId) {
                   return std::find(ownLight->laneIds.begin(), ownLight->laneIds.end(), laneId) != ownLight->laneIds.end();
               });
        report.elements.push_back(std::move(element));
    }
    return report;
}

} // namespace citsbike
