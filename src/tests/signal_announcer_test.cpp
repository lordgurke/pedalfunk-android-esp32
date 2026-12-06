// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "signal_announcer.hpp"
#include <gtest/gtest.h>

using namespace citsbike;

namespace
{

SignalReport signal(Maneuver maneuver, SignalPhase phase, std::optional<double> remaining, bool minimum = false)
{
    SignalReport report;
    report.maneuver = maneuver;
    report.phase = phase;
    if (remaining) {
        report.remaining = RemainingTime { *remaining, minimum };
    }
    return report;
}

TrafficLightReport light(std::vector<SignalReport> signals, std::uint32_t stationId = 7)
{
    TrafficLightReport report;
    report.stationId = stationId;
    report.intersectionId = 1;
    report.distanceMeters = 40.0;
    report.signalReports = std::move(signals);
    return report;
}

} // namespace

TEST(SignalAnnouncer, AnnouncesOnceFiveSecondsBeforeRedEnds)
{
    SignalAnnouncer announcer;
    EXPECT_TRUE(announcer.update(light({ signal(Maneuver::straight, SignalPhase::red, 8.0) })).empty());
    EXPECT_TRUE(announcer.update(light({ signal(Maneuver::straight, SignalPhase::red, 5.2) })).empty());

    const auto notices = announcer.update(light({ signal(Maneuver::straight, SignalPhase::red, 5.0) }));
    ASSERT_EQ(notices.size(), 1u);
    EXPECT_EQ(notices[0], (SignalChangeNotice { 7, true, 0, 5.0 }));

    // Kein zweites Mal in derselben Phase
    EXPECT_TRUE(announcer.update(light({ signal(Maneuver::straight, SignalPhase::red, 4.8) })).empty());
    EXPECT_TRUE(announcer.update(light({ signal(Maneuver::straight, SignalPhase::red, 0.2) })).empty());
}

TEST(SignalAnnouncer, AnnouncesEndOfGreenAndStartsOverInTheNextPhase)
{
    SignalAnnouncer announcer;
    auto notices = announcer.update(light({ signal(Maneuver::straight, SignalPhase::green, 4.9) }));
    ASSERT_EQ(notices.size(), 1u);
    EXPECT_FALSE(notices[0].toGreen);

    // Gelb und Rot-Gelb werden nicht angekündigt
    EXPECT_TRUE(announcer.update(light({ signal(Maneuver::straight, SignalPhase::amber, 2.0) })).empty());
    EXPECT_TRUE(announcer.update(light({ signal(Maneuver::straight, SignalPhase::red, 20.0) })).empty());
    notices = announcer.update(light({ signal(Maneuver::straight, SignalPhase::red, 4.7) }));
    ASSERT_EQ(notices.size(), 1u);
    EXPECT_TRUE(notices[0].toGreen);
    EXPECT_TRUE(announcer.update(light({ signal(Maneuver::straight, SignalPhase::redAmber, 1.0) })).empty());
}

TEST(SignalAnnouncer, OnlyWithReliableRemainingTime)
{
    SignalAnnouncer announcer;
    // "Mindestens noch 5 s" ist keine Zusage, ohne Restzeit erst recht nicht
    EXPECT_TRUE(announcer.update(light({ signal(Maneuver::straight, SignalPhase::red, 5.0, true) })).empty());
    EXPECT_TRUE(announcer.update(light({ signal(Maneuver::straight, SignalPhase::red, std::nullopt) })).empty());
    // Wird die Angabe in derselben Phase verlässlich, zählt sie
    EXPECT_EQ(announcer.update(light({ signal(Maneuver::straight, SignalPhase::red, 4.6) })).size(), 1u);
}

TEST(SignalAnnouncer, NamesTheManeuverOnlyWhenNotAllChangeTogether)
{
    SignalAnnouncer announcer;
    // Links wird in 5 s grün, geradeaus bleibt noch lange rot
    auto notices = announcer.update(light({ signal(Maneuver::left, SignalPhase::red, 5.0),
                                            signal(Maneuver::straight, SignalPhase::red, 30.0) }));
    ASSERT_EQ(notices.size(), 1u);
    EXPECT_EQ(notices[0].maneuvers, maneuverBit(Maneuver::left));

    // Beide zugleich: eine Ankündigung ohne Zusatz
    SignalAnnouncer together;
    notices = together.update(light({ signal(Maneuver::left, SignalPhase::green, 5.0),
                                      signal(Maneuver::straight, SignalPhase::green, 5.0) }));
    ASSERT_EQ(notices.size(), 1u);
    EXPECT_EQ(notices[0].maneuvers, 0u);

    // Gegenläufig: je eine Ankündigung
    SignalAnnouncer opposite;
    notices = opposite.update(light({ signal(Maneuver::left, SignalPhase::red, 5.0),
                                      signal(Maneuver::straight, SignalPhase::green, 4.5) }));
    ASSERT_EQ(notices.size(), 2u);
    EXPECT_TRUE(notices[0].toGreen);
    EXPECT_EQ(notices[0].maneuvers, maneuverBit(Maneuver::left));
    EXPECT_FALSE(notices[1].toGreen);
    EXPECT_EQ(notices[1].maneuvers, maneuverBit(Maneuver::straight));
}

TEST(SignalAnnouncer, TooLateOrAnotherLight)
{
    SignalAnnouncer announcer;
    // Ampel kommt erst mit 2 s Restzeit in Reichweite: "noch 5 Sekunden" wäre falsch, und später auch nicht mehr
    EXPECT_TRUE(announcer.update(light({ signal(Maneuver::straight, SignalPhase::red, 2.0) })).empty());
    EXPECT_TRUE(announcer.update(light({ signal(Maneuver::straight, SignalPhase::red, 1.0) })).empty());
    // Knapp verspätet geht noch
    SignalAnnouncer late;
    EXPECT_EQ(late.update(light({ signal(Maneuver::straight, SignalPhase::red, 3.8) })).size(), 1u);

    // Nächste Ampel in derselben Phase: eigene Ankündigung
    SignalAnnouncer next;
    EXPECT_EQ(next.update(light({ signal(Maneuver::straight, SignalPhase::red, 5.0) }, 7)).size(), 1u);
    EXPECT_EQ(next.update(light({ signal(Maneuver::straight, SignalPhase::red, 5.0) }, 8)).size(), 1u);
    // Ohne Ampel voraus ist alles vergessen
    EXPECT_TRUE(next.update(std::nullopt).empty());
    EXPECT_EQ(next.update(light({ signal(Maneuver::straight, SignalPhase::red, 4.9) }, 8)).size(), 1u);
}

TEST(SignalAnnouncer, CrosswalkNeedsNoManeuver)
{
    SignalAnnouncer announcer;
    TrafficLightReport crosswalk = light({ signal(Maneuver::straight, SignalPhase::red, 5.0) });
    crosswalk.crosswalk = true;
    const auto notices = announcer.update(crosswalk);
    ASSERT_EQ(notices.size(), 1u);
    EXPECT_EQ(notices[0].maneuvers, 0u);
}
