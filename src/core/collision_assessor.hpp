// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "geo.hpp"
#include <optional>
#include <vector>

namespace citsbike
{

enum class ThreatLevel : int
{
    none = 0,
    caution = 1,
    danger = 2,
};

const char* threatLevelKey(ThreatLevel level);

/**
 * Bewegungszustand in der lokalen Ebene
 */
struct MotionState
{
    LocalPoint position;
    double headingDeg = 0.0;
    double speedMps = 0.0;
    // Positiv = gegen den Uhrzeigersinn (ETSI-Konvention)
    double yawRateDegPerSec = 0.0;
    // Längsbeschleunigung; negativ = bremst (dann endet die Vorausberechnung im Stillstand)
    double accelerationMps2 = 0.0;
};

/**
 * Fremdes Objekt: Referenzpunkt nach ETSI ist die Mitte der Frontseite,
 * der Aufbau erstreckt sich `length` Meter nach hinten.
 */
struct ObjectState
{
    MotionState motion;
    double length = 0.0;
    double width = 0.0;
};

struct CollisionParameters
{
    double horizonSeconds = 6.0;
    double stepSeconds = 0.1;
    double dangerDistance = 3.0;
    double dangerTimeSeconds = 3.0;
    double cautionDistance = 6.0;
    double cautionTimeSeconds = 6.0;
    // Mindestannäherung, damit parallel stehende/fahrende Objekte nicht dauerhaft warnen
    double minimumApproach = 0.5;
};

struct CollisionAssessment
{
    ThreatLevel level = ThreatLevel::none;
    double currentDistance = 0.0;
    double closestDistance = 0.0;
    double timeOfClosestApproach = 0.0;
    // Zeitpunkt, ab dem die Schwelle der gemeldeten Stufe unterschritten wird
    std::optional<double> timeToConflict;
};

/**
 * Prädiziert Ego (Punkt) und Fremdobjekt (orientiertes Rechteck) mit CTRV-Modell
 * über einen festen Horizont und bewertet den minimalen Abstand.
 */
class CollisionAssessor
{
public:
    explicit CollisionAssessor(const CollisionParameters& parameters);

    CollisionAssessment assess(const MotionState& ego, const ObjectState& other) const;

    /**
     * Wie assess(), das Fremdobjekt folgt aber einem vorgegebenen Weg (z.B. dem Ring eines Kreisverkehrs)
     * statt seiner momentanen Drehrate. Tempo und Beschleunigung gelten wie gemeldet.
     *
     * @param path Weg ab der Position des Objekts, mindestens zwei Punkte; hinter dem Ende geht es geradeaus weiter
     */
    CollisionAssessment assessAlongPath(const MotionState& ego, const ObjectState& other, const std::vector<LocalPoint>& path) const;

    const CollisionParameters& parameters() const { return parameters_; }

private:
    template<typename ObjectAt>
    CollisionAssessment assessWith(const MotionState& ego, const ObjectState& other, ObjectAt&& objectAt) const;

    CollisionParameters parameters_;
};

/**
 * Weg, den ein Fahrzeug mit Anfangstempo und gleichbleibender Beschleunigung in der Zeit zurücklegt.
 * Beim Bremsen bleibt es stehen und rollt nicht rückwärts.
 */
double travelledDistance(double speedMps, double accelerationMps2, double seconds);

/**
 * Constant Turn Rate, mit Beschleunigung: Die Bahn (Gerade oder Kreisbogen) bleibt dieselbe wie bei
 * gleichbleibendem Tempo, nur wie weit das Fahrzeug auf ihr kommt, ändert sich.
 *
 * @param state Ausgangszustand
 * @param dtSeconds Prädiktionszeit
 * @return prädizierter Zustand
 */
MotionState predictMotion(const MotionState& state, double dtSeconds);

/**
 * Abstand eines Punkts zum Aufbau eines Objekts
 */
double distanceToObject(const LocalPoint& point, const MotionState& objectMotion, double length, double width);

} // namespace citsbike
