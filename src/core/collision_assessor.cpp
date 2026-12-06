// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "collision_assessor.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace citsbike
{

namespace
{

constexpr double degToRad = std::numbers::pi / 180.0;
// Darunter wird die Drehrate als 0 behandelt (numerisch stabiler Grenzfall)
constexpr double minimumYawRateRadPerSec = 1e-4;
// Darunter gibt es keine sinnvolle Bahn aus Tempo und Drehrate
constexpr double minimumSpeedForPathMps = 0.1;

} // namespace

const char* threatLevelKey(ThreatLevel level)
{
    switch (level) {
        case ThreatLevel::danger: return "danger";
        case ThreatLevel::caution: return "caution";
        case ThreatLevel::none: break;
    }
    return "none";
}

double travelledDistance(double speedMps, double accelerationMps2, double seconds)
{
    double duration = seconds;
    if (accelerationMps2 < 0.0) {
        // Bis zum Stillstand, danach steht das Fahrzeug
        duration = std::min(seconds, speedMps / -accelerationMps2);
    }
    return speedMps * duration + 0.5 * accelerationMps2 * duration * duration;
}

MotionState predictMotion(const MotionState& state, double dtSeconds)
{
    if (state.accelerationMps2 != 0.0) {
        const double distance = travelledDistance(state.speedMps, state.accelerationMps2, dtSeconds);
        MotionState steady = state;
        steady.accelerationMps2 = 0.0;
        MotionState predicted;
        if (state.speedMps > minimumSpeedForPathMps) {
            // Dieselbe Bahn wie bei gleichbleibendem Tempo, nur die Strecke darauf ist eine andere
            predicted = predictMotion(steady, distance / state.speedMps);
        } else {
            // Aus dem Stand: geradeaus anfahren, die Drehrate sagt dann noch nichts
            predicted = steady;
            const LocalPoint direction = headingToUnitVector(state.headingDeg);
            predicted.position.east += direction.east * distance;
            predicted.position.north += direction.north * distance;
        }
        predicted.speedMps = std::max(state.speedMps + state.accelerationMps2 * dtSeconds, 0.0);
        predicted.accelerationMps2 = predicted.speedMps > 0.0 ? state.accelerationMps2 : 0.0;
        return predicted;
    }

    MotionState predicted = state;

    // ETSI-Yawrate ist gegen den Uhrzeigersinn positiv, Heading im Uhrzeigersinn
    const double headingRateRad = -state.yawRateDegPerSec * degToRad;
    const double headingRad = state.headingDeg * degToRad;

    if (std::abs(headingRateRad) < minimumYawRateRadPerSec) {
        const LocalPoint direction = headingToUnitVector(state.headingDeg);
        predicted.position.east += direction.east * state.speedMps * dtSeconds;
        predicted.position.north += direction.north * state.speedMps * dtSeconds;
    } else {
        /*
         * Geschlossene Lösung für Kreisbahn:
         * east(t)  = e0 + v/w * (cos(h0) - cos(h0 + w*t))
         * north(t) = n0 + v/w * (sin(h0 + w*t) - sin(h0))
         */
        const double headingAfterRad = headingRad + headingRateRad * dtSeconds;
        const double radius = state.speedMps / headingRateRad;
        predicted.position.east += radius * (std::cos(headingRad) - std::cos(headingAfterRad));
        predicted.position.north += radius * (std::sin(headingAfterRad) - std::sin(headingRad));
        predicted.headingDeg = normalizeAngleDeg(headingAfterRad / degToRad);
    }

    return predicted;
}

double distanceToObject(const LocalPoint& point, const MotionState& objectMotion, double length, double width)
{
    const LocalPoint forward = headingToUnitVector(objectMotion.headingDeg);
    // Rechts-Vektor: Vorwärtsvektor um 90° im Uhrzeigersinn gedreht
    const LocalPoint right { forward.north, -forward.east };

    const double deltaEast = point.east - objectMotion.position.east;
    const double deltaNorth = point.north - objectMotion.position.north;

    const double longitudinal = deltaEast * forward.east + deltaNorth * forward.north;
    const double lateral = deltaEast * right.east + deltaNorth * right.north;

    // Aufbau: longitudinal in [-length, 0], lateral in [-width/2, width/2]
    const double longitudinalGap = std::max({ -length - longitudinal, 0.0, longitudinal });
    const double lateralGap = std::max(std::abs(lateral) - width / 2.0, 0.0);

    return std::hypot(longitudinalGap, lateralGap);
}

CollisionAssessor::CollisionAssessor(const CollisionParameters& parameters) :
    parameters_(parameters)
{
    parameters_.stepSeconds = std::max(parameters_.stepSeconds, 0.01);
}

template<typename ObjectAt>
CollisionAssessment CollisionAssessor::assessWith(const MotionState& ego, const ObjectState& other, ObjectAt&& objectAt) const
{
    CollisionAssessment assessment;
    assessment.currentDistance = distanceToObject(ego.position, other.motion, other.length, other.width);
    assessment.closestDistance = assessment.currentDistance;

    std::optional<double> firstDangerTime;
    std::optional<double> firstCautionTime;

    const int stepCount = static_cast<int>(std::ceil(parameters_.horizonSeconds / parameters_.stepSeconds));
    for (int iFor1 = 0; iFor1 <= stepCount; ++iFor1) {
        const double timeSeconds = iFor1 * parameters_.stepSeconds;
        const MotionState egoPredicted = predictMotion(ego, timeSeconds);
        const MotionState otherPredicted = objectAt(timeSeconds);
        const double predictedDistance = distanceToObject(egoPredicted.position, otherPredicted, other.length, other.width);

        if (predictedDistance < assessment.closestDistance) {
            assessment.closestDistance = predictedDistance;
            assessment.timeOfClosestApproach = timeSeconds;
        }

        // Nur echte Annäherung zählt – sonst warnt z.B. das Auto neben einem an der Ampel dauerhaft
        const bool isApproaching = assessment.currentDistance - predictedDistance >= parameters_.minimumApproach;
        if (!isApproaching) {
            continue;
        }

        if (!firstDangerTime && predictedDistance <= parameters_.dangerDistance && timeSeconds <= parameters_.dangerTimeSeconds) {
            firstDangerTime = timeSeconds;
        }
        if (!firstCautionTime && predictedDistance <= parameters_.cautionDistance && timeSeconds <= parameters_.cautionTimeSeconds) {
            firstCautionTime = timeSeconds;
        }
    }

    if (firstDangerTime) {
        assessment.level = ThreatLevel::danger;
        assessment.timeToConflict = firstDangerTime;
    } else if (firstCautionTime) {
        assessment.level = ThreatLevel::caution;
        assessment.timeToConflict = firstCautionTime;
    }

    return assessment;
}

CollisionAssessment CollisionAssessor::assess(const MotionState& ego, const ObjectState& other) const
{
    return assessWith(ego, other, [&other](double seconds) { return predictMotion(other.motion, seconds); });
}

CollisionAssessment CollisionAssessor::assessAlongPath(const MotionState& ego, const ObjectState& other,
                                                       const std::vector<LocalPoint>& path) const
{
    if (path.size() < 2) {
        return assess(ego, other);
    }
    return assessWith(ego, other, [&other, &path](double seconds) {
        double remaining = travelledDistance(other.motion.speedMps, other.motion.accelerationMps2, seconds);
        MotionState state = other.motion;
        state.yawRateDegPerSec = 0.0;
        for (std::size_t iFor1 = 0; iFor1 + 1 < path.size(); ++iFor1) {
            const double length = distance(path[iFor1], path[iFor1 + 1]);
            const bool isLast = iFor1 + 2 == path.size();
            if (length <= 0.0 || (remaining > length && !isLast)) {
                remaining -= length;
                continue;
            }
            // Auf diesem Abschnitt – oder dahinter geradeaus weiter
            const double fraction = remaining / length;
            state.position = LocalPoint { path[iFor1].east + (path[iFor1 + 1].east - path[iFor1].east) * fraction,
                                          path[iFor1].north + (path[iFor1 + 1].north - path[iFor1].north) * fraction };
            state.headingDeg = bearingDeg(path[iFor1], path[iFor1 + 1]);
            break;
        }
        return state;
    });
}

} // namespace citsbike
