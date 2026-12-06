// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "situation_tracker.hpp"
#include <algorithm>
#include <cmath>

namespace citsbike
{

namespace
{

double secondsBetween(TimePoint from, TimePoint to)
{
    return std::chrono::duration<double>(to - from).count();
}

std::chrono::steady_clock::duration toDuration(double seconds)
{
    return std::chrono::duration_cast<SteadyClock::duration>(std::chrono::duration<double>(seconds));
}

/**
 * Ego-Position mit konstanter Geschwindigkeit auf "jetzt" hochrechnen
 */
EgoState extrapolateEgo(const EgoState& ego, bool egoMoving, TimePoint now, double maxSeconds, double accelerationMps2)
{
    if (!egoMoving || !ego.fixTime) {
        return ego;
    }
    const double ageSeconds = std::clamp(secondsBetween(*ego.fixTime, now), 0.0, maxSeconds);
    if (ageSeconds <= 0.0) {
        return ego;
    }

    MotionState motion;
    motion.headingDeg = *ego.headingDeg;
    motion.speedMps = ego.speedMps;
    motion.yawRateDegPerSec = ego.yawRateDegPerSec.value_or(0.0);
    motion.accelerationMps2 = accelerationMps2;
    const MotionState predicted = predictMotion(motion, ageSeconds);

    EgoState extrapolated = ego;
    extrapolated.speedMps = predicted.speedMps;
    extrapolated.position = LocalProjection(ego.position).unproject(predicted.position);
    extrapolated.headingDeg = std::fmod(std::fmod(predicted.headingDeg, 360.0) + 360.0, 360.0);
    extrapolated.fixTime = now;
    return extrapolated;
}

} // namespace

const char* egoSourceKey(EgoSourceKind source)
{
    switch (source) {
        case EgoSourceKind::gpsd: return "gpsd";
        case EgoSourceKind::phone: return "phone";
        case EgoSourceKind::fixed: return "static";
        case EgoSourceKind::none: break;
    }
    return "none";
}

SituationTracker::SituationTracker(const TrackerParameters& trackerParameters, const CollisionParameters& collisionParameters) :
    parameters_(trackerParameters),
    assessor_(collisionParameters)
{
}

void SituationTracker::updateCam(const CamObservation& observation, TimePoint receptionTime, double latencySeconds)
{
    auto& tracked = objects_[observation.stationId];
    tracked.observation = observation;
    tracked.receptionTime = receptionTime;
    tracked.latencySeconds = std::max(latencySeconds, 0.0);
    if (observation.exteriorLights) {
        tracked.lights = observation.exteriorLights;
        tracked.lightsTime = receptionTime;
    }
}

ThreatLevel SituationTracker::applyParallelTrafficRule(const CollisionAssessment& assessment, const EgoState& ego,
                                                       const ObjectState& object, const CamObservation& observation,
                                                       const ObjectReport& report) const
{
    if (parameters_.parallelToleranceDeg <= 0.0 || !ego.headingDeg || !observation.headingDeg) {
        return assessment.level;
    }
    const double objectHeadingDeg = observation.speedMps ? object.motion.headingDeg : *observation.headingDeg;
    const double headingDifference = std::abs(normalizeAngleDeg(objectHeadingDeg - *ego.headingDeg));
    const bool isParallel = headingDifference <= parameters_.parallelToleranceDeg
        || headingDifference >= 180.0 - parameters_.parallelToleranceDeg;
    if (!isParallel) {
        return assessment.level;
    }

    // Auf welcher Seite des Fahrzeugs ist das Rad? (Rad liegt im Ursprung der Projektion)
    const LocalPoint forward = headingToUnitVector(objectHeadingDeg);
    const LocalPoint toEgo { -object.motion.position.east, -object.motion.position.north };
    const bool egoOnRight = toEgo.east * forward.north - toEgo.north * forward.east > 0.0;

    // Beide Blinker zugleich sind der Warnblinker und keine Abbiegeabsicht
    const bool hazardLights = report.leftIndicator && report.rightIndicator;
    const bool indicatorTowardEgo = !hazardLights && (egoOnRight ? report.rightIndicator : report.leftIndicator);
    /*
     * ETSI: positive Gierrate = Drehung nach links. In einer Kurve drehen alle: Folgt das Fahrzeug nur
     * demselben Bogen wie das Rad (gleiche Krümmung, bei Gegenverkehr gespiegelt), ist das kein Abbiegen.
     * Dafür muss die eigene Drehrate bekannt sein.
     */
    double expectedYawRate = 0.0;
    if (ego.yawRateDegPerSec && ego.speedMps >= parameters_.egoMinSpeedMps && observation.speedMps) {
        const double egoCurvatureDegPerMeter = *ego.yawRateDegPerSec / ego.speedMps;
        const bool sameDirection = headingDifference <= parameters_.parallelToleranceDeg;
        expectedYawRate = (sameDirection ? 1.0 : -1.0) * egoCurvatureDegPerMeter * *observation.speedMps;
    }
    const double yawRate = observation.yawRateDegPerSec.value_or(0.0) - expectedYawRate;
    const bool turningTowardEgo = egoOnRight ? yawRate <= -parameters_.turningYawRateDegPerSec
                                             : yawRate >= parameters_.turningYawRateDegPerSec;

    if (!indicatorTowardEgo && !turningTowardEgo) {
        return ThreatLevel::none;
    }
    if (indicatorTowardEgo && assessment.currentDistance <= parameters_.indicatorWarningDistanceMeters) {
        return std::max(assessment.level, ThreatLevel::caution);
    }
    return assessment.level;
}

void SituationTracker::updateDenm(const DenmObservation& observation, TimePoint receptionTime)
{
    const EventKey key { observation.originatingStationId, observation.sequenceNumber };
    if (observation.isTermination) {
        events_.erase(key);
        return;
    }
    events_[key] = TrackedEvent { observation, receptionTime };
}

void SituationTracker::expire(TimePoint now)
{
    const auto maxObjectAge = toDuration(parameters_.maxObjectAgeSeconds);
    std::erase_if(objects_, [&](const auto& entry) {
        return now - entry.second.receptionTime > maxObjectAge;
    });

    std::erase_if(events_, [&](const auto& entry) {
        const double validity = std::min<double>(entry.second.observation.validityDurationSeconds, parameters_.eventMaxHoldSeconds);
        return secondsBetween(entry.second.receptionTime, now) > validity;
    });
}

CollisionAssessment SituationTracker::assessWithAcceleration(TrackedObject& tracked, const MotionState& ego,
                                                             const ObjectState& object, const std::vector<LocalPoint>& path,
                                                             TimePoint now, bool& yielding)
{
    const CamObservation& observation = tracked.observation;
    // Mit Weg aus der Karte folgt das Fahrzeug der Straße, sonst seiner momentanen Drehrate
    const auto assess = [this, &ego, &path](const ObjectState& state) {
        return path.size() >= 2 ? assessor_.assessAlongPath(ego, state, path) : assessor_.assess(ego, state);
    };
    // Wie bisher: gleichbleibendes Tempo
    const CollisionAssessment steady = assess(object);
    const double acceleration = observation.speedMps
        ? std::clamp(observation.longitudinalAccelerationMps2.value_or(0.0), -parameters_.maxDecelerationMps2, parameters_.maxAccelerationMps2)
        : 0.0;

    const bool brakingNow = acceleration <= -parameters_.brakingThresholdMps2;
    if (!brakingNow) {
        tracked.brakingSince.reset();
    } else if (!tracked.brakingSince) {
        tracked.brakingSince = now;
    }
    const bool brakingConfirmed = tracked.brakingSince
        && secondsBetween(*tracked.brakingSince, now) >= parameters_.brakingConfirmSeconds;

    yielding = false;
    if (acceleration >= parameters_.brakingThresholdMps2) {
        // Beschleunigt auf das Rad zu: die strengere der beiden Bewertungen gilt
        ObjectState accelerating = object;
        accelerating.motion.accelerationMps2 = acceleration;
        const CollisionAssessment faster = assess(accelerating);
        return faster.level > steady.level ? faster : steady;
    }
    if (brakingConfirmed && steady.level != ThreatLevel::none) {
        ObjectState braking = object;
        braking.motion.accelerationMps2 = acceleration;
        const CollisionAssessment slower = assess(braking);
        const double stopSeconds = object.motion.speedMps / -acceleration;
        const bool stopsFirst = stopSeconds <= slower.timeOfClosestApproach || slower.level == ThreatLevel::none;
        if (stopsFirst && slower.closestDistance >= parameters_.yieldClearanceMeters) {
            // Stünde rechtzeitig: Hinweis statt Alarm
            yielding = true;
            return steady;
        }
        return slower.level < steady.level ? slower : steady;
    }
    // Hat für das Rad gebremst und steht jetzt: bleibt ein Hinweis, bis es wieder anfährt
    const bool standing = object.motion.speedMps < parameters_.standingSpeedMps && !observation.gasPedal;
    yielding = tracked.yielding && standing && steady.level != ThreatLevel::none;
    return steady;
}

CollisionAssessment SituationTracker::assessWithEgoAcceleration(TrackedObject& tracked, const MotionState& ego,
                                                                double egoAccelerationMps2, const ObjectState& object,
                                                                const std::vector<LocalPoint>& path, TimePoint now, bool& yielding)
{
    bool steadyYielding = false;
    const CollisionAssessment steady = assessWithAcceleration(tracked, ego, object, path, now, steadyYielding);
    const bool accelerating = egoAccelerationMps2 >= parameters_.egoAccelerationThresholdMps2;
    const bool braking = egoAccelerationMps2 <= -parameters_.egoBrakingThresholdMps2;
    yielding = steadyYielding;
    if (!accelerating && !braking) {
        return steady;
    }

    MotionState changed = ego;
    changed.accelerationMps2 = egoAccelerationMps2;
    bool changedYielding = false;
    const CollisionAssessment withEgo = assessWithAcceleration(tracked, changed, object, path, now, changedYielding);
    // Die strengere Bewertung gilt immer – auch beim Bremsen (wer bremst, kann von hinten erwischt werden)
    const bool stricter = withEgo.level > steady.level;
    const bool milderAllowed = braking && withEgo.level < steady.level && tracked.heldLevel == ThreatLevel::none
        && steady.level != ThreatLevel::danger;
    if (stricter || milderAllowed) {
        yielding = changedYielding;
        return withEgo;
    }
    return steady;
}

bool SituationTracker::isWideOncoming(const TrackedObject& tracked, const EgoState& ego, const ObjectReport& report,
                                      double objectHeadingDeg, double objectSpeedMps) const
{
    // Nur eine selbst gemeldete Breite zählt – die Vorgabe für Fahrzeuge ohne Angabe sagt nichts
    const std::optional<double>& width = tracked.observation.widthMeters;
    if (!width || *width < parameters_.wideVehicleMinWidthMeters || !ego.headingDeg || !report.relativeBearingDeg
        || !report.distanceMeters) {
        return false;
    }
    const bool oncoming = std::abs(normalizeAngleDeg(objectHeadingDeg - *ego.headingDeg - 180.0))
        <= parameters_.wideOncomingHeadingToleranceDeg;
    const bool ahead = std::abs(*report.relativeBearingDeg) <= parameters_.wideOncomingAheadDeg;
    if (!oncoming || !ahead || *report.distanceMeters > parameters_.wideOncomingRangeMeters
        || objectSpeedMps < parameters_.wideOncomingMinSpeedMps) {
        return false;
    }
    /*
     * Einmal erkannt, gilt es ohne neue Kartenabfrage weiter, solange es entgegenkommt: Die Zuordnung zur Karte
     * schwankt mit dem GNSS, und der Hinweis soll nicht mehrfach kommen. Wer vorbei ist, liegt nicht mehr voraus.
     */
    if (tracked.wideOncoming) {
        return true;
    }
    return egoAgainstOneway_ && contraflow_
        && contraflow_->oncomingOnSameOneway(ego.position, *ego.headingDeg, report.position, objectHeadingDeg);
}

ObjectReport SituationTracker::evaluateObject(TrackedObject& tracked, const EgoState& ego, bool egoMoving,
                                              const LocalProjection* projection, TimePoint now)
{
    const CamObservation& observation = tracked.observation;

    ObjectReport report;
    report.stationId = observation.stationId;
    report.stationType = observation.stationType;
    report.headingDeg = observation.headingDeg;
    report.speedMps = observation.speedMps;
    report.lightBarActive = observation.lightBarActive;
    report.sirenActive = observation.sirenActive;
    report.accelerationMps2 = observation.longitudinalAccelerationMps2;
    report.brakePedal = observation.brakePedal;
    report.gasPedal = observation.gasPedal;
    report.reversing = observation.reversing.value_or(false);
    if (tracked.lights && secondsBetween(tracked.lightsTime, now) <= parameters_.lightsHoldSeconds) {
        report.leftIndicator = tracked.lights->leftTurnSignal;
        report.rightIndicator = tracked.lights->rightTurnSignal;
    }
    report.ageSeconds = secondsBetween(tracked.receptionTime, now) + tracked.latencySeconds;
    report.position = observation.position;

    if (!projection) {
        return report;
    }

    // Objekt bis "jetzt" extrapolieren; ohne Kurs keine Bewegung annehmen
    ObjectState objectState;
    objectState.motion.position = projection->project(observation.position);
    if (observation.headingDeg && observation.speedMps) {
        objectState.motion.headingDeg = *observation.headingDeg;
        objectState.motion.speedMps = *observation.speedMps;
        objectState.motion.yawRateDegPerSec = observation.yawRateDegPerSec.value_or(0.0);
        objectState.motion = predictMotion(objectState.motion, report.ageSeconds);
        report.position = projection->unproject(objectState.motion.position);
    }

    const VehicleDimensions fallbackDimensions = defaultDimensions(observation.stationType);
    objectState.length = observation.lengthMeters.value_or(fallbackDimensions.length);
    objectState.width = observation.widthMeters.value_or(fallbackDimensions.width);
    report.lengthMeters = observation.lengthMeters;
    report.widthMeters = observation.widthMeters;

    const double egoAcceleration = std::clamp(ego.accelerationMps2.value_or(0.0), -parameters_.egoMaxDecelerationMps2,
                                              parameters_.egoMaxAccelerationMps2);
    // Anfahren aus dem Stand: noch zu langsam für einen Kurs aus dem GNSS, der Kurs aus der Sensorfusion gilt aber
    const bool egoStarting = !egoMoving && ego.hasFix && ego.headingDeg && egoAcceleration >= parameters_.egoStartAccelerationMps2;
    MotionState egoMotion;
    if (egoMoving || egoStarting) {
        egoMotion.headingDeg = *ego.headingDeg;
        egoMotion.speedMps = ego.speedMps;
        // Mit bekannter Drehrate wird die eigene Bahn als Bogen vorausgerechnet statt als Gerade (im Stand ist sie Rauschen)
        egoMotion.yawRateDegPerSec = egoMoving ? ego.yawRateDegPerSec.value_or(0.0) : 0.0;
    }

    const LocalPoint objectPosition = objectState.motion.position;
    report.distanceMeters = distance(egoMotion.position, objectPosition);
    report.bearingDeg = bearingDeg(egoMotion.position, objectPosition);
    if (ego.headingDeg) {
        report.relativeBearingDeg = normalizeAngleDeg(*report.bearingDeg - *ego.headingDeg);
    }

    // RSUs bewegen sich nicht und sind kein Kollisionspartner
    if (observation.stationType == StationType::roadSideUnit) {
        return report;
    }

    tracked.wideOncoming = observation.headingDeg
        && isWideOncoming(tracked, ego, report, objectState.motion.headingDeg, objectState.motion.speedMps);
    report.wideOncoming = tracked.wideOncoming;

    // Im Kreisverkehr sagt die Drehrate nur "fährt im Kreis" – die Karte und der Blinker wissen mehr
    std::vector<LocalPoint> predictedPath;
    if (pathPredictor_ && observation.headingDeg && objectState.motion.speedMps >= parameters_.pathPredictionMinSpeedMps) {
        const double length = objectState.motion.speedMps * assessor_.parameters().horizonSeconds
            + 0.5 * parameters_.maxAccelerationMps2 * assessor_.parameters().horizonSeconds;
        if (const auto geoPath = pathPredictor_->predictedPath(report.position, objectState.motion.headingDeg,
                                                               report.leftIndicator, report.rightIndicator, length)) {
            for (const GeoPosition& point : *geoPath) {
                predictedPath.push_back(projection->project(point));
            }
            if (predictedPath.size() >= 2) {
                // Der Kartenweg ist die Straßenmitte: um den Versatz des Fahrzeugs dazu verschieben
                const LocalPoint offset { objectPosition.east - predictedPath.front().east,
                                          objectPosition.north - predictedPath.front().north };
                for (LocalPoint& point : predictedPath) {
                    point.east += offset.east;
                    point.north += offset.north;
                }
            }
        }
    }

    bool yielding = false;
    const CollisionAssessment assessment = egoMoving || egoStarting
        ? assessWithEgoAcceleration(tracked, egoMotion, egoAcceleration, objectState, predictedPath, now, yielding)
        : assessWithAcceleration(tracked, egoMotion, objectState, predictedPath, now, yielding);
    report.closestDistance = assessment.closestDistance;
    ThreatLevel level = applyParallelTrafficRule(assessment, ego, objectState, observation, report);
    // Brücke oder Unterführung: Der Weg des Fahrzeugs kreuzt den eigenen laut Karte auf einer anderen Ebene
    if (level != ThreatLevel::none && gradeSeparation_ && ego.headingDeg && observation.headingDeg
        && gradeSeparation_->gradeSeparated(ego.position, *ego.headingDeg, report.position, objectState.motion.headingDeg)) {
        level = ThreatLevel::none;
    }
    /*
     * Radweg neben der Fahrbahn: Wer in gleicher Richtung der Fahrbahn folgt, kommt dem Rad nicht in die Quere –
     * auch wenn die Vorausberechnung in einer Kurve etwas anderes sagt. Mit Blinker (auch Warnblinker) gilt das
     * nicht: Abbieger über den Radweg sind genau der Fall, vor dem gewarnt werden muss.
     */
    if (level != ThreatLevel::none && egoOnCycleTrack_ && ego.headingDeg && observation.headingDeg
        && !report.leftIndicator && !report.rightIndicator
        && std::abs(normalizeAngleDeg(objectState.motion.headingDeg - *ego.headingDeg)) <= parameters_.cycleTrackSameDirectionDeg
        && cycleTrack_->passesOnCarriageway(ego.position, *ego.headingDeg, report.position, objectState.motion.headingDeg)) {
        level = ThreatLevel::none;
    }
    // Die Zeit bis zum Konflikt gehört zur Stufe der Vorausberechnung – nur melden, wenn die auch gilt
    if (level == assessment.level) {
        report.timeToConflict = assessment.timeToConflict;
    }

    yielding = yielding && level != ThreatLevel::none;
    // Innerhalb einer Warnphase bleibt "bremst für das Rad" stehen, bis es wirklich gefährlich wird – sonst wechselte
    // die Ansage mit jedem kurzen Lösen der Bremse und beim Anhalten
    if (!yielding && tracked.yielding && tracked.heldLevel != ThreatLevel::none && level != ThreatLevel::danger) {
        yielding = true;
    }
    if (yielding && level != ThreatLevel::none) {
        level = std::min(level, ThreatLevel::caution);
        if (!tracked.yielding) {
            // Der Alarm soll sofort dem Hinweis weichen, nicht erst nach der Haltezeit
            tracked.heldLevel = level;
        }
    }

    // Kommt das Fahrzeug weiter näher? (mit kurzer Nachlaufzeit, damit Messrauschen nicht entscheidet)
    if (tracked.lastDistanceTime) {
        const double elapsed = secondsBetween(*tracked.lastDistanceTime, now);
        if (elapsed > 0.0 && (tracked.lastDistance - assessment.currentDistance) / elapsed >= parameters_.closingSpeedMps) {
            tracked.closingUntil = now + toDuration(parameters_.closingHoldSeconds);
        }
    }
    tracked.lastDistance = assessment.currentDistance;
    tracked.lastDistanceTime = now;
    // Kennt die Karte den Weg des Fahrzeugs (Kreisverkehr), ist die Vorausberechnung verlässlich und wird nicht gehalten
    const bool stillClosing = predictedPath.size() < 2 && now < tracked.closingUntil
        && assessment.currentDistance <= parameters_.stickyRangeMeters;

    // Hysterese: höhere Stufe sofort, niedrigere erst nach Haltezeit
    if (level >= tracked.heldLevel) {
        tracked.heldLevel = level;
        if (level != ThreatLevel::none) {
            tracked.heldUntil = now + toDuration(parameters_.holdTimeSeconds);
        }
    } else if (now >= tracked.heldUntil) {
        /*
         * Eine begonnene Warnung endet nicht, solange das Fahrzeug nah ist und weiter näher kommt: Die
         * Vorausberechnung schwankt in Kurven und Kreisverkehren, die Annäherung nicht. Mehr als "Vorsicht"
         * wird so aber nicht gehalten.
         */
        tracked.heldLevel = stillClosing ? std::max(level, std::min(tracked.heldLevel, ThreatLevel::caution)) : level;
    }
    if (tracked.heldLevel == ThreatLevel::none) {
        yielding = false;
    }
    tracked.yielding = yielding;
    report.level = tracked.heldLevel;
    report.yielding = yielding;

    // Nur für warnende Fahrzeuge: Das Lagebild zeichnet den Weg ausschließlich dort (Declutter-Mode)
    if (report.level != ThreatLevel::none && predictedPath.size() >= 2) {
        report.predictedPath.reserve(predictedPath.size());
        for (const LocalPoint& point : predictedPath) {
            report.predictedPath.push_back({ point.east - objectPosition.east, point.north - objectPosition.north });
        }
    }

    return report;
}

SituationSnapshot SituationTracker::evaluate(const EgoState& ego, TimePoint now)
{
    expire(now);

    SituationSnapshot snapshot;
    snapshot.egoMoving = ego.hasFix && ego.headingDeg && ego.speedMps >= parameters_.egoMinSpeedMps;
    snapshot.ego = extrapolateEgo(ego, snapshot.egoMoving, now, parameters_.maxEgoExtrapolationSeconds,
                                  std::clamp(ego.accelerationMps2.value_or(0.0), -parameters_.egoMaxDecelerationMps2,
                                             parameters_.egoMaxAccelerationMps2));
    egoOnCycleTrack_ = cycleTrack_ && snapshot.ego.hasFix && snapshot.ego.headingDeg
        && cycleTrack_->onCycleTrack(snapshot.ego.position, *snapshot.ego.headingDeg);
    snapshot.egoOnCycleTrack = egoOnCycleTrack_;
    // Auf dem Radweg neben einer Einbahnstraße teilt man sich die Fahrbahn nicht mit dem Gegenverkehr
    egoAgainstOneway_ = contraflow_ && snapshot.egoMoving && !egoOnCycleTrack_
        && contraflow_->againstOneway(snapshot.ego.position, *snapshot.ego.headingDeg);
    snapshot.egoAgainstOneway = egoAgainstOneway_;

    std::optional<LocalProjection> projection;
    if (snapshot.ego.hasFix) {
        projection.emplace(snapshot.ego.position);
    }
    const LocalProjection* projectionPointer = projection ? &*projection : nullptr;

    for (auto& [stationId, tracked] : objects_) {
        ObjectReport report = evaluateObject(tracked, snapshot.ego, snapshot.egoMoving, projectionPointer, now);
        if (report.distanceMeters && *report.distanceMeters > parameters_.objectMaxRangeMeters && report.level == ThreatLevel::none) {
            continue;
        }
        snapshot.highestLevel = std::max(snapshot.highestLevel, report.level);
        snapshot.objects.push_back(report);
    }

    std::sort(snapshot.objects.begin(), snapshot.objects.end(), [](const ObjectReport& a, const ObjectReport& b) {
        if (a.level != b.level) {
            return a.level > b.level;
        }
        return a.distanceMeters.value_or(1e9) < b.distanceMeters.value_or(1e9);
    });

    for (const auto& [key, tracked] : events_) {
        EventReport report;
        report.originatingStationId = tracked.observation.originatingStationId;
        report.sequenceNumber = tracked.observation.sequenceNumber;
        report.stationType = tracked.observation.stationType;
        report.causeCode = tracked.observation.causeCode;
        report.subCauseCode = tracked.observation.subCauseCode;
        report.position = tracked.observation.eventPosition;
        report.ageSeconds = secondsBetween(tracked.receptionTime, now);

        if (projectionPointer) {
            const LocalPoint eventPoint = projectionPointer->project(report.position);
            const LocalPoint egoPoint {};
            report.distanceMeters = distance(egoPoint, eventPoint);
            if (*report.distanceMeters > parameters_.eventMaxRangeMeters) {
                continue;
            }
            report.bearingDeg = bearingDeg(egoPoint, eventPoint);
            if (snapshot.ego.headingDeg) {
                report.relativeBearingDeg = normalizeAngleDeg(*report.bearingDeg - *snapshot.ego.headingDeg);
            }
        }
        snapshot.events.push_back(report);
    }

    std::sort(snapshot.events.begin(), snapshot.events.end(), [](const EventReport& a, const EventReport& b) {
        return a.distanceMeters.value_or(1e9) < b.distanceMeters.value_or(1e9);
    });

    return snapshot;
}

} // namespace citsbike
