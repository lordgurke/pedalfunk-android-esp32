// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "junction_advisor.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace citsbike
{

namespace
{

// Nur Straßen (Klassen 0–2): Rad- und Feldwege sind keine Einmündung im Sinne der Warnung
constexpr int maximumRoadKind = 2;
// Für die Ebenen-Prüfung zählt beim Rad jeder Weg der Karte
constexpr int maximumPathKind = 3;
// Fahrt gegen eine Einbahnstraße ist unwahrscheinlich – die Gegenfahrbahn daneben gewinnt (getrennte Fahrbahnen)
constexpr double wrongWayPenaltyMeters = 15.0;
constexpr double anglePenaltyMetersPerDegree = 0.3;
// Abtastung beim Vergleich zweier Wege
constexpr double sampleStepMeters = 2.0;

/**
 * @param forward Fahrt in Richtung aufsteigender Punktindizes
 */
bool runsAgainstOneway(unsigned flags, bool forward)
{
    return (flags & (forward ? roadOnewayReverse : roadOnewayForward)) != 0;
}

double length(const MapPoint& a, const MapPoint& b)
{
    return std::hypot(b.x - a.x, b.y - a.y);
}

/**
 * Peilung im Uhrzeigersinn ab Nord; Karten-y wächst nach Süden
 */
double mapBearingDeg(const MapPoint& from, const MapPoint& to)
{
    const double bearing = std::atan2(to.x - from.x, -(to.y - from.y)) * 180.0 / std::numbers::pi;
    return bearing < 0.0 ? bearing + 360.0 : bearing;
}

double angleBetweenDeg(double a, double b)
{
    return std::abs(normalizeAngleDeg(a - b));
}

struct Projection
{
    double distance = std::numeric_limits<double>::infinity();
    // Weglänge vom Anfang des Linienzugs bis zum Fußpunkt
    double along = 0.0;
};

/**
 * Nächster Punkt eines Linienzugs zu `point`
 */
Projection projectOnto(const std::vector<MapPoint>& polyline, const MapPoint& point)
{
    Projection best;
    double travelled = 0.0;
    for (std::size_t iFor1 = 0; iFor1 + 1 < polyline.size(); ++iFor1) {
        const MapPoint& a = polyline[iFor1];
        const MapPoint& b = polyline[iFor1 + 1];
        const double segmentLength = length(a, b);
        double t = 0.0;
        if (segmentLength > 0.0) {
            t = std::clamp(((point.x - a.x) * (b.x - a.x) + (point.y - a.y) * (b.y - a.y)) / (segmentLength * segmentLength), 0.0, 1.0);
        }
        const MapPoint foot { a.x + t * (b.x - a.x), a.y + t * (b.y - a.y) };
        const double distance = length(foot, point);
        if (distance < best.distance) {
            best.distance = distance;
            best.along = travelled + t * segmentLength;
        }
        travelled += segmentLength;
    }
    return best;
}

/**
 * Kreuzen sich die Strecken a1–a2 und b1–b2 im Inneren? (Berühren an den Enden zählt nicht: das ist eine Einmündung)
 */
bool segmentsCross(const MapPoint& a1, const MapPoint& a2, const MapPoint& b1, const MapPoint& b2)
{
    const auto side = [](const MapPoint& origin, const MapPoint& target, const MapPoint& point) {
        return (target.x - origin.x) * (point.y - origin.y) - (target.y - origin.y) * (point.x - origin.x);
    };
    const double d1 = side(b1, b2, a1);
    const double d2 = side(b1, b2, a2);
    const double d3 = side(a1, a2, b1);
    const double d4 = side(a1, a2, b2);
    return ((d1 > 0.0 && d2 < 0.0) || (d1 < 0.0 && d2 > 0.0)) && ((d3 > 0.0 && d4 < 0.0) || (d3 < 0.0 && d4 > 0.0));
}

double pointToSegment(const MapPoint& point, const MapPoint& a, const MapPoint& b)
{
    const double segmentLength = length(a, b);
    if (segmentLength <= 0.0) {
        return length(a, point);
    }
    const double t = std::clamp(((point.x - a.x) * (b.x - a.x) + (point.y - a.y) * (b.y - a.y)) / (segmentLength * segmentLength), 0.0, 1.0);
    return length(MapPoint { a.x + t * (b.x - a.x), a.y + t * (b.y - a.y) }, point);
}

/**
 * Kleinster Abstand zweier Strecken (0, wenn sie sich kreuzen)
 */
double segmentDistance(const MapPoint& a1, const MapPoint& a2, const MapPoint& b1, const MapPoint& b2)
{
    if (segmentsCross(a1, a2, b1, b2)) {
        return 0.0;
    }
    return std::min({ pointToSegment(a1, b1, b2), pointToSegment(a2, b1, b2), pointToSegment(b1, a1, a2), pointToSegment(b2, a1, a2) });
}

double polylineLength(const std::vector<MapPoint>& polyline)
{
    double total = 0.0;
    for (std::size_t iFor1 = 0; iFor1 + 1 < polyline.size(); ++iFor1) {
        total += length(polyline[iFor1], polyline[iFor1 + 1]);
    }
    return total;
}

/**
 * Punkte in festem Abstand entlang eines Linienzugs, jeweils mit der Weglänge ab Anfang
 */
std::vector<std::pair<MapPoint, double>> sample(const std::vector<MapPoint>& polyline, double step)
{
    std::vector<std::pair<MapPoint, double>> samples;
    double travelled = 0.0;
    double next = 0.0;
    for (std::size_t iFor1 = 0; iFor1 + 1 < polyline.size(); ++iFor1) {
        const MapPoint& a = polyline[iFor1];
        const MapPoint& b = polyline[iFor1 + 1];
        const double segmentLength = length(a, b);
        while (segmentLength > 0.0 && next <= travelled + segmentLength) {
            const double t = (next - travelled) / segmentLength;
            samples.emplace_back(MapPoint { a.x + t * (b.x - a.x), a.y + t * (b.y - a.y) }, next);
            next += step;
        }
        travelled += segmentLength;
    }
    if (!polyline.empty()) {
        samples.emplace_back(polyline.back(), travelled);
    }
    return samples;
}

} // namespace

std::string_view junctionKindKey(JunctionKind kind)
{
    return kind == JunctionKind::crossing ? "crossing" : "merge";
}

JunctionAdvisor::JunctionAdvisor(RoadTileSource& source, const JunctionParameters& parameters) :
    source_(source),
    parameters_(parameters)
{
}

std::vector<const RoadLine*> JunctionAdvisor::collectLines(const MapPoint& center, double radiusUnits, int maximumKind)
{
    std::vector<const RoadLine*> lines;
    const int firstX = static_cast<int>(std::floor((center.x - radiusUnits) / roadMapExtent));
    const int lastX = static_cast<int>(std::floor((center.x + radiusUnits) / roadMapExtent));
    const int firstY = static_cast<int>(std::floor((center.y - radiusUnits) / roadMapExtent));
    const int lastY = static_cast<int>(std::floor((center.y + radiusUnits) / roadMapExtent));
    for (int tileX = firstX; tileX <= lastX; ++tileX) {
        for (int tileY = firstY; tileY <= lastY; ++tileY) {
            const auto tile = source_.tile(tileX, tileY);
            if (!tile) {
                continue;
            }
            tiles_.push_back(tile);
            for (const RoadLine& line : *tile) {
                if (line.kind <= maximumKind && line.points.size() >= 2) {
                    lines.push_back(&line);
                }
            }
        }
    }
    return lines;
}

std::optional<JunctionAdvisor::Match> JunctionAdvisor::match(const std::vector<const RoadLine*>& lines, const MapPoint& point,
                                                             double headingDeg, double maximumMeters, double unitsPerMeter,
                                                             int maximumKind) const
{
    const double maximumUnits = maximumMeters * unitsPerMeter;
    std::optional<Match> best;
    double bestScore = std::numeric_limits<double>::infinity();
    for (const RoadLine* line : lines) {
        if (line->kind > maximumKind) {
            continue;
        }
        for (std::size_t iFor1 = 0; iFor1 + 1 < line->points.size(); ++iFor1) {
            const MapPoint& a = line->points[iFor1];
            const MapPoint& b = line->points[iFor1 + 1];
            const double segmentLength = length(a, b);
            if (segmentLength <= 0.0) {
                continue;
            }
            const double t = std::clamp(((point.x - a.x) * (b.x - a.x) + (point.y - a.y) * (b.y - a.y)) / (segmentLength * segmentLength), 0.0, 1.0);
            const MapPoint foot { a.x + t * (b.x - a.x), a.y + t * (b.y - a.y) };
            const double distance = length(foot, point);
            if (distance > maximumUnits) {
                continue;
            }
            const double difference = angleBetweenDeg(headingDeg, mapBearingDeg(a, b));
            const bool forward = difference <= 90.0;
            const double angle = forward ? difference : 180.0 - difference;
            if (angle > parameters_.matchAngleDeg) {
                continue;
            }
            const bool againstOneway = (line->flags & (forward ? roadOnewayReverse : roadOnewayForward)) != 0;
            const double score = distance + (angle * anglePenaltyMetersPerDegree + (againstOneway ? wrongWayPenaltyMeters : 0.0)) * unitsPerMeter;
            if (score < bestScore) {
                bestScore = score;
                best = Match { line, iFor1, foot, forward };
            }
        }
    }
    return best;
}

JunctionAdvisor::Path JunctionAdvisor::follow(const std::vector<const RoadLine*>& lines, const Match& start, double lengthUnits,
                                              double unitsPerMeter) const
{
    Path path;
    path.points.push_back(start.point);
    path.lines.push_back(start.line);
    path.pointLines.push_back(start.line);

    const RoadLine* line = start.line;
    bool forward = start.forward;
    // Nächster Punktindex in Fahrtrichtung
    std::ptrdiff_t index = forward ? static_cast<std::ptrdiff_t>(start.segment) + 1 : static_cast<std::ptrdiff_t>(start.segment);
    double travelled = 0.0;
    // Endpunkte zweier OSM-Wege fallen nach dem Runden nicht immer exakt zusammen
    const double joinUnits = 1.5 * unitsPerMeter;

    while (travelled < lengthUnits) {
        if (index >= 0 && index < static_cast<std::ptrdiff_t>(line->points.size())) {
            const MapPoint& next = line->points[static_cast<std::size_t>(index)];
            travelled += length(path.points.back(), next);
            path.points.push_back(next);
            path.pointLines.push_back(line);
            index += forward ? 1 : -1;
            continue;
        }
        // Linienzug zu Ende: Fortsetzung suchen, die am selben Punkt beginnt und am wenigsten abknickt
        if (path.points.size() < 2) {
            break;
        }
        const MapPoint& end = path.points.back();
        const double currentBearing = mapBearingDeg(path.points[path.points.size() - 2], end);
        const RoadLine* continuation = nullptr;
        bool continuationForward = true;
        double smallestAngle = parameters_.continuationAngleDeg;
        for (const RoadLine* candidate : lines) {
            if (std::find(path.lines.begin(), path.lines.end(), candidate) != path.lines.end()) {
                continue;
            }
            const std::size_t last = candidate->points.size() - 1;
            if (length(candidate->points.front(), end) <= joinUnits) {
                const double angle = angleBetweenDeg(currentBearing, mapBearingDeg(candidate->points[0], candidate->points[1]));
                if (angle <= smallestAngle) {
                    smallestAngle = angle;
                    continuation = candidate;
                    continuationForward = true;
                }
            }
            if (length(candidate->points.back(), end) <= joinUnits) {
                const double angle = angleBetweenDeg(currentBearing, mapBearingDeg(candidate->points[last], candidate->points[last - 1]));
                if (angle <= smallestAngle) {
                    smallestAngle = angle;
                    continuation = candidate;
                    continuationForward = false;
                }
            }
        }
        if (!continuation) {
            break;
        }
        line = continuation;
        forward = continuationForward;
        path.lines.push_back(line);
        // Der gemeinsame Endpunkt ist schon im Weg
        index = forward ? 1 : static_cast<std::ptrdiff_t>(line->points.size()) - 2;
    }
    return path;
}

std::optional<JunctionKind> JunctionAdvisor::assess(const GeoPosition& ego, double egoHeadingDeg,
                                                    const GeoPosition& object, double objectHeadingDeg)
{
    tiles_.clear();
    reason_ = {};
    const int zoom = source_.zoom();
    const double unitsPerMeter = 1.0 / metersPerMapUnit(ego.latitudeDeg, zoom);
    const MapPoint egoPoint = projectToMap(ego, zoom);
    const MapPoint objectPoint = projectToMap(object, zoom);

    // Alles, was die beiden Wege erreichen können
    const double reach = (parameters_.egoLookAheadMeters + parameters_.objectLookAheadMeters) * unitsPerMeter;
    const std::vector<const RoadLine*> lines = collectLines(egoPoint, reach, maximumRoadKind);
    if (lines.empty()) {
        reason_ = "no-map-data";
        return std::nullopt;
    }

    const auto egoMatch = match(lines, egoPoint, egoHeadingDeg, parameters_.egoMatchMeters, unitsPerMeter, maximumRoadKind);
    const auto objectMatch = match(lines, objectPoint, objectHeadingDeg, parameters_.objectMatchMeters, unitsPerMeter, maximumRoadKind);
    if (!egoMatch || !objectMatch) {
        reason_ = !egoMatch ? "ego-not-on-road" : "object-not-on-road";
        return std::nullopt;
    }

    const Path egoPath = follow(lines, *egoMatch, parameters_.egoLookAheadMeters * unitsPerMeter, unitsPerMeter);
    // Fahrzeug auf der eigenen Straße (voraus, entgegen oder dahinter): keine Einmündung
    if (std::find(egoPath.lines.begin(), egoPath.lines.end(), objectMatch->line) != egoPath.lines.end()) {
        reason_ = "same-road";
        return std::nullopt;
    }
    const Path objectPath = follow(lines, *objectMatch, parameters_.objectLookAheadMeters * unitsPerMeter, unitsPerMeter);
    if (egoPath.points.size() < 2 || objectPath.points.size() < 2) {
        reason_ = "no-path";
        return std::nullopt;
    }

    // Erste Stelle auf dem Weg des Fahrzeugs, an der er den eigenen Weg berührt
    const double touchUnits = parameters_.touchMeters * unitsPerMeter;
    std::optional<double> junctionOnEgoPath;
    double junctionOnObjectPath = 0.0;
    for (const auto& [point, travelled] : sample(objectPath.points, sampleStepMeters * unitsPerMeter)) {
        const Projection projection = projectOnto(egoPath.points, point);
        if (projection.distance <= touchUnits) {
            junctionOnEgoPath = projection.along;
            junctionOnObjectPath = travelled;
            break;
        }
    }
    // Der verfolgte Weg endet am nächsten Kartenpunkt und kann daher länger sein als die Vorausschau
    if (!junctionOnEgoPath || *junctionOnEgoPath < parameters_.minimumAheadMeters * unitsPerMeter
        || *junctionOnEgoPath > parameters_.egoLookAheadMeters * unitsPerMeter
        || junctionOnObjectPath > parameters_.objectLookAheadMeters * unitsPerMeter) {
        reason_ = !junctionOnEgoPath ? "paths-do-not-meet" : "junction-out-of-range";
        return std::nullopt;
    }

    // Liegt davor schon eine andere Einmündung auf dem eigenen Weg, wäre "die nächste" falsch
    const double clearance = parameters_.sameJunctionMeters * unitsPerMeter;
    for (const RoadLine* other : lines) {
        if (std::find(egoPath.lines.begin(), egoPath.lines.end(), other) != egoPath.lines.end()
            || std::find(objectPath.lines.begin(), objectPath.lines.end(), other) != objectPath.lines.end()) {
            continue;
        }
        for (const auto& [point, travelled] : sample(other->points, sampleStepMeters * unitsPerMeter)) {
            const Projection projection = projectOnto(egoPath.points, point);
            if (projection.distance <= touchUnits && projection.along > parameters_.minimumAheadMeters * unitsPerMeter
                && projection.along < *junctionOnEgoPath - clearance) {
                reason_ = "earlier-junction";
                return std::nullopt;
            }
        }
    }

    // Führt die andere Straße über die eigene hinaus weiter, ist es eine Kreuzung
    const double beyond = polylineLength(objectPath.points) - junctionOnObjectPath;
    const bool leavesEgoPath = projectOnto(egoPath.points, objectPath.points.back()).distance > 2.0 * touchUnits;
    return beyond >= parameters_.crossingBeyondMeters * unitsPerMeter && leavesEgoPath ? JunctionKind::crossing : JunctionKind::merge;
}

bool JunctionAdvisor::layerAmbiguous(const std::vector<const RoadLine*>& lines, const MapPoint& point, double headingDeg,
                                     double maximumMeters, double unitsPerMeter, int maximumKind, int layer) const
{
    const double maximumUnits = maximumMeters * unitsPerMeter;
    for (const RoadLine* line : lines) {
        if (line->kind > maximumKind || line->layer == layer) {
            continue;
        }
        /*
         * Nur ein Weg, der an dieser Stelle NEBEN bzw. über/unter der Position verläuft, macht die Zuordnung unklar.
         * Die Fortsetzung der eigenen Straße vor oder hinter einer Brücke hat auch eine andere Ebene, liegt aber
         * in Längsrichtung dahinter: Ihr nächster Punkt ist ihr Anfang oder Ende.
         */
        const std::size_t lastSegment = line->points.size() - 2;
        for (std::size_t iFor1 = 0; iFor1 <= lastSegment; ++iFor1) {
            const MapPoint& a = line->points[iFor1];
            const MapPoint& b = line->points[iFor1 + 1];
            const double segmentLength = length(a, b);
            if (segmentLength <= 0.0) {
                continue;
            }
            const double position = ((point.x - a.x) * (b.x - a.x) + (point.y - a.y) * (b.y - a.y)) / (segmentLength * segmentLength);
            const bool beyondLineStart = iFor1 == 0 && position <= 0.0;
            const bool beyondLineEnd = iFor1 == lastSegment && position >= 1.0;
            if (beyondLineStart || beyondLineEnd) {
                continue;
            }
            const double t = std::clamp(position, 0.0, 1.0);
            const MapPoint foot { a.x + t * (b.x - a.x), a.y + t * (b.y - a.y) };
            if (length(foot, point) > maximumUnits) {
                continue;
            }
            const double difference = angleBetweenDeg(headingDeg, mapBearingDeg(a, b));
            if (std::min(difference, 180.0 - difference) <= parameters_.matchAngleDeg) {
                return true;
            }
        }
    }
    return false;
}

void JunctionAdvisor::crossingLayers(const std::vector<const RoadLine*>& lines, const MapPoint& point, double headingDeg,
                                     double maximumMeters, double unitsPerMeter, int layer, bool& above, bool& below) const
{
    const double maximumUnits = maximumMeters * unitsPerMeter;
    for (const RoadLine* line : lines) {
        if (line->layer == layer || (line->layer > layer ? above : below)) {
            continue;
        }
        // Wie bei layerAmbiguous: Die Fortsetzung des eigenen Wegs vor oder hinter dem Bauwerk zählt nicht
        const std::size_t lastSegment = line->points.size() - 2;
        for (std::size_t iFor1 = 0; iFor1 <= lastSegment; ++iFor1) {
            const MapPoint& a = line->points[iFor1];
            const MapPoint& b = line->points[iFor1 + 1];
            const double segmentLength = length(a, b);
            if (segmentLength <= 0.0) {
                continue;
            }
            const double position = ((point.x - a.x) * (b.x - a.x) + (point.y - a.y) * (b.y - a.y)) / (segmentLength * segmentLength);
            if ((iFor1 == 0 && position <= 0.0) || (iFor1 == lastSegment && position >= 1.0)) {
                continue;
            }
            const double t = std::clamp(position, 0.0, 1.0);
            const MapPoint foot { a.x + t * (b.x - a.x), a.y + t * (b.y - a.y) };
            if (length(foot, point) > maximumUnits) {
                continue;
            }
            // Gegenstück zu layerAmbiguous: Was in Fahrtrichtung verläuft, liegt daneben und quert nicht
            const double difference = angleBetweenDeg(headingDeg, mapBearingDeg(a, b));
            if (std::min(difference, 180.0 - difference) > parameters_.matchAngleDeg) {
                (line->layer > layer ? above : below) = true;
                break;
            }
        }
    }
}

JunctionAdvisor::Path JunctionAdvisor::followBothWays(const std::vector<const RoadLine*>& lines, const Match& start,
                                                      double aheadUnits, double behindUnits, double unitsPerMeter) const
{
    Match backwards = start;
    backwards.forward = !start.forward;
    Path behind = follow(lines, backwards, behindUnits, unitsPerMeter);
    const Path ahead = follow(lines, start, aheadUnits, unitsPerMeter);

    /*
     * Rückwärts verfolgter Weg umdrehen und den Weg voraus anhängen. Rückwärts gehört zu jedem Punkt der
     * Linienzug des Abschnitts, der zu ihm hinführte – umgedreht ist das der Abschnitt hinter dem Punkt.
     */
    Path path;
    for (std::size_t iFor1 = behind.points.size(); iFor1-- > 1;) {
        path.points.push_back(behind.points[iFor1]);
        path.pointLines.push_back(iFor1 + 1 < behind.pointLines.size() ? behind.pointLines[iFor1 + 1] : behind.pointLines[iFor1]);
    }
    for (std::size_t iFor1 = 0; iFor1 < ahead.points.size(); ++iFor1) {
        path.points.push_back(ahead.points[iFor1]);
        path.pointLines.push_back(ahead.pointLines[iFor1]);
    }
    return path;
}

std::optional<int> JunctionAdvisor::signalLevelNear(const GeoPosition& position, double radiusMeters)
{
    const int zoom = source_.zoom();
    const double unitsPerMeter = 1.0 / metersPerMapUnit(position.latitudeDeg, zoom);
    const MapPoint centre = projectToMap(position, zoom);
    const double radiusUnits = radiusMeters * unitsPerMeter;

    std::optional<int> nearestLevel;
    double nearestDistance = 0.0;
    const int firstX = static_cast<int>(std::floor((centre.x - radiusUnits) / roadMapExtent));
    const int lastX = static_cast<int>(std::floor((centre.x + radiusUnits) / roadMapExtent));
    const int firstY = static_cast<int>(std::floor((centre.y - radiusUnits) / roadMapExtent));
    const int lastY = static_cast<int>(std::floor((centre.y + radiusUnits) / roadMapExtent));
    for (int tileX = firstX; tileX <= lastX; ++tileX) {
        for (int tileY = firstY; tileY <= lastY; ++tileY) {
            const auto signals = source_.signals(tileX, tileY);
            if (!signals) {
                continue;
            }
            for (const RoadSignal& signal : *signals) {
                const double dx = signal.point.x - centre.x;
                const double dy = signal.point.y - centre.y;
                const double distanceUnits = std::hypot(dx, dy);
                if (distanceUnits > radiusUnits) {
                    continue;
                }
                if (!nearestLevel || distanceUnits < nearestDistance) {
                    nearestLevel = signal.layer;
                    nearestDistance = distanceUnits;
                }
            }
        }
    }
    return nearestLevel;
}

std::optional<int> JunctionAdvisor::levelAt(const GeoPosition& position, double headingDeg)
{
    const MapPositionInfo info = describe(position, headingDeg);
    return info.matched ? std::optional<int>(info.layer) : std::nullopt;
}

bool JunctionAdvisor::gradeSeparated(const GeoPosition& ego, double egoHeadingDeg,
                                     const GeoPosition& object, double objectHeadingDeg)
{
    tiles_.clear();
    const int zoom = source_.zoom();
    const double unitsPerMeter = 1.0 / metersPerMapUnit(ego.latitudeDeg, zoom);
    const MapPoint egoPoint = projectToMap(ego, zoom);
    const MapPoint objectPoint = projectToMap(object, zoom);

    const double reach = (parameters_.egoLookAheadMeters + parameters_.objectLookAheadMeters) * unitsPerMeter;
    const std::vector<const RoadLine*> lines = collectLines(egoPoint, reach, maximumPathKind);
    if (lines.empty()) {
        return false;
    }

    // Das Rad kann auch auf einem Rad- oder Feldweg fahren, das Fahrzeug nur auf einer Straße
    const auto egoMatch = match(lines, egoPoint, egoHeadingDeg, parameters_.egoMatchMeters, unitsPerMeter, maximumPathKind);
    const auto objectMatch = match(lines, objectPoint, objectHeadingDeg, parameters_.objectMatchMeters, unitsPerMeter, maximumRoadKind);
    if (!egoMatch || !objectMatch) {
        return false;
    }
    // Liegt ein Weg anderer Ebene in gleicher Richtung darüber oder darunter, ist unklar, auf welchem man ist
    if (layerAmbiguous(lines, egoPoint, egoHeadingDeg, parameters_.egoMatchMeters, unitsPerMeter, maximumPathKind, egoMatch->line->layer)
        || layerAmbiguous(lines, objectPoint, objectHeadingDeg, parameters_.objectMatchMeters, unitsPerMeter, maximumRoadKind,
                          objectMatch->line->layer)) {
        return false;
    }

    const double behindUnits = parameters_.lookBehindMeters * unitsPerMeter;
    const Path egoPath = followBothWays(lines, *egoMatch, parameters_.egoLookAheadMeters * unitsPerMeter, behindUnits, unitsPerMeter);
    const Path objectPath = followBothWays(lines, *objectMatch, parameters_.objectLookAheadMeters * unitsPerMeter, behindUnits, unitsPerMeter);

    /*
     * Überall, wo sich die beiden Wege treffen, müssen sie auf verschiedenen Ebenen liegen. Eine einzige Stelle auf
     * gleicher Ebene genügt für die Warnung – auch eine Einmündung oder Kreuzung, an der sich die Linien nur in
     * einem gemeinsamen Punkt berühren, und ein Stück gemeinsamer Weg.
     */
    const double touchUnits = parameters_.touchMeters * unitsPerMeter;
    bool crossesOnOtherLevel = false;
    for (std::size_t iFor1 = 0; iFor1 + 1 < egoPath.points.size(); ++iFor1) {
        for (std::size_t iFor2 = 0; iFor2 + 1 < objectPath.points.size(); ++iFor2) {
            const MapPoint& a1 = egoPath.points[iFor1];
            const MapPoint& a2 = egoPath.points[iFor1 + 1];
            const MapPoint& b1 = objectPath.points[iFor2];
            const MapPoint& b2 = objectPath.points[iFor2 + 1];
            if (segmentDistance(a1, a2, b1, b2) > touchUnits) {
                continue;
            }
            if (egoPath.pointLines[iFor1 + 1]->layer == objectPath.pointLines[iFor2 + 1]->layer) {
                return false;
            }
            crossesOnOtherLevel = crossesOnOtherLevel || segmentsCross(a1, a2, b1, b2);
        }
    }
    return crossesOnOtherLevel;
}

std::optional<std::vector<GeoPosition>> JunctionAdvisor::predictedPath(const GeoPosition& position, double headingDeg,
                                                                       bool leftIndicator, bool rightIndicator,
                                                                       double lengthMeters)
{
    tiles_.clear();
    const int zoom = source_.zoom();
    const double unitsPerMeter = 1.0 / metersPerMapUnit(position.latitudeDeg, zoom);
    const MapPoint start = projectToMap(position, zoom);
    const double lengthUnits = lengthMeters * unitsPerMeter;

    const std::vector<const RoadLine*> lines = collectLines(start, lengthUnits + 40.0 * unitsPerMeter, maximumRoadKind);
    const auto matched = match(lines, start, headingDeg, parameters_.objectMatchMeters, unitsPerMeter, maximumRoadKind);
    if (!matched) {
        return std::nullopt;
    }

    const bool takesNextExit = rightIndicator && !leftIndicator;
    const double exitTouchUnits = parameters_.exitTouchMeters * unitsPerMeter;
    const double joinUnits = 1.5 * unitsPerMeter;

    std::vector<MapPoint> path { matched->point };
    const RoadLine* ring = matched->line;
    // Zufahrt, über die das Fahrzeug kommt: Sie ist nicht zugleich seine Ausfahrt
    const RoadLine* approach = nullptr;
    std::size_t next = matched->segment + 1;
    double travelled = 0.0;
    if ((matched->line->flags & roadRoundabout) == 0) {
        /*
         * Noch auf einer Zufahrt: Endet sie innerhalb der Vorausschau an einem Kreisverkehr, führt der Weg
         * dort hinein – nicht geradeaus über die Mittelinsel, wie es die Vorausberechnung sonst annähme.
         */
        approach = matched->line;
        if ((approach->flags & (matched->forward ? roadOnewayReverse : roadOnewayForward)) != 0) {
            return std::nullopt;
        }
        const std::size_t pointCount = approach->points.size();
        for (std::size_t iFor1 = matched->forward ? matched->segment + 1 : matched->segment;
             iFor1 < pointCount; matched->forward ? ++iFor1 : --iFor1) {
            travelled += length(path.back(), approach->points[iFor1]);
            path.push_back(approach->points[iFor1]);
            if (iFor1 == 0) {
                break;
            }
        }
        if (travelled > lengthUnits) {
            return std::nullopt;
        }
        // Wo trifft das Ende der Zufahrt den Ring?
        const MapPoint end = path.back();
        ring = nullptr;
        double bestGap = exitTouchUnits;
        for (const RoadLine* candidate : lines) {
            if ((candidate->flags & roadRoundabout) == 0) {
                continue;
            }
            for (std::size_t iFor1 = 0; iFor1 + 1 < candidate->points.size(); ++iFor1) {
                const MapPoint& a = candidate->points[iFor1];
                const MapPoint& b = candidate->points[iFor1 + 1];
                const double segmentLength = length(a, b);
                if (segmentLength <= 0.0) {
                    continue;
                }
                const double t = std::clamp(((end.x - a.x) * (b.x - a.x) + (end.y - a.y) * (b.y - a.y)) / (segmentLength * segmentLength), 0.0, 1.0);
                const MapPoint foot { a.x + t * (b.x - a.x), a.y + t * (b.y - a.y) };
                if (length(foot, end) <= bestGap) {
                    bestGap = length(foot, end);
                    ring = candidate;
                    next = iFor1 + 1;
                    path.back() = foot;
                }
            }
        }
        if (!ring) {
            return std::nullopt;
        }
    } else if (!matched->forward) {
        // Gegen die Fahrtrichtung des Rings (er ist in der Karte eine Einbahnstraße in Linienrichtung): keine Aussage
        return std::nullopt;
    }
    // Der Ring kann aus mehreren Linienzügen bestehen und ist geschlossen: nie endlos im Kreis laufen
    for (int iFor1 = 0; iFor1 < 512 && travelled < lengthUnits; ++iFor1) {
        if (next >= ring->points.size()) {
            // Ende des Linienzugs: geschlossener Ring oder der nächste Abschnitt des Rings
            const MapPoint& end = ring->points.back();
            const RoadLine* continuation = nullptr;
            for (const RoadLine* candidate : lines) {
                if ((candidate->flags & roadRoundabout) != 0 && length(candidate->points.front(), end) <= joinUnits
                    && (candidate != ring || candidate->points.size() > 2)) {
                    continuation = candidate;
                    if (candidate != ring) {
                        break;
                    }
                }
            }
            if (!continuation) {
                break;
            }
            ring = continuation;
            next = 1;
        }
        const MapPoint& from = path.back();
        const MapPoint& to = ring->points[next];
        const double segmentLength = length(from, to);

        if (takesNextExit && segmentLength > 0.0) {
            // Erste Ausfahrt an diesem Stück des Rings: ein Linienzug, der hier beginnt und vom Ring wegführt
            const RoadLine* exit = nullptr;
            bool exitForward = true;
            double exitAt = 2.0;
            for (const RoadLine* candidate : lines) {
                if ((candidate->flags & roadRoundabout) != 0 || candidate == approach) {
                    continue;
                }
                const auto consider = [&](const MapPoint& endpoint, bool forward) {
                    // Zufahrten (Einbahn zum Ring hin) sind keine Ausfahrt
                    if ((candidate->flags & (forward ? roadOnewayReverse : roadOnewayForward)) != 0) {
                        return;
                    }
                    const double t = std::clamp(((endpoint.x - from.x) * (to.x - from.x) + (endpoint.y - from.y) * (to.y - from.y))
                                                    / (segmentLength * segmentLength), 0.0, 1.0);
                    const MapPoint foot { from.x + t * (to.x - from.x), from.y + t * (to.y - from.y) };
                    if (length(foot, endpoint) <= exitTouchUnits && t < exitAt) {
                        exit = candidate;
                        exitForward = forward;
                        exitAt = t;
                    }
                };
                consider(candidate->points.front(), true);
                consider(candidate->points.back(), false);
            }
            if (exit) {
                Match exitStart;
                exitStart.line = exit;
                exitStart.forward = exitForward;
                exitStart.segment = exitForward ? 0 : exit->points.size() - 2;
                exitStart.point = exitForward ? exit->points.front() : exit->points.back();
                const Path beyond = follow(lines, exitStart, std::max(lengthUnits - travelled, 0.0), unitsPerMeter);
                path.insert(path.end(), beyond.points.begin(), beyond.points.end());
                break;
            }
        }
        travelled += segmentLength;
        path.push_back(to);
        ++next;
    }
    if (path.size() < 2) {
        return std::nullopt;
    }

    std::vector<GeoPosition> result;
    result.reserve(path.size());
    for (const MapPoint& point : path) {
        result.push_back(unprojectFromMap(point, zoom));
    }
    return result;
}

std::optional<JunctionAdvisor::CycleTrackPosition> JunctionAdvisor::locateOnCycleTrack(const std::vector<const RoadLine*>& lines,
                                                                                       const MapPoint& ego, double headingDeg,
                                                                                       double unitsPerMeter) const
{
    std::vector<const RoadLine*> cycleways;
    for (const RoadLine* line : lines) {
        if (line->kind == maximumPathKind && (line->flags & roadCycleway) != 0) {
            cycleways.push_back(line);
        }
    }
    CycleTrackPosition position;
    position.road = match(lines, ego, headingDeg, parameters_.cycleTrackRoadMeters, unitsPerMeter, maximumRoadKind);
    const double roadDistance = position.road ? length(position.road->point, ego) : std::numeric_limits<double>::infinity();

    // Eigener Radweg: Das Rad liegt auf ihm und nicht näher an der Straße
    const auto cycleway = match(cycleways, ego, headingDeg, parameters_.cyclewayMatchMeters, unitsPerMeter, maximumPathKind);
    if (cycleway && length(cycleway->point, ego) < roadDistance) {
        position.cycleway = cycleway;
        return position;
    }

    // Radweg als Eigenschaft der Straße: auf der eigenen Seite vorhanden, und das Rad fährt klar neben der Fahrbahn
    if (!position.road || roadDistance > parameters_.egoMatchMeters * unitsPerMeter) {
        return std::nullopt;
    }
    const Match& road = *position.road;
    if ((road.line->flags & (road.forward ? roadCycleTrackRight : roadCycleTrackLeft)) == 0) {
        return std::nullopt;
    }
    const MapPoint& from = road.line->points[road.forward ? road.segment : road.segment + 1];
    const MapPoint& to = road.line->points[road.forward ? road.segment + 1 : road.segment];
    const double segmentLength = length(from, to);
    if (segmentLength <= 0.0) {
        return std::nullopt;
    }
    // Kartenkoordinaten: y wächst nach Süden, rechts der Fahrtrichtung ist das Kreuzprodukt positiv
    const double offsetRight = ((to.x - from.x) * (ego.y - road.point.y) - (to.y - from.y) * (ego.x - road.point.x)) / segmentLength;
    if (offsetRight < parameters_.cycleTrackOffsetMeters * unitsPerMeter) {
        return std::nullopt;
    }
    return position;
}

bool JunctionAdvisor::onCycleTrack(const GeoPosition& ego, double egoHeadingDeg)
{
    tiles_.clear();
    const int zoom = source_.zoom();
    const double unitsPerMeter = 1.0 / metersPerMapUnit(ego.latitudeDeg, zoom);
    const MapPoint egoPoint = projectToMap(ego, zoom);
    const std::vector<const RoadLine*> lines = collectLines(egoPoint, 2.0 * parameters_.cycleTrackRoadMeters * unitsPerMeter, maximumPathKind);
    return locateOnCycleTrack(lines, egoPoint, egoHeadingDeg, unitsPerMeter).has_value();
}

bool JunctionAdvisor::passesOnCarriageway(const GeoPosition& ego, double egoHeadingDeg,
                                          const GeoPosition& object, double objectHeadingDeg)
{
    tiles_.clear();
    const int zoom = source_.zoom();
    const double unitsPerMeter = 1.0 / metersPerMapUnit(ego.latitudeDeg, zoom);
    const MapPoint egoPoint = projectToMap(ego, zoom);
    const MapPoint objectPoint = projectToMap(object, zoom);

    const double reach = (parameters_.egoLookAheadMeters + parameters_.objectLookAheadMeters) * unitsPerMeter;
    const std::vector<const RoadLine*> lines = collectLines(egoPoint, reach, maximumPathKind);
    const auto position = locateOnCycleTrack(lines, egoPoint, egoHeadingDeg, unitsPerMeter);
    // Ein Radweg abseits jeder Straße hat keine Fahrbahn neben sich
    if (!position || !position->road) {
        return false;
    }
    std::vector<const RoadLine*> roads;
    for (const RoadLine* line : lines) {
        if (line->kind <= maximumRoadKind) {
            roads.push_back(line);
        }
    }
    const auto objectMatch = match(roads, objectPoint, objectHeadingDeg, parameters_.objectMatchMeters, unitsPerMeter, maximumRoadKind);
    if (!objectMatch) {
        return false;
    }
    // Im Kreisverkehr kreuzt jede Ausfahrt den Radweg: Dort entscheidet die Vorhersage entlang des Rings
    if (((objectMatch->line->flags | position->road->line->flags) & roadRoundabout) != 0) {
        return false;
    }

    // Dieselbe Straße: Das Fahrzeug fährt auf die Straße neben dem Rad zu, ist schon dort oder ein Stück voraus
    const Path objectPath = follow(roads, *objectMatch, parameters_.objectLookAheadMeters * unitsPerMeter, unitsPerMeter);
    const Path roadPath = follow(roads, *position->road, parameters_.egoLookAheadMeters * unitsPerMeter, unitsPerMeter);
    const bool sameRoad = std::find(objectPath.lines.begin(), objectPath.lines.end(), position->road->line) != objectPath.lines.end()
        || std::find(roadPath.lines.begin(), roadPath.lines.end(), objectMatch->line) != roadPath.lines.end();
    if (!sameRoad) {
        return false;
    }

    // Ein eigener Radweg darf die Fahrbahn voraus nicht kreuzen (Furt): Dort träfe er den Weg des Fahrzeugs
    if (position->cycleway) {
        const Path track = follow(lines, *position->cycleway, parameters_.cycleTrackLookAheadMeters * unitsPerMeter, unitsPerMeter);
        for (const Path* carriageway : { &objectPath, &roadPath }) {
            for (std::size_t iFor1 = 0; iFor1 + 1 < track.points.size(); ++iFor1) {
                for (std::size_t iFor2 = 0; iFor2 + 1 < carriageway->points.size(); ++iFor2) {
                    if (segmentsCross(track.points[iFor1], track.points[iFor1 + 1],
                                      carriageway->points[iFor2], carriageway->points[iFor2 + 1])) {
                        return false;
                    }
                }
            }
        }
    }
    return true;
}

bool JunctionAdvisor::againstOneway(const GeoPosition& ego, double egoHeadingDeg)
{
    tiles_.clear();
    const int zoom = source_.zoom();
    const double unitsPerMeter = 1.0 / metersPerMapUnit(ego.latitudeDeg, zoom);
    const MapPoint egoPoint = projectToMap(ego, zoom);
    const std::vector<const RoadLine*> roads = collectLines(egoPoint, parameters_.egoMatchMeters * unitsPerMeter, maximumRoadKind);
    const auto egoMatch = match(roads, egoPoint, egoHeadingDeg, parameters_.egoMatchMeters, unitsPerMeter, maximumRoadKind);
    return egoMatch && runsAgainstOneway(egoMatch->line->flags, egoMatch->forward) && (egoMatch->line->flags & roadRoundabout) == 0;
}

bool JunctionAdvisor::oncomingOnSameOneway(const GeoPosition& ego, double egoHeadingDeg,
                                           const GeoPosition& object, double objectHeadingDeg)
{
    tiles_.clear();
    const int zoom = source_.zoom();
    const double unitsPerMeter = 1.0 / metersPerMapUnit(ego.latitudeDeg, zoom);
    const MapPoint egoPoint = projectToMap(ego, zoom);
    const MapPoint objectPoint = projectToMap(object, zoom);

    const double reach = (parameters_.egoLookAheadMeters + parameters_.objectMatchMeters) * unitsPerMeter;
    const std::vector<const RoadLine*> roads = collectLines(egoPoint, reach, maximumRoadKind);
    const auto egoMatch = match(roads, egoPoint, egoHeadingDeg, parameters_.egoMatchMeters, unitsPerMeter, maximumRoadKind);
    if (!egoMatch || !runsAgainstOneway(egoMatch->line->flags, egoMatch->forward)) {
        return false;
    }
    // Das Fahrzeug fährt regulär auf einer Einbahnstraße – nicht auf einer Querstraße oder einer Straße mit Gegenverkehr
    const auto objectMatch = match(roads, objectPoint, objectHeadingDeg, parameters_.objectMatchMeters, unitsPerMeter, maximumRoadKind);
    if (!objectMatch || (objectMatch->line->flags & (roadOnewayForward | roadOnewayReverse)) == 0
        || runsAgainstOneway(objectMatch->line->flags, objectMatch->forward) || (objectMatch->line->flags & roadRoundabout) != 0) {
        return false;
    }
    /*
     * Der Fußpunkt des Fahrzeugs muss auf dem Weg des Rads voraus liegen. Nur nach dem Linienzug zu fragen
     * reicht nicht: Der eigene Linienzug reicht auch hinter das Rad.
     */
    const Path egoPath = follow(roads, *egoMatch, parameters_.egoLookAheadMeters * unitsPerMeter, unitsPerMeter);
    const double onPathUnits = 1.5 * unitsPerMeter;
    for (std::size_t iFor1 = 0; iFor1 + 1 < egoPath.points.size(); ++iFor1) {
        if (egoPath.pointLines[iFor1 + 1] == objectMatch->line
            && pointToSegment(objectMatch->point, egoPath.points[iFor1], egoPath.points[iFor1 + 1]) <= onPathUnits) {
            return true;
        }
    }
    return false;
}

MapPositionInfo JunctionAdvisor::describe(const GeoPosition& position, double headingDeg)
{
    tiles_.clear();
    const int zoom = source_.zoom();
    const double unitsPerMeter = 1.0 / metersPerMapUnit(position.latitudeDeg, zoom);
    const MapPoint point = projectToMap(position, zoom);
    const std::vector<const RoadLine*> lines = collectLines(point, 2.0 * parameters_.cycleTrackRoadMeters * unitsPerMeter, maximumPathKind);

    MapPositionInfo info;
    if (const auto matched = match(lines, point, headingDeg, parameters_.egoMatchMeters, unitsPerMeter, maximumPathKind)) {
        info.matched = true;
        info.kind = matched->line->kind;
        info.layer = matched->line->layer;
        info.roundabout = (matched->line->flags & roadRoundabout) != 0;
        info.distanceMeters = length(matched->point, point) / unitsPerMeter;
        info.layerAmbiguous = layerAmbiguous(lines, point, headingDeg, parameters_.egoMatchMeters, unitsPerMeter, maximumPathKind,
                                             matched->line->layer);
    }
    // Ohne Zuordnung gilt die eigene Ebene als ebenerdig
    crossingLayers(lines, point, headingDeg, parameters_.egoMatchMeters, unitsPerMeter, info.layer, info.layerAbove, info.layerBelow);
    if (const auto track = locateOnCycleTrack(lines, point, headingDeg, unitsPerMeter)) {
        info.cycleTrack = true;
        info.separateCycleway = track->cycleway.has_value();
    }
    return info;
}

} // namespace citsbike
