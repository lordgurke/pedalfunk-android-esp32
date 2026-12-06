// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "collision_assessor.hpp"
#include <gtest/gtest.h>

using namespace citsbike;

namespace
{

ObjectState car(LocalPoint position, double headingDeg, double speedMps)
{
    ObjectState object;
    object.motion.position = position;
    object.motion.headingDeg = headingDeg;
    object.motion.speedMps = speedMps;
    object.length = 4.6;
    object.width = 1.85;
    return object;
}

MotionState bike(LocalPoint position, double headingDeg, double speedMps)
{
    MotionState state;
    state.position = position;
    state.headingDeg = headingDeg;
    state.speedMps = speedMps;
    return state;
}

} // namespace

TEST(CollisionAssessor, StraightMotionWithoutYawRate)
{
    const MotionState predicted = predictMotion(bike({ 0.0, 0.0 }, 90.0, 10.0), 2.0);
    EXPECT_NEAR(predicted.position.east, 20.0, 1e-9);
    EXPECT_NEAR(predicted.position.north, 0.0, 1e-9);
}

TEST(CollisionAssessor, PositiveYawRateTurnsLeft)
{
    // Nach Norden, 90°/s nach links (ETSI: positiv = gegen Uhrzeigersinn) -> nach 1 s Richtung Westen
    MotionState state = bike({ 0.0, 0.0 }, 0.0, 10.0);
    state.yawRateDegPerSec = 90.0;
    const MotionState predicted = predictMotion(state, 1.0);
    EXPECT_NEAR(predicted.headingDeg, -90.0, 1e-6);
    EXPECT_LT(predicted.position.east, 0.0);
    EXPECT_GT(predicted.position.north, 0.0);
}

TEST(CollisionAssessor, DistanceToObjectUsesFrontReferencePoint)
{
    // Auto nach Norden, Front bei (0,0) -> Aufbau reicht bis north = -4.6
    MotionState motion;
    motion.headingDeg = 0.0;
    EXPECT_NEAR(distanceToObject({ 0.0, 2.0 }, motion, 4.6, 1.8), 2.0, 1e-9);
    EXPECT_NEAR(distanceToObject({ 0.0, -2.0 }, motion, 4.6, 1.8), 0.0, 1e-9);
    EXPECT_NEAR(distanceToObject({ 0.0, -6.6 }, motion, 4.6, 1.8), 2.0, 1e-9);
    EXPECT_NEAR(distanceToObject({ 3.9, -2.0 }, motion, 4.6, 1.8), 3.0, 1e-9);
}

TEST(CollisionAssessor, CrossingCarIsDanger)
{
    const CollisionAssessor assessor({});
    // Rad fährt nach Norden mit 5 m/s, Auto kommt von links (Westen) mit 14 m/s, beide treffen sich bei t=2 s
    const auto assessment = assessor.assess(bike({ 0.0, -10.0 }, 0.0, 5.0), car({ -28.0, 0.0 }, 90.0, 14.0));
    EXPECT_EQ(assessment.level, ThreatLevel::danger);
    ASSERT_TRUE(assessment.timeToConflict.has_value());
    EXPECT_LT(*assessment.timeToConflict, 2.5);
}

TEST(CollisionAssessor, CarOnParallelRoadIsNoThreat)
{
    const CollisionAssessor assessor({});
    const auto assessment = assessor.assess(bike({ 0.0, 0.0 }, 0.0, 5.0), car({ 20.0, 60.0 }, 180.0, 14.0));
    EXPECT_EQ(assessment.level, ThreatLevel::none);
    EXPECT_GT(assessment.closestDistance, 15.0);
}

TEST(CollisionAssessor, RecedingCarIsNoThreat)
{
    const CollisionAssessor assessor({});
    const auto assessment = assessor.assess(bike({ 0.0, 0.0 }, 0.0, 5.0), car({ 0.0, -8.0 }, 180.0, 14.0));
    EXPECT_EQ(assessment.level, ThreatLevel::none);
}

TEST(CollisionAssessor, CarStandingNextToWaitingBikeIsNoThreat)
{
    const CollisionAssessor assessor({});
    const auto assessment = assessor.assess(bike({ 0.0, 0.0 }, 0.0, 0.0), car({ 1.5, 2.0 }, 0.0, 0.0));
    EXPECT_EQ(assessment.level, ThreatLevel::none);
}

TEST(CollisionAssessor, CloseOvertakingIsWarned)
{
    const CollisionAssessor assessor({});
    // Auto überholt mit 1,2 m Seitenabstand (Kante), Rad fährt 5 m/s
    const auto assessment = assessor.assess(bike({ 0.0, 0.0 }, 0.0, 5.0), car({ 2.125, -25.0 }, 0.0, 14.0));
    EXPECT_EQ(assessment.level, ThreatLevel::danger);
}

TEST(CollisionAssessor, FarAwayConflictIsOnlyCaution)
{
    const CollisionAssessor assessor({});
    // Treffpunkt erst nach ~5 s -> jenseits danger-time (3 s), innerhalb caution-time (6 s)
    const auto assessment = assessor.assess(bike({ 0.0, -25.0 }, 0.0, 5.0), car({ -70.0, 0.0 }, 90.0, 14.0));
    EXPECT_EQ(assessment.level, ThreatLevel::caution);
}

TEST(CollisionAssessor, BrakingVehicleStopsInPrediction)
{
    // 10 m/s, bremst mit 2,5 m/s²: steht nach 4 s und 20 m
    EXPECT_DOUBLE_EQ(travelledDistance(10.0, -2.5, 2.0), 15.0);
    EXPECT_DOUBLE_EQ(travelledDistance(10.0, -2.5, 4.0), 20.0);
    EXPECT_DOUBLE_EQ(travelledDistance(10.0, -2.5, 30.0), 20.0);
    EXPECT_DOUBLE_EQ(travelledDistance(10.0, 0.0, 3.0), 30.0);
    EXPECT_DOUBLE_EQ(travelledDistance(0.0, 2.0, 3.0), 9.0);

    MotionState braking;
    braking.headingDeg = 90.0;
    braking.speedMps = 10.0;
    braking.accelerationMps2 = -2.5;
    const MotionState later = predictMotion(braking, 10.0);
    EXPECT_NEAR(later.position.east, 20.0, 1e-9);
    EXPECT_NEAR(later.position.north, 0.0, 1e-9);
    EXPECT_DOUBLE_EQ(later.speedMps, 0.0);
    // Steht – und rollt danach nicht rückwärts
    EXPECT_NEAR(predictMotion(later, 5.0).position.east, 20.0, 1e-9);
}

TEST(CollisionAssessor, AcceleratingFromStandstillAndAlongACurve)
{
    MotionState starting;
    starting.headingDeg = 0.0;
    starting.accelerationMps2 = 2.0;
    EXPECT_NEAR(predictMotion(starting, 3.0).position.north, 9.0, 1e-9);
    EXPECT_DOUBLE_EQ(predictMotion(starting, 3.0).speedMps, 6.0);

    // Auf dem Kreisbogen bleibt die Bahn dieselbe, das bremsende Fahrzeug kommt nur weniger weit
    MotionState turning;
    turning.speedMps = 10.0;
    turning.yawRateDegPerSec = 20.0;
    MotionState turningAndBraking = turning;
    turningAndBraking.accelerationMps2 = -2.5;
    // 15 m Weg: bremsend nach 2 s, mit gleichbleibendem Tempo nach 1,5 s
    const MotionState braked = predictMotion(turningAndBraking, 2.0);
    const MotionState steady = predictMotion(turning, 1.5);
    EXPECT_NEAR(braked.position.east, steady.position.east, 1e-9);
    EXPECT_NEAR(braked.position.north, steady.position.north, 1e-9);
    EXPECT_NEAR(braked.headingDeg, steady.headingDeg, 1e-9);
}

TEST(CollisionAssessor, BrakingRemovesAConflictThatSteadySpeedWouldHave)
{
    const CollisionAssessor assessor { CollisionParameters {} };
    MotionState ego;
    ego.speedMps = 5.0;
    // Von links, wäre in 3 s gleichzeitig mit dem Rad an derselben Stelle
    ObjectState car;
    car.motion.position = { -24.0, 15.0 };
    car.motion.headingDeg = 90.0;
    car.motion.speedMps = 8.0;
    car.length = 4.6;
    car.width = 1.85;
    EXPECT_EQ(assessor.assess(ego, car).level, ThreatLevel::danger);

    // Bremst mit 2,5 m/s²: steht 11 m vor dem Weg des Rads
    car.motion.accelerationMps2 = -2.5;
    EXPECT_EQ(assessor.assess(ego, car).level, ThreatLevel::none);
    // Zu schwach gebremst: reicht nicht
    car.motion.accelerationMps2 = -0.5;
    EXPECT_NE(assessor.assess(ego, car).level, ThreatLevel::none);
}

TEST(CollisionAssessor, ObjectFollowsAGivenPathInsteadOfItsYawRate)
{
    const CollisionAssessor assessor { CollisionParameters {} };
    MotionState ego;
    ego.speedMps = 5.0;
    // Auto 20 m westlich und 15 m nördlich, fährt nach Osten auf den Weg des Rads zu
    ObjectState car;
    car.motion.position = { -20.0, 15.0 };
    car.motion.headingDeg = 90.0;
    car.motion.speedMps = 7.0;
    car.length = 4.6;
    car.width = 1.85;
    EXPECT_NE(assessor.assess(ego, car).level, ThreatLevel::none);

    // Laut Karte biegt die Straße vorher nach Norden ab: kein Konflikt
    const std::vector<LocalPoint> turnsAway { { -20.0, 15.0 }, { -12.0, 15.0 }, { -12.0, 80.0 } };
    EXPECT_EQ(assessor.assessAlongPath(ego, car, turnsAway).level, ThreatLevel::none);
    // … oder sie führt genau über den Weg des Rads
    const std::vector<LocalPoint> crosses { { -20.0, 15.0 }, { 30.0, 15.0 } };
    EXPECT_NE(assessor.assessAlongPath(ego, car, crosses).level, ThreatLevel::none);
    // Hinter dem Ende des Wegs geht es geradeaus weiter
    const std::vector<LocalPoint> shortPath { { -20.0, 15.0 }, { -18.0, 15.0 } };
    EXPECT_NE(assessor.assessAlongPath(ego, car, shortPath).level, ThreatLevel::none);
    // Bremsen gilt auch entlang des Wegs
    car.motion.accelerationMps2 = -3.0;
    EXPECT_EQ(assessor.assessAlongPath(ego, car, crosses).level, ThreatLevel::none);
}
