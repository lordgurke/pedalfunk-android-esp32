// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "crossing_announcer.hpp"
#include <gtest/gtest.h>

using namespace citsbike;
using namespace std::chrono_literals;

namespace
{

SignalReport signal(Maneuver maneuver, SignalPhase phase, bool pedestrians = false)
{
    SignalReport report;
    report.maneuver = maneuver;
    report.phase = phase;
    report.pedestriansCrossing = pedestrians;
    return report;
}

TrafficLightReport light(std::vector<SignalReport> signals, double distanceMeters = 5.0, std::uint32_t stationId = 7)
{
    TrafficLightReport report;
    report.stationId = stationId;
    report.intersectionId = 1;
    report.distanceMeters = distanceMeters;
    report.signalReports = std::move(signals);
    return report;
}

EgoState egoWithSpeed(double speedMps)
{
    EgoState ego;
    ego.hasFix = true;
    ego.speedMps = speedMps;
    return ego;
}

const EgoState waiting = egoWithSpeed(0.0);
const TimePoint start {};

} // namespace

TEST(CrossingAnnouncer, AnnouncesPedestriansWhenOwnSignalTurnsGreenWhileWaiting)
{
    CrossingAnnouncer announcer;
    EXPECT_FALSE(announcer.update(light({ signal(Maneuver::right, SignalPhase::red) }), waiting, start).has_value());
    // Rot-Gelb ist noch kein Grün
    EXPECT_FALSE(announcer.update(light({ signal(Maneuver::right, SignalPhase::redAmber) }), waiting, start + 1s).has_value());

    const auto notice = announcer.update(light({ signal(Maneuver::right, SignalPhase::greenPermissive, true) }), waiting, start + 2s);
    ASSERT_TRUE(notice.has_value());
    // Einzige Fahrtrichtung der Zufahrt: ohne Zusatz
    EXPECT_EQ(*notice, (CrossingNotice { 7, 0, true }));

    // Je Grünphase einmal
    EXPECT_FALSE(announcer.update(light({ signal(Maneuver::right, SignalPhase::greenPermissive, true) }), waiting, start + 3s).has_value());
}

TEST(CrossingAnnouncer, NamesOnlyTheManeuversThatCrossPedestrians)
{
    CrossingAnnouncer announcer;
    announcer.update(light({ signal(Maneuver::straight, SignalPhase::red), signal(Maneuver::right, SignalPhase::red) }), waiting, start);
    const auto notice = announcer.update(
        light({ signal(Maneuver::straight, SignalPhase::green), signal(Maneuver::right, SignalPhase::greenPermissive, true) }), waiting, start + 1s);
    ASSERT_TRUE(notice.has_value());
    EXPECT_EQ(notice->maneuvers, maneuverBit(Maneuver::right));
    EXPECT_TRUE(notice->pedestrians);
}

TEST(CrossingAnnouncer, SilentWithoutCrossingPedestrians)
{
    CrossingAnnouncer announcer;
    announcer.update(light({ signal(Maneuver::straight, SignalPhase::red) }), waiting, start);
    EXPECT_FALSE(announcer.update(light({ signal(Maneuver::straight, SignalPhase::green) }), waiting, start + 1s).has_value());
}

TEST(CrossingAnnouncer, OnlyForThoseWaitingAtTheLight)
{
    // Rollt bei Grün durch
    CrossingAnnouncer rolling;
    rolling.update(light({ signal(Maneuver::right, SignalPhase::red) }), egoWithSpeed(5.0), start);
    EXPECT_FALSE(rolling.update(light({ signal(Maneuver::right, SignalPhase::green, true) }), egoWithSpeed(5.0), start + 1s).has_value());
    // Wird er danach langsam, kommt die Meldung nicht nachträglich
    EXPECT_FALSE(rolling.update(light({ signal(Maneuver::right, SignalPhase::green, true) }), waiting, start + 2s).has_value());

    // Steht, aber weit vor der Haltlinie (Rückstau)
    CrossingAnnouncer farAway;
    farAway.update(light({ signal(Maneuver::right, SignalPhase::red) }, 120.0), waiting, start);
    EXPECT_FALSE(farAway.update(light({ signal(Maneuver::right, SignalPhase::green, true) }, 120.0), waiting, start + 1s).has_value());

    // Ohne Fix ist die Geschwindigkeit nichts wert
    CrossingAnnouncer noFix;
    noFix.update(light({ signal(Maneuver::right, SignalPhase::red) }), EgoState {}, start);
    EXPECT_FALSE(noFix.update(light({ signal(Maneuver::right, SignalPhase::green, true) }), EgoState {}, start + 1s).has_value());
}

TEST(CrossingAnnouncer, NeedsToSeeTheChange)
{
    // Die Ampel zeigt schon Grün, als sie in Reichweite kommt
    CrossingAnnouncer announcer;
    EXPECT_FALSE(announcer.update(light({ signal(Maneuver::right, SignalPhase::green, true) }), waiting, start).has_value());
    EXPECT_FALSE(announcer.update(light({ signal(Maneuver::right, SignalPhase::green, true) }), waiting, start + 1s).has_value());
}

TEST(CrossingAnnouncer, CrosswalkTurningGreenShortlyAfterStillCounts)
{
    CrossingAnnouncer announcer;
    announcer.update(light({ signal(Maneuver::right, SignalPhase::red) }), waiting, start);
    EXPECT_FALSE(announcer.update(light({ signal(Maneuver::right, SignalPhase::green) }), waiting, start + 1s).has_value());
    // Die Furt schaltet zwei Sekunden später
    EXPECT_TRUE(announcer.update(light({ signal(Maneuver::right, SignalPhase::green, true) }), waiting, start + 3s).has_value());

    // Viel später nicht mehr: Dann ist man längst losgefahren
    CrossingAnnouncer late;
    late.update(light({ signal(Maneuver::right, SignalPhase::red) }), waiting, start);
    late.update(light({ signal(Maneuver::right, SignalPhase::green) }), waiting, start + 1s);
    EXPECT_FALSE(late.update(light({ signal(Maneuver::right, SignalPhase::green, true) }), waiting, start + 10s).has_value());
}

TEST(CrossingAnnouncer, AnnouncesAgainInTheNextGreenPhase)
{
    CrossingAnnouncer announcer;
    announcer.update(light({ signal(Maneuver::right, SignalPhase::red) }), waiting, start);
    EXPECT_TRUE(announcer.update(light({ signal(Maneuver::right, SignalPhase::green, true) }), waiting, start + 1s).has_value());
    announcer.update(light({ signal(Maneuver::right, SignalPhase::amber) }), waiting, start + 20s);
    announcer.update(light({ signal(Maneuver::right, SignalPhase::red) }), waiting, start + 23s);
    EXPECT_TRUE(announcer.update(light({ signal(Maneuver::right, SignalPhase::green, true) }), waiting, start + 60s).has_value());
}

TEST(CrossingAnnouncer, ForgetsEverythingAtAnotherLightOrWithoutOne)
{
    CrossingAnnouncer announcer;
    announcer.update(light({ signal(Maneuver::right, SignalPhase::red) }), waiting, start);
    // Andere Anlage: Deren Grün ist kein beobachteter Wechsel
    EXPECT_FALSE(announcer.update(light({ signal(Maneuver::right, SignalPhase::green, true) }, 5.0, 8), waiting, start + 1s).has_value());

    announcer.update(light({ signal(Maneuver::right, SignalPhase::red) }, 5.0, 8), waiting, start + 2s);
    announcer.update(std::nullopt, waiting, start + 3s);
    EXPECT_FALSE(announcer.update(light({ signal(Maneuver::right, SignalPhase::green, true) }, 5.0, 8), waiting, start + 4s).has_value());
}

TEST(CrossingAnnouncer, NotForPedestriansAtACrosswalk)
{
    CrossingAnnouncer announcer;
    TrafficLightReport crosswalk = light({ signal(Maneuver::straight, SignalPhase::red) });
    crosswalk.crosswalk = true;
    announcer.update(crosswalk, waiting, start);
    crosswalk.signalReports = { signal(Maneuver::straight, SignalPhase::green, true) };
    EXPECT_FALSE(announcer.update(crosswalk, waiting, start + 1s).has_value());
}
