// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "situation_tracker.hpp"
#include <gtest/gtest.h>

using namespace citsbike;
using namespace std::chrono_literals;

namespace
{

const GeoPosition egoPosition { 52.5163, 13.3777 };

CamObservation camAt(std::uint32_t stationId, LocalPoint offset, double headingDeg, double speedMps)
{
    const LocalProjection projection(egoPosition);
    CamObservation cam;
    cam.stationId = stationId;
    cam.stationType = StationType::passengerCar;
    cam.position = projection.unproject(offset);
    cam.headingDeg = headingDeg;
    cam.speedMps = speedMps;
    return cam;
}

EgoState movingEgo()
{
    EgoState ego;
    ego.hasFix = true;
    ego.position = egoPosition;
    ego.speedMps = 5.0;
    ego.headingDeg = 0.0;
    return ego;
}

} // namespace

TEST(SituationTracker, ReportsCrossingCarFromTheLeftAsDanger)
{
    SituationTracker tracker({}, {});
    const TimePoint now {};
    tracker.updateCam(camAt(1, { -20.0, 8.0 }, 90.0, 14.0), now);

    const auto snapshot = tracker.evaluate(movingEgo(), now);
    ASSERT_EQ(snapshot.objects.size(), 1u);
    EXPECT_EQ(snapshot.highestLevel, ThreatLevel::danger);
    ASSERT_TRUE(snapshot.objects.front().relativeBearingDeg.has_value());
    EXPECT_LT(*snapshot.objects.front().relativeBearingDeg, 0.0);
}

TEST(SituationTracker, ExpiresStaleObjects)
{
    TrackerParameters parameters;
    parameters.maxObjectAgeSeconds = 1.0;
    SituationTracker tracker(parameters, {});
    const TimePoint start {};
    tracker.updateCam(camAt(1, { 50.0, 50.0 }, 0.0, 0.0), start);

    EXPECT_EQ(tracker.evaluate(movingEgo(), start + 500ms).objects.size(), 1u);
    EXPECT_EQ(tracker.evaluate(movingEgo(), start + 1500ms).objects.size(), 0u);
}

TEST(SituationTracker, HoldsWarningLevelForHoldTime)
{
    TrackerParameters parameters;
    parameters.holdTimeSeconds = 1.0;
    parameters.maxObjectAgeSeconds = 10.0;
    SituationTracker tracker(parameters, {});
    const TimePoint start {};

    tracker.updateCam(camAt(1, { -20.0, 8.0 }, 90.0, 14.0), start);
    EXPECT_EQ(tracker.evaluate(movingEgo(), start).highestLevel, ThreatLevel::danger);

    // Auto ist jetzt harmlos weit weg – Stufe bleibt bis zum Ende der Haltezeit
    tracker.updateCam(camAt(1, { 200.0, 200.0 }, 90.0, 14.0), start + 100ms);
    EXPECT_EQ(tracker.evaluate(movingEgo(), start + 500ms).highestLevel, ThreatLevel::danger);
    EXPECT_EQ(tracker.evaluate(movingEgo(), start + 1200ms).highestLevel, ThreatLevel::none);
}

TEST(SituationTracker, WithoutFixNoAssessment)
{
    SituationTracker tracker({}, {});
    const TimePoint now {};
    tracker.updateCam(camAt(1, { -20.0, 8.0 }, 90.0, 14.0), now);

    const auto snapshot = tracker.evaluate(EgoState {}, now);
    ASSERT_EQ(snapshot.objects.size(), 1u);
    EXPECT_FALSE(snapshot.objects.front().distanceMeters.has_value());
    EXPECT_EQ(snapshot.highestLevel, ThreatLevel::none);
}

TEST(SituationTracker, ExtrapolatesEgoPositionToNow)
{
    SituationTracker tracker({}, {});
    const TimePoint fixTime {};
    EgoState ego = movingEgo();
    ego.fixTime = fixTime;

    // 1 s alter Fix, 5 m/s nach Norden -> 5 m weiter
    const auto snapshot = tracker.evaluate(ego, fixTime + 1s);
    const LocalPoint shifted = LocalProjection(egoPosition).project(snapshot.ego.position);
    EXPECT_NEAR(shifted.north, 5.0, 0.01);
    EXPECT_NEAR(shifted.east, 0.0, 0.01);
}

TEST(SituationTracker, EgoExtrapolationIsCapped)
{
    TrackerParameters parameters;
    parameters.maxEgoExtrapolationSeconds = 2.0;
    SituationTracker tracker(parameters, {});
    EgoState ego = movingEgo();
    ego.fixTime = TimePoint {};

    const auto snapshot = tracker.evaluate(ego, TimePoint {} + 10s);
    const LocalPoint shifted = LocalProjection(egoPosition).project(snapshot.ego.position);
    EXPECT_NEAR(shifted.north, 10.0, 0.01);
}

TEST(SituationTracker, StandingEgoIsNotExtrapolated)
{
    SituationTracker tracker({}, {});
    EgoState ego = movingEgo();
    ego.speedMps = 0.2;
    ego.fixTime = TimePoint {};

    const auto snapshot = tracker.evaluate(ego, TimePoint {} + 1s);
    EXPECT_DOUBLE_EQ(snapshot.ego.position.latitudeDeg, egoPosition.latitudeDeg);
}

TEST(SituationTracker, DenmTerminationRemovesEvent)
{
    SituationTracker tracker({}, {});
    const TimePoint now {};
    DenmObservation denm;
    denm.originatingStationId = 7;
    denm.sequenceNumber = 1;
    denm.eventPosition = egoPosition;
    denm.causeCode = 3;
    tracker.updateDenm(denm, now);
    EXPECT_EQ(tracker.evaluate(movingEgo(), now).events.size(), 1u);

    denm.isTermination = true;
    tracker.updateDenm(denm, now);
    EXPECT_EQ(tracker.evaluate(movingEgo(), now).events.size(), 0u);
}

namespace
{

// Auto 2 m links neben der Radspur, 25 m dahinter, gleiche Richtung, deutlich schneller
CamObservation overtakingCar()
{
    return camAt(7, { -3.0, -25.0 }, 0.0, 14.0);
}

ExteriorLights indicators(bool left, bool right)
{
    return ExteriorLights { left, right, false };
}

} // namespace

TEST(SituationTrackerParallel, OvertakingCarDoesNotWarn)
{
    SituationTracker tracker({}, {});
    const TimePoint now {};
    tracker.updateCam(overtakingCar(), now);
    const auto snapshot = tracker.evaluate(movingEgo(), now);
    ASSERT_EQ(snapshot.objects.size(), 1u);
    EXPECT_EQ(snapshot.objects.front().level, ThreatLevel::none);
    EXPECT_FALSE(snapshot.objects.front().timeToConflict.has_value());
}

TEST(SituationTrackerParallel, RuleCanBeSwitchedOff)
{
    TrackerParameters parameters;
    parameters.parallelToleranceDeg = 0.0;
    SituationTracker tracker(parameters, {});
    const TimePoint now {};
    tracker.updateCam(overtakingCar(), now);
    EXPECT_EQ(tracker.evaluate(movingEgo(), now).highestLevel, ThreatLevel::danger);
}

TEST(SituationTrackerParallel, OvertakingCarWithIndicatorTowardBikeWarns)
{
    SituationTracker tracker({}, {});
    const TimePoint now {};
    CamObservation car = overtakingCar();
    // Rad ist rechts vom Auto: Blinker rechts = Abbiegen über die Radspur
    car.exteriorLights = indicators(false, true);
    tracker.updateCam(car, now);
    const auto snapshot = tracker.evaluate(movingEgo(), now);
    EXPECT_EQ(snapshot.highestLevel, ThreatLevel::danger);
    EXPECT_TRUE(snapshot.objects.front().rightIndicator);
}

TEST(SituationTrackerParallel, IndicatorAwayFromBikeAndHazardLightsDoNotWarn)
{
    const TimePoint now {};
    for (const ExteriorLights& lights : { indicators(true, false), indicators(true, true) }) {
        SituationTracker tracker({}, {});
        CamObservation car = overtakingCar();
        car.exteriorLights = lights;
        tracker.updateCam(car, now);
        EXPECT_EQ(tracker.evaluate(movingEgo(), now).highestLevel, ThreatLevel::none);
    }
}

TEST(SituationTrackerParallel, CarAlongsideWithIndicatorIsCaution)
{
    SituationTracker tracker({}, {});
    const TimePoint now {};
    // Gleich schnell schräg vor dem Rad: keine Annäherung, aber Blinker rechts
    CamObservation car = camAt(7, { -3.0, 8.0 }, 0.0, 5.0);
    car.exteriorLights = indicators(false, true);
    tracker.updateCam(car, now);
    EXPECT_EQ(tracker.evaluate(movingEgo(), now).highestLevel, ThreatLevel::caution);

    // Dasselbe weit voraus: kein Hinweis
    SituationTracker farTracker({}, {});
    CamObservation farCar = camAt(8, { -3.0, 60.0 }, 0.0, 5.0);
    farCar.exteriorLights = indicators(false, true);
    farTracker.updateCam(farCar, now);
    EXPECT_EQ(farTracker.evaluate(movingEgo(), now).highestLevel, ThreatLevel::none);
}

TEST(SituationTrackerParallel, CarTurningIntoBikePathWarnsWithoutIndicator)
{
    SituationTracker tracker({}, {});
    const TimePoint now {};
    // Links neben dem Rad, etwas voraus, dreht nach rechts ein (negative Gierrate)
    CamObservation car = camAt(7, { -4.0, 6.0 }, 0.0, 6.0);
    car.yawRateDegPerSec = -25.0;
    tracker.updateCam(car, now);
    EXPECT_NE(tracker.evaluate(movingEgo(), now).highestLevel, ThreatLevel::none);

    // Dreht vom Rad weg: kein Hinweis
    SituationTracker awayTracker({}, {});
    car.yawRateDegPerSec = 25.0;
    awayTracker.updateCam(car, now);
    EXPECT_EQ(awayTracker.evaluate(movingEgo(), now).highestLevel, ThreatLevel::none);
}

TEST(SituationTrackerParallel, OncomingCarOnlyWarnsWithLeftIndicator)
{
    const TimePoint now {};
    // Gegenverkehr 3,5 m links versetzt, 40 m voraus
    SituationTracker tracker({}, {});
    tracker.updateCam(camAt(7, { -3.5, 40.0 }, 180.0, 12.0), now);
    EXPECT_EQ(tracker.evaluate(movingEgo(), now).highestLevel, ThreatLevel::none);

    // Linksabbieger: aus seiner Sicht ist das Rad links
    SituationTracker turningTracker({}, {});
    CamObservation car = camAt(7, { -3.5, 40.0 }, 180.0, 12.0);
    car.exteriorLights = indicators(true, false);
    turningTracker.updateCam(car, now);
    EXPECT_NE(turningTracker.evaluate(movingEgo(), now).highestLevel, ThreatLevel::none);
}

TEST(SituationTrackerParallel, CrossingTrafficIsUnaffected)
{
    SituationTracker tracker({}, {});
    const TimePoint now {};
    tracker.updateCam(camAt(1, { -20.0, 8.0 }, 90.0, 14.0), now);
    EXPECT_EQ(tracker.evaluate(movingEgo(), now).highestLevel, ThreatLevel::danger);
}

TEST(SituationTrackerParallel, WorksWithHeldHeadingWhileStanding)
{
    // Rad wartet (z.B. an der Ampel), Kurs ist der zuletzt gültige – vorbeifahrende Autos warnen nicht
    SituationTracker tracker({}, {});
    const TimePoint now {};
    EgoState waiting = movingEgo();
    waiting.speedMps = 0.0;
    tracker.updateCam(overtakingCar(), now);
    EXPECT_EQ(tracker.evaluate(waiting, now).highestLevel, ThreatLevel::none);
}

TEST(SituationTracker, KeepsIndicatorsBetweenLowFrequencyContainers)
{
    SituationTracker tracker({}, {});
    const TimePoint start {};
    CamObservation car = camAt(7, { -30.0, 40.0 }, 90.0, 0.0);
    car.exteriorLights = indicators(true, false);
    car.brakePedal = true;
    car.longitudinalAccelerationMps2 = -1.5;
    tracker.updateCam(car, start);

    // Folgende CAMs ohne Low-Frequency-Container: Blinker bleibt, Pedale folgen sofort
    car.exteriorLights.reset();
    car.brakePedal = false;
    tracker.updateCam(car, start + 300ms);
    const auto held = tracker.evaluate(movingEgo(), start + 400ms).objects.front();
    EXPECT_TRUE(held.leftIndicator);
    EXPECT_FALSE(held.brakePedal);
    EXPECT_NEAR(*held.accelerationMps2, -1.5, 1e-9);

    // Länger kein Low-Frequency-Container: Stand verfällt
    tracker.updateCam(car, start + 2500ms);
    EXPECT_FALSE(tracker.evaluate(movingEgo(), start + 2600ms).objects.front().leftIndicator);
}

TEST(SituationTrackerEgoYaw, TurningBikeIsPredictedOnAnArc)
{
    const TimePoint now {};
    // Stehendes Fahrzeug links voraus: geradeaus kommt das Rad nicht in seine Nähe
    const CamObservation parked = camAt(1, { -8.0, 8.0 }, 90.0, 0.0);
    SituationTracker straightTracker({}, {});
    straightTracker.updateCam(parked, now);
    EXPECT_EQ(straightTracker.evaluate(movingEgo(), now).highestLevel, ThreatLevel::none);

    // Das Rad biegt links ab (30 °/s bei 5 m/s = Bogen mit 9,5 m Radius) und fährt darauf zu
    EgoState turning = movingEgo();
    turning.yawRateDegPerSec = 30.0;
    SituationTracker turningTracker({}, {});
    turningTracker.updateCam(parked, now);
    EXPECT_NE(turningTracker.evaluate(turning, now).highestLevel, ThreatLevel::none);
}

TEST(SituationTrackerEgoYaw, CarFollowingTheSameCurveDoesNotWarn)
{
    const TimePoint now {};
    // Linkskurve: Rad dreht mit 10 °/s bei 5 m/s. Überholer links dahinter fährt denselben Bogen
    // (14 m/s bei gleicher Krümmung = 28 °/s). Er dreht dabei vom Rad weg.
    EgoState curving = movingEgo();
    curving.yawRateDegPerSec = 10.0;
    CamObservation car = camAt(7, { -3.0, -25.0 }, 0.0, 14.0);
    car.yawRateDegPerSec = 28.0;
    SituationTracker tracker({}, {});
    tracker.updateCam(car, now);
    EXPECT_EQ(tracker.evaluate(curving, now).highestLevel, ThreatLevel::none);
}

TEST(SituationTrackerEgoYaw, RightCurveIsNotMistakenForTurningIn)
{
    const TimePoint now {};
    // Rechtskurve: Überholer links dreht wie das Rad nach rechts (negative Gierrate), also "zum Rad hin".
    // Ohne eigene Drehrate sähe das wie Eindrehen aus – mit ihr ist es derselbe Bogen.
    // Auto mit 8 m/s und -8 °/s, Rad mit 5 m/s und -5 °/s: gleiche Krümmung.
    CamObservation car = camAt(7, { -3.0, -10.0 }, 0.0, 8.0);
    car.yawRateDegPerSec = -8.0;

    SituationTracker withoutEgoYaw({}, {});
    withoutEgoYaw.updateCam(car, now);
    EXPECT_NE(withoutEgoYaw.evaluate(movingEgo(), now).highestLevel, ThreatLevel::none);

    EgoState curving = movingEgo();
    curving.yawRateDegPerSec = -5.0;
    SituationTracker withEgoYaw({}, {});
    withEgoYaw.updateCam(car, now);
    EXPECT_EQ(withEgoYaw.evaluate(curving, now).highestLevel, ThreatLevel::none);
}

namespace
{

class FixedGradeSeparation : public GradeSeparationCheck
{
public:
    explicit FixedGradeSeparation(bool separated) : separated_(separated) {}

    bool gradeSeparated(const GeoPosition&, double, const GeoPosition&, double) override
    {
        ++calls;
        return separated_;
    }

    int calls = 0;

private:
    bool separated_;
};

} // namespace

TEST(SituationTracker, CarOnOtherLevelStaysVisibleWithoutWarning)
{
    const TimePoint now {};
    SituationTracker tracker({}, {});
    FixedGradeSeparation otherLevel(true);
    tracker.setGradeSeparationCheck(&otherLevel);
    tracker.updateCam(camAt(1, { -20.0, 8.0 }, 90.0, 14.0), now);

    const auto snapshot = tracker.evaluate(movingEgo(), now);
    ASSERT_EQ(snapshot.objects.size(), 1u);
    EXPECT_EQ(snapshot.highestLevel, ThreatLevel::none);
    EXPECT_EQ(snapshot.objects.front().level, ThreatLevel::none);
    EXPECT_FALSE(snapshot.objects.front().timeToConflict.has_value());
    EXPECT_EQ(otherLevel.calls, 1);
}

TEST(SituationTracker, CarOnSameLevelStillWarns)
{
    const TimePoint now {};
    SituationTracker tracker({}, {});
    FixedGradeSeparation sameLevel(false);
    tracker.setGradeSeparationCheck(&sameLevel);
    tracker.updateCam(camAt(1, { -20.0, 8.0 }, 90.0, 14.0), now);
    EXPECT_EQ(tracker.evaluate(movingEgo(), now).highestLevel, ThreatLevel::danger);
}

TEST(SituationTracker, MapIsOnlyAskedForWarnings)
{
    const TimePoint now {};
    SituationTracker tracker({}, {});
    FixedGradeSeparation otherLevel(true);
    tracker.setGradeSeparationCheck(&otherLevel);
    // Weit weg und wegfahrend: ohnehin keine Warnung
    tracker.updateCam(camAt(1, { 300.0, 300.0 }, 45.0, 14.0), now);
    EXPECT_EQ(tracker.evaluate(movingEgo(), now).highestLevel, ThreatLevel::none);
    EXPECT_EQ(otherLevel.calls, 0);
}

namespace
{

/**
 * Auto von links, das ohne Bremsen in 3 s mit dem Rad zusammenträfe; `elapsed` Sekunden später
 * steht es entsprechend weiter (das Rad bleibt der Ursprung und ist 5 m/s schnell).
 */
CamObservation crossingCar(double elapsed, double speedMps, std::optional<double> acceleration, double travelled)
{
    CamObservation cam = camAt(1, { -24.0 + travelled, 15.0 - 5.0 * elapsed }, 90.0, speedMps);
    cam.longitudinalAccelerationMps2 = acceleration;
    cam.brakePedal = acceleration && *acceleration < 0.0;
    return cam;
}

} // namespace

TEST(SituationTrackerBraking, BrakingCarGivesAttentionInsteadOfAlarm)
{
    const TimePoint start {};
    SituationTracker tracker({}, {});

    // Erste Nachricht mit Bremsen: noch nicht bestätigt, es bleibt beim Alarm
    tracker.updateCam(crossingCar(0.0, 8.0, -2.5, 0.0), start);
    auto snapshot = tracker.evaluate(movingEgo(), start);
    EXPECT_EQ(snapshot.objects.front().level, ThreatLevel::danger);
    EXPECT_FALSE(snapshot.objects.front().yielding);

    // 0,6 s später bremst es immer noch: Hinweis statt Alarm, sofort (ohne Haltezeit)
    tracker.updateCam(crossingCar(0.6, 6.5, -2.5, 4.35), start + 600ms);
    snapshot = tracker.evaluate(movingEgo(), start + 600ms);
    EXPECT_EQ(snapshot.objects.front().level, ThreatLevel::caution);
    EXPECT_TRUE(snapshot.objects.front().yielding);
    EXPECT_EQ(snapshot.highestLevel, ThreatLevel::caution);
}

TEST(SituationTrackerBraking, ReleasingTheBrakeBringsTheAlarmBack)
{
    const TimePoint start {};
    SituationTracker tracker({}, {});
    tracker.updateCam(crossingCar(0.0, 8.0, -2.5, 0.0), start);
    tracker.evaluate(movingEgo(), start);
    tracker.updateCam(crossingCar(0.6, 6.5, -2.5, 4.35), start + 600ms);
    ASSERT_TRUE(tracker.evaluate(movingEgo(), start + 600ms).objects.front().yielding);

    // Bremse gelöst, rollt mit 6,5 m/s weiter auf den Weg des Rads zu
    tracker.updateCam(crossingCar(0.8, 6.5, 0.0, 5.65), start + 800ms);
    const auto snapshot = tracker.evaluate(movingEgo(), start + 800ms);
    EXPECT_FALSE(snapshot.objects.front().yielding);
    EXPECT_EQ(snapshot.objects.front().level, ThreatLevel::danger);
}

TEST(SituationTrackerBraking, CarThatStoppedForTheBikeStaysAHintUntilItMovesAgain)
{
    const TimePoint start {};
    SituationTracker tracker({}, {});
    tracker.updateCam(crossingCar(0.0, 8.0, -2.5, 0.0), start);
    tracker.evaluate(movingEgo(), start);
    tracker.updateCam(crossingCar(0.6, 6.5, -2.5, 4.35), start + 600ms);
    ASSERT_TRUE(tracker.evaluate(movingEgo(), start + 600ms).objects.front().yielding);

    // Steht jetzt 4 m neben dem Weg des Rads, das in 1 s vorbeikommt
    CamObservation standing = camAt(1, { -4.0, 5.0 }, 90.0, 0.0);
    standing.longitudinalAccelerationMps2 = 0.0;
    tracker.updateCam(standing, start + 3s);
    auto snapshot = tracker.evaluate(movingEgo(), start + 3s);
    EXPECT_TRUE(snapshot.objects.front().yielding);
    EXPECT_EQ(snapshot.objects.front().level, ThreatLevel::caution);

    // Gibt Gas: wieder eine gewöhnliche Bewertung
    standing.gasPedal = true;
    standing.longitudinalAccelerationMps2 = 2.0;
    tracker.updateCam(standing, start + 3200ms);
    snapshot = tracker.evaluate(movingEgo(), start + 3200ms);
    EXPECT_FALSE(snapshot.objects.front().yielding);
    EXPECT_NE(snapshot.objects.front().level, ThreatLevel::none);
}

TEST(SituationTrackerBraking, AcceleratingCarWarnsEarlier)
{
    const TimePoint now {};
    // Noch langsam und weit: mit gleichbleibendem Tempo käme es erst nach dem Rad an
    CamObservation car = camAt(1, { -30.0, 15.0 }, 90.0, 4.0);
    SituationTracker steadyTracker({}, {});
    steadyTracker.updateCam(car, now);
    const ThreatLevel steady = steadyTracker.evaluate(movingEgo(), now).objects.front().level;

    car.longitudinalAccelerationMps2 = 3.0;
    car.gasPedal = true;
    SituationTracker tracker({}, {});
    tracker.updateCam(car, now);
    const auto snapshot = tracker.evaluate(movingEgo(), now);
    EXPECT_GT(snapshot.objects.front().level, steady);
    EXPECT_FALSE(snapshot.objects.front().yielding);
}

TEST(SituationTrackerBraking, BrakingThatIsNotEnoughStillWarns)
{
    const TimePoint start {};
    SituationTracker tracker({}, {});
    tracker.updateCam(crossingCar(0.0, 8.0, -0.6, 0.0), start);
    tracker.evaluate(movingEgo(), start);
    tracker.updateCam(crossingCar(0.6, 7.64, -0.6, 4.7), start + 600ms);
    const auto snapshot = tracker.evaluate(movingEgo(), start + 600ms);
    EXPECT_FALSE(snapshot.objects.front().yielding);
    EXPECT_NE(snapshot.objects.front().level, ThreatLevel::none);
}

TEST(SituationTrackerBraking, CarStoppingAFewMetersBesideTheBikesPathIsYielding)
{
    // Wie an einer Haltlinie: Das Auto kommt 3 m neben dem Weg des Rads zum Stehen – näher als der Warnabstand
    const TimePoint start {};
    SituationTracker tracker({}, {});
    // 6 m/s, bremst mit 2 m/s²: steht nach 9 m, Front dann bei Ost = -3
    CamObservation car = camAt(1, { -12.0, 15.0 }, 90.0, 6.0);
    car.longitudinalAccelerationMps2 = -2.0;
    tracker.updateCam(car, start);
    tracker.evaluate(movingEgo(), start);
    // 0,6 s später: 3,24 m weiter, 4,8 m/s; das Rad ist 3 m näher
    car = camAt(1, { -8.76, 12.0 }, 90.0, 4.8);
    car.longitudinalAccelerationMps2 = -2.0;
    tracker.updateCam(car, start + 600ms);
    const auto snapshot = tracker.evaluate(movingEgo(), start + 600ms);
    EXPECT_TRUE(snapshot.objects.front().yielding);
    EXPECT_EQ(snapshot.objects.front().level, ThreatLevel::caution);
}

TEST(SituationTrackerBraking, CarThatWouldStopOnTheBikesPathIsNotYielding)
{
    const TimePoint start {};
    SituationTracker tracker({}, {});
    // Bremst zu spät: käme genau auf dem Weg des Rads zum Stehen
    CamObservation car = camAt(1, { -9.0, 15.0 }, 90.0, 6.0);
    car.longitudinalAccelerationMps2 = -2.0;
    tracker.updateCam(car, start);
    tracker.evaluate(movingEgo(), start);
    car = camAt(1, { -5.76, 12.0 }, 90.0, 4.8);
    car.longitudinalAccelerationMps2 = -2.0;
    tracker.updateCam(car, start + 600ms);
    const auto snapshot = tracker.evaluate(movingEgo(), start + 600ms);
    EXPECT_FALSE(snapshot.objects.front().yielding);
    EXPECT_NE(snapshot.objects.front().level, ThreatLevel::none);
}

TEST(SituationTrackerBraking, HintDoesNotFlickerWhenBrakingPausesBriefly)
{
    const TimePoint start {};
    SituationTracker tracker({}, {});
    // Langsam und noch weit: ohne Bremsen nur "Vorsicht"
    CamObservation car = camAt(1, { -22.0, 25.0 }, 90.0, 4.0);
    car.longitudinalAccelerationMps2 = -1.0;
    tracker.updateCam(car, start);
    tracker.evaluate(movingEgo(), start);
    car = camAt(1, { -19.8, 22.0 }, 90.0, 3.4);
    car.longitudinalAccelerationMps2 = -1.0;
    tracker.updateCam(car, start + 600ms);
    auto snapshot = tracker.evaluate(movingEgo(), start + 600ms);
    ASSERT_TRUE(snapshot.objects.front().yielding);

    // Bremse kurz gelöst, weiter nur "Vorsicht": der Hinweis bleibt für die Haltezeit
    car = camAt(1, { -19.1, 21.0 }, 90.0, 3.4);
    car.longitudinalAccelerationMps2 = 0.0;
    tracker.updateCam(car, start + 800ms);
    snapshot = tracker.evaluate(movingEgo(), start + 800ms);
    ASSERT_EQ(snapshot.objects.front().level, ThreatLevel::caution);
    EXPECT_TRUE(snapshot.objects.front().yielding);

    // Auch nach der Haltezeit: Solange es nicht gefährlich wird und das Auto näher kommt, bleibt es beim Hinweis
    car = camAt(1, { -12.3, 11.0 }, 90.0, 3.4);
    car.longitudinalAccelerationMps2 = 0.0;
    tracker.updateCam(car, start + 2800ms);
    snapshot = tracker.evaluate(movingEgo(), start + 2800ms);
    EXPECT_NE(snapshot.objects.front().level, ThreatLevel::danger);
    EXPECT_EQ(snapshot.objects.front().yielding, snapshot.objects.front().level == ThreatLevel::caution);
}

TEST(SituationTrackerHold, WarningStaysWhileTheCarKeepsComingCloser)
{
    // Wie im Kreisverkehr: Die Vorausberechnung sagt mal Konflikt, mal nicht – das Auto kommt aber stetig näher
    const TimePoint start {};
    SituationTracker tracker({}, {});
    tracker.updateCam(camAt(1, { -24.0, 15.0 }, 90.0, 8.0), start);
    ASSERT_EQ(tracker.evaluate(movingEgo(), start).objects.front().level, ThreatLevel::danger);

    // Dreht ab (Kurs jetzt weg vom Weg des Rads), ist aber näher als zuvor – über die Haltezeit hinaus
    for (int iFor1 = 1; iFor1 <= 15; ++iFor1) {
        const double seconds = 0.2 * iFor1;
        tracker.updateCam(camAt(1, { -24.0 + 2.0 * seconds, 15.0 - 3.0 * seconds }, 200.0, 2.0), start + std::chrono::milliseconds(200 * iFor1));
        const auto snapshot = tracker.evaluate(movingEgo(), start + std::chrono::milliseconds(200 * iFor1));
        if (seconds > 1.6) {
            // Nicht mehr "Gefahr", aber auch keine Entwarnung
            EXPECT_EQ(snapshot.objects.front().level, ThreatLevel::caution) << seconds;
        }
    }

    // Entfernt sich: nach der Nachlaufzeit ist die Warnung vorbei
    for (int iFor1 = 1; iFor1 <= 6; ++iFor1) {
        tracker.updateCam(camAt(1, { -18.0 - 3.0 * iFor1, 6.0 - 3.0 * iFor1 }, 225.0, 8.0), start + 3s + std::chrono::milliseconds(200 * iFor1));
        tracker.evaluate(movingEgo(), start + 3s + std::chrono::milliseconds(200 * iFor1));
    }
    tracker.updateCam(camAt(1, { -45.0, -20.0 }, 225.0, 8.0), start + 5s);
    EXPECT_EQ(tracker.evaluate(movingEgo(), start + 5s).objects.front().level, ThreatLevel::none);
}

TEST(SituationTrackerHold, FarAwayCarsDoNotStick)
{
    const TimePoint start {};
    SituationTracker tracker({}, {});
    // 90 m entfernt auf Kollisionskurs, dann abgebogen und weiter langsam näher kommend
    tracker.updateCam(camAt(1, { -84.0, 30.0 }, 90.0, 14.0), start);
    ASSERT_NE(tracker.evaluate(movingEgo(), start).objects.front().level, ThreatLevel::none);
    for (int iFor1 = 1; iFor1 <= 12; ++iFor1) {
        tracker.updateCam(camAt(1, { -84.0, 30.0 - 0.2 * iFor1 }, 180.0, 1.0), start + std::chrono::milliseconds(200 * iFor1));
        tracker.evaluate(movingEgo(), start + std::chrono::milliseconds(200 * iFor1));
    }
    tracker.updateCam(camAt(1, { -84.0, 27.4 }, 180.0, 1.0), start + 2600ms);
    EXPECT_EQ(tracker.evaluate(movingEgo(), start + 2600ms).objects.front().level, ThreatLevel::none);
}

TEST(SituationTrackerHold, HintSurvivesTheMomentTheCarComesToRest)
{
    const TimePoint start {};
    SituationTracker tracker({}, {});
    CamObservation car = camAt(1, { -12.0, 15.0 }, 90.0, 6.0);
    car.longitudinalAccelerationMps2 = -2.0;
    tracker.updateCam(car, start);
    tracker.evaluate(movingEgo(), start);
    car = camAt(1, { -8.76, 12.0 }, 90.0, 4.8);
    car.longitudinalAccelerationMps2 = -2.0;
    tracker.updateCam(car, start + 600ms);
    ASSERT_TRUE(tracker.evaluate(movingEgo(), start + 600ms).objects.front().yielding);

    // Steht 3 m neben dem Weg, das Rad ist noch 6 m davor: weiter derselbe Hinweis, keine neue Meldung
    car = camAt(1, { -3.0, 6.0 }, 90.0, 0.0);
    car.longitudinalAccelerationMps2 = 0.0;
    for (int iFor1 = 0; iFor1 < 5; ++iFor1) {
        car.position = LocalProjection(egoPosition).unproject({ -3.0, 6.0 - iFor1 });
        tracker.updateCam(car, start + 3s + std::chrono::milliseconds(200 * iFor1));
        const auto snapshot = tracker.evaluate(movingEgo(), start + 3s + std::chrono::milliseconds(200 * iFor1));
        EXPECT_EQ(snapshot.objects.front().level, ThreatLevel::caution) << iFor1;
        EXPECT_TRUE(snapshot.objects.front().yielding) << iFor1;
    }
}

namespace
{

/** Liefert für jedes Fahrzeug denselben Weg (relativ zur Position des Rads) und merkt sich die Blinker */
class FixedPath : public PathPredictor
{
public:
    explicit FixedPath(std::vector<LocalPoint> path) : path_(std::move(path)) {}

    std::optional<std::vector<GeoPosition>> predictedPath(const GeoPosition&, double, bool, bool rightIndicator, double) override
    {
        ++calls;
        lastRightIndicator = rightIndicator;
        if (path_.empty()) {
            return std::nullopt;
        }
        std::vector<GeoPosition> result;
        const LocalProjection projection(egoPosition);
        for (const LocalPoint& point : path_) {
            result.push_back(projection.unproject(point));
        }
        return result;
    }

    int calls = 0;
    bool lastRightIndicator = false;

private:
    std::vector<LocalPoint> path_;
};

} // namespace

TEST(SituationTrackerPath, CarFollowsTheRoadFromTheMapInsteadOfItsYawRate)
{
    const TimePoint now {};
    // Auto fährt genau auf den Weg des Rads zu …
    const CamObservation car = camAt(1, { -24.0, 15.0 }, 90.0, 8.0);
    SituationTracker plain({}, {});
    plain.updateCam(car, now);
    ASSERT_EQ(plain.evaluate(movingEgo(), now).highestLevel, ThreatLevel::danger);

    // … laut Karte folgt es aber dem Ring und biegt vorher ab
    FixedPath ring({ { -24.0, 15.0 }, { -14.0, 15.0 }, { -14.0, 90.0 } });
    SituationTracker tracker({}, {});
    tracker.setPathPredictor(&ring);
    tracker.updateCam(car, now);
    EXPECT_EQ(tracker.evaluate(movingEgo(), now).highestLevel, ThreatLevel::none);
    EXPECT_EQ(ring.calls, 1);

    // Weiß die Karte nichts, gilt die gewöhnliche Vorausberechnung
    FixedPath unknown({});
    SituationTracker fallback({}, {});
    fallback.setPathPredictor(&unknown);
    fallback.updateCam(car, now);
    EXPECT_EQ(fallback.evaluate(movingEgo(), now).highestLevel, ThreatLevel::danger);
}

TEST(SituationTrackerPath, PassesTheIndicatorAndSkipsStandingCars)
{
    const TimePoint now {};
    FixedPath exit({ { -24.0, 15.0 }, { 30.0, 15.0 } });
    SituationTracker tracker({}, {});
    tracker.setPathPredictor(&exit);
    CamObservation car = camAt(1, { -24.0, 15.0 }, 90.0, 8.0);
    car.exteriorLights = ExteriorLights { false, true };
    tracker.updateCam(car, now);
    EXPECT_EQ(tracker.evaluate(movingEgo(), now).highestLevel, ThreatLevel::danger);
    EXPECT_TRUE(exit.lastRightIndicator);

    // Ein stehendes Fahrzeug hat keinen Weg vor sich
    FixedPath unused({ { -24.0, 15.0 }, { 30.0, 15.0 } });
    SituationTracker standing({}, {});
    standing.setPathPredictor(&unused);
    standing.updateCam(camAt(1, { -24.0, 15.0 }, 90.0, 0.0), now);
    standing.evaluate(movingEgo(), now);
    EXPECT_EQ(unused.calls, 0);
}

TEST(SituationTrackerPath, ReportsThePredictedPathOnlyForWarningVehicles)
{
    const TimePoint now {};
    // Derselbe Weg wie bei der Ausfahrt oben: Das Fahrzeug warnt, also gehört der Weg in den Bericht
    FixedPath exit({ { -24.0, 15.0 }, { 30.0, 15.0 } });
    SituationTracker tracker({}, {});
    tracker.setPathPredictor(&exit);
    tracker.updateCam(camAt(1, { -24.0, 15.0 }, 90.0, 8.0), now);
    const SituationSnapshot snapshot = tracker.evaluate(movingEgo(), now);
    ASSERT_EQ(snapshot.objects.size(), 1u);
    ASSERT_EQ(snapshot.objects[0].level, ThreatLevel::danger);
    // Versatz ab der Position des Fahrzeugs, nicht ab dem Rad: erster Punkt 0/0
    ASSERT_EQ(snapshot.objects[0].predictedPath.size(), 2u);
    EXPECT_NEAR(snapshot.objects[0].predictedPath[0].east, 0.0, 0.5);
    EXPECT_NEAR(snapshot.objects[0].predictedPath[0].north, 0.0, 0.5);
    EXPECT_NEAR(snapshot.objects[0].predictedPath[1].east, 54.0, 0.5);
    EXPECT_NEAR(snapshot.objects[0].predictedPath[1].north, 0.0, 0.5);

    // Dasselbe Fahrzeug im Kreisverkehr: Der Ring führt vorbei, es warnt nicht – dann bleibt der Weg weg
    FixedPath ring({ { -24.0, 15.0 }, { -14.0, 15.0 }, { -14.0, 90.0 } });
    SituationTracker harmless({}, {});
    harmless.setPathPredictor(&ring);
    harmless.updateCam(camAt(1, { -24.0, 15.0 }, 90.0, 8.0), now);
    const SituationSnapshot quiet = harmless.evaluate(movingEgo(), now);
    ASSERT_EQ(quiet.objects.size(), 1u);
    ASSERT_EQ(quiet.objects[0].level, ThreatLevel::none);
    EXPECT_TRUE(quiet.objects[0].predictedPath.empty());
}

TEST(SituationTrackerPath, WarningIsNotHeldWhenTheMapKnowsTheWay)
{
    // Erst ohne Kartenweg auf Kollisionskurs (Warnung), dann im Kreisverkehr: Der Ring führt am Rad vorbei,
    // obwohl das Auto weiter näher kommt. Die Warnung endet nach der Haltezeit und klebt nicht.
    const TimePoint start {};
    FixedPath none({});
    SituationTracker tracker({}, {});
    tracker.setPathPredictor(&none);
    tracker.updateCam(camAt(1, { -24.0, 15.0 }, 90.0, 8.0), start);
    ASSERT_EQ(tracker.evaluate(movingEgo(), start).highestLevel, ThreatLevel::danger);

    FixedPath ring({ { -22.0, 14.0 }, { -14.0, 14.0 }, { -14.0, 90.0 } });
    tracker.setPathPredictor(&ring);
    ThreatLevel level = ThreatLevel::danger;
    for (int iFor1 = 1; iFor1 <= 12; ++iFor1) {
        // Kommt dem Rad stetig näher
        tracker.updateCam(camAt(1, { -24.0 + 0.6 * iFor1, 15.0 - 0.4 * iFor1 }, 90.0, 4.0), start + std::chrono::milliseconds(200 * iFor1));
        level = tracker.evaluate(movingEgo(), start + std::chrono::milliseconds(200 * iFor1)).highestLevel;
    }
    EXPECT_EQ(level, ThreatLevel::none);
}

namespace
{

class FixedCycleTrack : public CycleTrackCheck
{
public:
    FixedCycleTrack(bool onTrack, bool passes) : onTrack_(onTrack), passes_(passes) {}

    bool onCycleTrack(const GeoPosition&, double) override { return onTrack_; }

    bool passesOnCarriageway(const GeoPosition&, double, const GeoPosition&, double) override
    {
        ++asked;
        return passes_;
    }

    int asked = 0;

private:
    bool onTrack_;
    bool passes_;
};

/** Von hinten links in spitzem Winkel auf das Rad zu (wie die Fahrbahn in einer Kurve neben dem Radweg) */
CamObservation carFromBehind()
{
    return camAt(1, { -23.1, -12.6 }, 40.0, 12.0);
}

} // namespace

TEST(SituationTrackerCycleTrack, CarFollowingTheCarriagewayDoesNotWarn)
{
    const TimePoint now {};
    SituationTracker plain({}, {});
    plain.updateCam(carFromBehind(), now);
    const SituationSnapshot before = plain.evaluate(movingEgo(), now);
    ASSERT_NE(before.highestLevel, ThreatLevel::none);
    EXPECT_FALSE(before.egoOnCycleTrack);

    FixedCycleTrack beside(true, true);
    SituationTracker tracker({}, {});
    tracker.setCycleTrackCheck(&beside);
    tracker.updateCam(carFromBehind(), now);
    const SituationSnapshot snapshot = tracker.evaluate(movingEgo(), now);
    EXPECT_EQ(snapshot.highestLevel, ThreatLevel::none);
    EXPECT_TRUE(snapshot.egoOnCycleTrack);
    // Das Fahrzeug bleibt im Lagebild
    EXPECT_EQ(snapshot.objects.size(), 1u);
}

TEST(SituationTrackerCycleTrack, IndicatorOtherRoadOrOtherDirectionStillWarn)
{
    const TimePoint now {};
    // Blinker: Abbieger über den Radweg
    FixedCycleTrack beside(true, true);
    SituationTracker indicating({}, {});
    indicating.setCycleTrackCheck(&beside);
    CamObservation car = carFromBehind();
    car.exteriorLights = ExteriorLights { false, true };
    indicating.updateCam(car, now);
    EXPECT_NE(indicating.evaluate(movingEgo(), now).highestLevel, ThreatLevel::none);
    EXPECT_EQ(beside.asked, 0);

    // Die Karte sagt: nicht dieselbe Fahrbahn
    FixedCycleTrack otherRoad(true, false);
    SituationTracker crossing({}, {});
    crossing.setCycleTrackCheck(&otherRoad);
    crossing.updateCam(carFromBehind(), now);
    EXPECT_NE(crossing.evaluate(movingEgo(), now).highestLevel, ThreatLevel::none);

    // Nicht auf dem Radweg: Die Karte wird gar nicht erst gefragt
    FixedCycleTrack onRoad(false, true);
    SituationTracker roadway({}, {});
    roadway.setCycleTrackCheck(&onRoad);
    roadway.updateCam(carFromBehind(), now);
    EXPECT_NE(roadway.evaluate(movingEgo(), now).highestLevel, ThreatLevel::none);
    EXPECT_EQ(onRoad.asked, 0);

    // Querverkehr (Kurs weicht stark ab)
    FixedCycleTrack side(true, true);
    SituationTracker cross({}, {});
    cross.setCycleTrackCheck(&side);
    cross.updateCam(camAt(1, { -24.0, 15.0 }, 90.0, 8.0), now);
    EXPECT_EQ(cross.evaluate(movingEgo(), now).highestLevel, ThreatLevel::danger);
    EXPECT_EQ(side.asked, 0);
}


namespace
{

EgoState egoWithAcceleration(double speedMps, double accelerationMps2)
{
    EgoState ego = movingEgo();
    ego.speedMps = speedMps;
    ego.accelerationMps2 = accelerationMps2;
    return ego;
}

ThreatLevel levelFor(const CamObservation& cam, const EgoState& ego)
{
    SituationTracker tracker({}, {});
    tracker.updateCam(cam, TimePoint {});
    return tracker.evaluate(ego, TimePoint {}).highestLevel;
}

/** Quert 25 m voraus von links und ist dort, wenn das Rad mit 5 m/s ankäme (nach 5 s) */
CamObservation laterCrossing()
{
    return camAt(1, { -50.0, 25.0 }, 90.0, 10.0);
}

/** Quert 10 m voraus von links, schon nach 2 s */
CamObservation soonCrossing()
{
    return camAt(1, { -20.0, 10.0 }, 90.0, 10.0);
}

class FixedContraflow : public ContraflowCheck
{
public:
    FixedContraflow(bool against, bool sameOneway) : against_(against), sameOneway_(sameOneway) {}

    bool againstOneway(const GeoPosition&, double) override { return against_; }

    bool oncomingOnSameOneway(const GeoPosition&, double, const GeoPosition&, double) override
    {
        ++asked;
        return sameOneway_;
    }

    int asked = 0;
    bool sameOneway_;

private:
    bool against_;
};

/** Breiter Transporter 60 m voraus, kommt entgegen */
CamObservation wideVan(double widthMeters = 2.3)
{
    CamObservation cam = camAt(7, { 1.0, 60.0 }, 180.0, 6.0);
    cam.lengthMeters = 6.5;
    cam.widthMeters = widthMeters;
    return cam;
}

} // namespace

TEST(SituationTrackerEgoAcceleration, BrakingPreventsANewCaution)
{
    ASSERT_EQ(levelFor(laterCrossing(), egoWithAcceleration(5.0, 0.0)), ThreatLevel::caution);
    // Das Rad steht nach 2,5 s, lange bevor das Auto quert
    EXPECT_EQ(levelFor(laterCrossing(), egoWithAcceleration(5.0, -2.0)), ThreatLevel::none);
    // Leichtes Bremsen unter der Schwelle zählt nicht
    EXPECT_EQ(levelFor(laterCrossing(), egoWithAcceleration(5.0, -0.5)), ThreatLevel::caution);
}

TEST(SituationTrackerEgoAcceleration, BrakingNeverWeakensDangerOrARunningWarning)
{
    ASSERT_EQ(levelFor(soonCrossing(), egoWithAcceleration(5.0, 0.0)), ThreatLevel::danger);
    EXPECT_EQ(levelFor(soonCrossing(), egoWithAcceleration(5.0, -2.0)), ThreatLevel::danger);

    // Läuft die Warnung schon, bleibt sie auch beim Bremsen
    TrackerParameters parameters;
    parameters.maxObjectAgeSeconds = 10.0;
    SituationTracker tracker(parameters, {});
    const TimePoint start {};
    tracker.updateCam(laterCrossing(), start);
    ASSERT_EQ(tracker.evaluate(egoWithAcceleration(5.0, 0.0), start).highestLevel, ThreatLevel::caution);
    EXPECT_EQ(tracker.evaluate(egoWithAcceleration(5.0, -2.0), start + 100ms).highestLevel, ThreatLevel::caution);
}

TEST(SituationTrackerEgoAcceleration, StartingFromStandstillCountsWithFusedHeading)
{
    // Querverkehr 8 m voraus; das Rad steht – bis es anfährt, kommt es dem Auto nicht nahe
    const CamObservation crossing = camAt(1, { -30.0, 8.0 }, 90.0, 10.0);
    EXPECT_EQ(levelFor(crossing, egoWithAcceleration(0.0, 0.0)), ThreatLevel::none);
    EXPECT_NE(levelFor(crossing, egoWithAcceleration(0.0, 1.5)), ThreatLevel::none);
    // Ohne Kurs kein Anfahren
    EgoState withoutHeading = egoWithAcceleration(0.0, 1.5);
    withoutHeading.headingDeg.reset();
    EXPECT_EQ(levelFor(crossing, withoutHeading), ThreatLevel::none);
}

TEST(SituationTrackerEgoAcceleration, BrakingEgoIsExtrapolatedToAStop)
{
    TrackerParameters parameters;
    parameters.maxEgoExtrapolationSeconds = 2.0;
    SituationTracker tracker(parameters, {});
    EgoState ego = egoWithAcceleration(4.0, -4.0);
    const TimePoint fix {};
    ego.fixTime = fix;
    const SituationSnapshot snapshot = tracker.evaluate(ego, fix + 2s);
    // Nach 1 s steht das Rad: 2 m statt 8 m weiter
    const LocalPoint moved = LocalProjection(egoPosition).project(snapshot.ego.position);
    EXPECT_NEAR(moved.north, 2.0, 0.05);
    EXPECT_DOUBLE_EQ(snapshot.ego.speedMps, 0.0);
}

TEST(SituationTrackerContraflow, WideOncomingVehicleInContraflowOnewayIsMarked)
{
    const TimePoint now {};
    FixedContraflow oneway(true, true);
    SituationTracker tracker({}, {});
    tracker.setContraflowCheck(&oneway);
    tracker.updateCam(wideVan(), now);

    const SituationSnapshot snapshot = tracker.evaluate(movingEgo(), now);
    EXPECT_TRUE(snapshot.egoAgainstOneway);
    ASSERT_EQ(snapshot.objects.size(), 1u);
    const ObjectReport& van = snapshot.objects.front();
    EXPECT_TRUE(van.wideOncoming);
    ASSERT_TRUE(van.widthMeters.has_value());
    EXPECT_DOUBLE_EQ(*van.widthMeters, 2.3);
    ASSERT_TRUE(van.lengthMeters.has_value());
    EXPECT_DOUBLE_EQ(*van.lengthMeters, 6.5);
}

TEST(SituationTrackerContraflow, OnlyReportedWideVehiclesAheadAndOncomingCount)
{
    const TimePoint now {};
    const auto marked = [&now](CamObservation cam, bool against = true, bool sameOneway = true, EgoState ego = movingEgo()) {
        FixedContraflow oneway(against, sameOneway);
        SituationTracker tracker({}, {});
        tracker.setContraflowCheck(&oneway);
        tracker.updateCam(cam, now);
        const SituationSnapshot snapshot = tracker.evaluate(ego, now);
        return !snapshot.objects.empty() && snapshot.objects.front().wideOncoming;
    };

    ASSERT_TRUE(marked(wideVan()));
    // Schmal genug, bzw. ohne gemeldete Breite (die Vorgabe zählt nicht)
    EXPECT_FALSE(marked(wideVan(1.9)));
    CamObservation withoutWidth = wideVan();
    withoutWidth.widthMeters.reset();
    EXPECT_FALSE(marked(withoutWidth));
    // Gleiche Richtung, hinter dem Rad, stehend
    CamObservation sameDirection = wideVan();
    sameDirection.headingDeg = 0.0;
    EXPECT_FALSE(marked(sameDirection));
    CamObservation behind = wideVan();
    behind.position = LocalProjection(egoPosition).unproject({ 1.0, -40.0 });
    EXPECT_FALSE(marked(behind));
    CamObservation standing = wideVan();
    standing.speedMps = 0.0;
    EXPECT_FALSE(marked(standing));
    // Keine Einbahnstraße in Gegenrichtung bzw. eine andere Straße
    EXPECT_FALSE(marked(wideVan(), false, true));
    EXPECT_FALSE(marked(wideVan(), true, false));
    // Das Rad steht: Der Kurs ist dann nicht verlässlich
    EgoState standingEgo = movingEgo();
    standingEgo.speedMps = 0.0;
    EXPECT_FALSE(marked(wideVan(), true, true, standingEgo));
}

TEST(SituationTrackerContraflow, MarkHoldsWithoutAskingTheMapAgainUntilPassed)
{
    TrackerParameters parameters;
    parameters.maxObjectAgeSeconds = 10.0;
    FixedContraflow oneway(true, true);
    SituationTracker tracker(parameters, {});
    tracker.setContraflowCheck(&oneway);
    const TimePoint start {};

    tracker.updateCam(wideVan(), start);
    EXPECT_TRUE(tracker.evaluate(movingEgo(), start).objects.front().wideOncoming);
    EXPECT_EQ(oneway.asked, 1);

    // Die Zuordnung zur Karte schwankt: Die Kennzeichnung bleibt
    oneway.sameOneway_ = false;
    CamObservation closer = wideVan();
    closer.position = LocalProjection(egoPosition).unproject({ 1.0, 30.0 });
    tracker.updateCam(closer, start + 1s);
    EXPECT_TRUE(tracker.evaluate(movingEgo(), start + 1s).objects.front().wideOncoming);
    EXPECT_EQ(oneway.asked, 1);

    // Vorbei: neben bzw. hinter dem Rad
    CamObservation passed = wideVan();
    passed.position = LocalProjection(egoPosition).unproject({ 1.5, -5.0 });
    tracker.updateCam(passed, start + 2s);
    EXPECT_FALSE(tracker.evaluate(movingEgo(), start + 2s).objects.front().wideOncoming);
}
