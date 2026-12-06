// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

/*
 * Wann eine CAM entsteht und wann nicht: Erzeugungsregeln aus EN 302 637-2 und die
 * Güteschwelle für die eigene Position.
 */

#include "cam_sender.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <cmath>
#include <vector>

using namespace citsbike;

namespace
{

constexpr std::uint32_t stationId = 0x4711;

EgoReport goodReport()
{
    EgoReport report;
    report.position = { 52.5163, 13.3777 };
    report.speedMps = 5.0;
    report.headingDeg = 90.0;
    report.accuracyMeters = 4.0;
    report.ageSeconds = 0.2;
    return report;
}

TimePoint at(double seconds)
{
    return TimePoint {} + std::chrono::milliseconds(std::llround(seconds * 1000.0));
}

/**
 * Position um `meters` nach Norden verschieben
 */
GeoPosition movedNorth(const GeoPosition& position, double meters)
{
    return { position.latitudeDeg + meters / 111320.0, position.longitudeDeg };
}

} // namespace

TEST(CamSender, FirstReportIsSentImmediately)
{
    CamSender sender(stationId);
    const auto state = sender.update(goodReport(), at(0.0));
    ASSERT_TRUE(state.has_value());
    EXPECT_EQ(state->stationId, stationId);
    EXPECT_EQ(state->stationType, citsbike::StationType::cyclist);
    EXPECT_EQ(sender.lastSuppression(), CamSuppression::none);
    EXPECT_EQ(sender.sentCount(), 1u);
}

/**
 * Die Genauigkeit des Smartphones ist ein 68-%-Radius, die CAM will 95 % – ohne Umrechnung
 * würde das Rad seine Position zu genau darstellen
 */
TEST(CamSender, AccuracyIsConvertedToNinetyFivePercent)
{
    CamSender sender(stationId);
    EgoReport report = goodReport();
    report.accuracyMeters = 5.0;

    const auto state = sender.update(report, at(0.0));
    ASSERT_TRUE(state.has_value());
    EXPECT_NEAR(state->positionConfidenceMeters, 8.1, 0.05);
}

TEST(CamSender, TooOldPositionIsNotSent)
{
    CamSender sender(stationId);
    EgoReport report = goodReport();
    report.ageSeconds = 2.5;

    EXPECT_FALSE(sender.update(report, at(0.0)).has_value());
    EXPECT_EQ(sender.lastSuppression(), CamSuppression::positionTooOld);
    EXPECT_EQ(sender.sentCount(), 0u);
}

TEST(CamSender, CoarsePositionIsNotSent)
{
    CamSender sender(stationId);
    EgoReport report = goodReport();
    report.accuracyMeters = 25.0;

    EXPECT_FALSE(sender.update(report, at(0.0)).has_value());
    EXPECT_EQ(sender.lastSuppression(), CamSuppression::positionTooCoarse);
}

/**
 * Ohne bekannte Genauigkeit wird nicht gesendet
 */
TEST(CamSender, UnknownAccuracyIsNotSent)
{
    CamSender sender(stationId);
    EgoReport report = goodReport();
    report.accuracyMeters = std::nullopt;

    EXPECT_FALSE(sender.update(report, at(0.0)).has_value());
    EXPECT_EQ(sender.lastSuppression(), CamSuppression::positionTooCoarse);
}

TEST(CamSender, BelowMinimumIntervalNothingIsSent)
{
    CamSender sender(stationId);
    ASSERT_TRUE(sender.update(goodReport(), at(0.0)).has_value());

    EgoReport moved = goodReport();
    moved.position = movedNorth(moved.position, 50.0);
    EXPECT_FALSE(sender.update(moved, at(0.05)).has_value());
    EXPECT_EQ(sender.lastSuppression(), CamSuppression::tooSoon);
}

TEST(CamSender, UnchangedStateIsNotRepeatedBeforeMaximumInterval)
{
    CamSender sender(stationId);
    ASSERT_TRUE(sender.update(goodReport(), at(0.0)).has_value());

    EXPECT_FALSE(sender.update(goodReport(), at(0.5)).has_value());
    EXPECT_EQ(sender.lastSuppression(), CamSuppression::noChange);
}

TEST(CamSender, MaximumIntervalTriggersWithoutAnyChange)
{
    CamSender sender(stationId);
    ASSERT_TRUE(sender.update(goodReport(), at(0.0)).has_value());

    EXPECT_TRUE(sender.update(goodReport(), at(1.0)).has_value());
    EXPECT_EQ(sender.sentCount(), 2u);
}

TEST(CamSender, PositionChangeTriggers)
{
    CamSender sender(stationId);
    ASSERT_TRUE(sender.update(goodReport(), at(0.0)).has_value());

    EgoReport moved = goodReport();
    moved.position = movedNorth(moved.position, 3.0);
    EXPECT_FALSE(sender.update(moved, at(0.2)).has_value()) << "3 m sind unter der Schwelle";

    moved.position = movedNorth(goodReport().position, 5.0);
    EXPECT_TRUE(sender.update(moved, at(0.4)).has_value()) << "5 m sind darüber";
}

TEST(CamSender, HeadingChangeTriggers)
{
    CamSender sender(stationId);
    ASSERT_TRUE(sender.update(goodReport(), at(0.0)).has_value());

    EgoReport turned = goodReport();
    turned.headingDeg = 93.0;
    EXPECT_FALSE(sender.update(turned, at(0.2)).has_value()) << "3 Grad sind unter der Schwelle";

    turned.headingDeg = 96.0;
    EXPECT_TRUE(sender.update(turned, at(0.4)).has_value()) << "6 Grad sind darüber";
}

/**
 * Der Sprung über Nord darf nicht als 350-Grad-Wende gelten
 */
TEST(CamSender, HeadingChangeAcrossNorthIsSmall)
{
    CamSender sender(stationId);
    EgoReport report = goodReport();
    report.headingDeg = 359.0;
    ASSERT_TRUE(sender.update(report, at(0.0)).has_value());

    report.headingDeg = 1.0;
    EXPECT_FALSE(sender.update(report, at(0.2)).has_value());
    EXPECT_EQ(sender.lastSuppression(), CamSuppression::noChange);
}

TEST(CamSender, SpeedChangeTriggers)
{
    CamSender sender(stationId);
    ASSERT_TRUE(sender.update(goodReport(), at(0.0)).has_value());

    EgoReport faster = goodReport();
    faster.speedMps = 5.3;
    EXPECT_FALSE(sender.update(faster, at(0.2)).has_value()) << "0,3 m/s sind unter der Schwelle";

    faster.speedMps = 5.8;
    EXPECT_TRUE(sender.update(faster, at(0.4)).has_value()) << "0,8 m/s sind darüber";
}

/**
 * Im Stand ist der GNSS-Kurs Rauschen und gehört nicht in die CAM
 */
TEST(CamSender, HeadingIsOmittedWhenStandingStill)
{
    CamSender sender(stationId);
    EgoReport report = goodReport();
    report.speedMps = 0.2;
    report.headingDeg = 90.0;
    report.headingTrusted = false;

    const auto state = sender.update(report, at(0.0));
    ASSERT_TRUE(state.has_value());
    EXPECT_FALSE(state->headingDeg.has_value());
}

TEST(CamSender, TrustedHeadingIsKeptWhenStandingStill)
{
    CamSender sender(stationId);
    EgoReport report = goodReport();
    report.speedMps = 0.2;
    report.headingDeg = 90.0;
    report.headingTrusted = true;

    const auto state = sender.update(report, at(0.0));
    ASSERT_TRUE(state.has_value());
    ASSERT_TRUE(state->headingDeg.has_value());
    EXPECT_NEAR(*state->headingDeg, 90.0, 1e-9);
}

/**
 * Wird der Kurs verlässlich (oder umgekehrt), ist das eine Meldung wert
 */
TEST(CamSender, HeadingBecomingAvailableTriggers)
{
    CamSender sender(stationId);
    EgoReport standing = goodReport();
    standing.speedMps = 0.2;
    ASSERT_TRUE(sender.update(standing, at(0.0)).has_value());

    EgoReport rolling = standing;
    rolling.speedMps = 1.0;
    const auto state = sender.update(rolling, at(0.2));
    ASSERT_TRUE(state.has_value());
    EXPECT_TRUE(state->headingDeg.has_value());
}

TEST(CamSender, YawRateIsPassedThrough)
{
    CamSender sender(stationId);
    EgoReport report = goodReport();
    report.yawRateDegPerSec = -8.5;

    const auto state = sender.update(report, at(0.0));
    ASSERT_TRUE(state.has_value());
    ASSERT_TRUE(state->yawRateDegPerSec.has_value());
    EXPECT_NEAR(*state->yawRateDegPerSec, -8.5, 1e-9);
}

/**
 * Die Rolle entscheidet, als was sich die Station meldet – samt passender Maße
 */
TEST(CamSender, StationTypeSetsDimensions)
{
    CamSender sender(stationId, citsbike::StationType::pedestrian);
    const auto state = sender.update(goodReport(), at(0.0));
    ASSERT_TRUE(state.has_value());
    EXPECT_EQ(state->stationType, citsbike::StationType::pedestrian);
    EXPECT_NEAR(state->lengthMeters, 0.5, 1e-9);
    EXPECT_NEAR(state->widthMeters, 0.5, 1e-9);
}

/**
 * Bei zügiger Fahrt darf die Rate die Obergrenze der Norm nicht überschreiten:
 * zwischen zwei CAMs liegen mindestens 100 ms, also höchstens 10 je Sekunde
 */
TEST(CamSender, RateStaysWithinTenPerSecond)
{
    CamSender sender(stationId);
    EgoReport report = goodReport();
    report.speedMps = 10.0;

    // 50 Hz Positionsmeldungen über 2 s, jede mit großem Positionssprung
    for (int iFor1 = 0; iFor1 < 100; ++iFor1) {
        report.position = movedNorth(goodReport().position, iFor1 * 10.0);
        sender.update(report, at(iFor1 * 0.02));
    }
    // 2 s bei höchstens 10 Hz, plus die erste Nachricht
    EXPECT_LE(sender.sentCount(), 21u);
    EXPECT_GE(sender.sentCount(), 19u);
}

/**
 * Befund aus dem Trockentest an einer echten Fahrt (docs/senden.md): Das Smartphone liefert die
 * Standorte nicht exakt im Sekundentakt, sondern mit 985 bis 1000 ms Abstand. Lag die Obergrenze
 * bei genau 1 s, griff der Zeitablauf bei einem Abstand von 985 ms nicht – der nächste Standort
 * kam erst 985 ms später, und die Lücke wurde fast 2 s lang. Die Norm erlaubt 1 s.
 *
 * Deshalb liegt maximumInterval unter der Taktzeit des Smartphones.
 */
TEST(CamSender, HoldsTheLimitWithRealWorldInputJitter)
{
    CamSender sender(stationId);
    EgoReport standing = goodReport();
    // Stehendes Rad: nur der Zeitablauf kann auslösen
    standing.speedMps = 0.0;
    standing.headingTrusted = true;

    // So kamen die Standorte in der aufgezeichneten Fahrt wirklich
    std::vector<double> sendTimes;
    double seconds = 0.0;
    for (int iFor1 = 0; iFor1 < 20; ++iFor1) {
        if (sender.update(standing, at(seconds))) {
            sendTimes.push_back(seconds);
        }
        seconds += 0.985;
    }

    ASSERT_GE(sendTimes.size(), 2u);
    double longestGap = 0.0;
    for (std::size_t iFor1 = 1; iFor1 < sendTimes.size(); ++iFor1) {
        longestGap = std::max(longestGap, sendTimes[iFor1] - sendTimes[iFor1 - 1]);
    }
    EXPECT_LE(longestGap, 1.0 + 1e-9) << "Lücke von " << longestGap << " s – die Norm erlaubt 1 s";
}

/**
 * Mit 2 Hz Eingabe hält die Obergrenze. Das ist die Gegenprobe zum Befund darüber und
 * zeigt, woran es liegt: an der Eingaberate, nicht an den Regeln.
 */
TEST(CamSender, TwoHertzInputHoldsTheOneSecondLimit)
{
    CamSender sender(stationId);
    EgoReport standing = goodReport();
    standing.speedMps = 0.0;
    standing.headingTrusted = true;

    std::vector<double> sendTimes;
    for (int iFor1 = 0; iFor1 < 20; ++iFor1) {
        const double seconds = iFor1 * 0.5;
        if (sender.update(standing, at(seconds))) {
            sendTimes.push_back(seconds);
        }
    }

    ASSERT_GE(sendTimes.size(), 2u);
    for (std::size_t iFor1 = 1; iFor1 < sendTimes.size(); ++iFor1) {
        EXPECT_LE(sendTimes[iFor1] - sendTimes[iFor1 - 1], 1.0 + 1e-9);
    }
}

/**
 * Zählt die Auslöser mit, damit sich eine Fahrt auswerten lässt
 */
TEST(CamSender, CountsTriggersAndSuppressions)
{
    CamSender sender(stationId);
    ASSERT_TRUE(sender.update(goodReport(), at(0.0)).has_value());
    EXPECT_EQ(sender.lastTrigger(), CamTrigger::first);

    EgoReport moved = goodReport();
    moved.position = movedNorth(moved.position, 10.0);
    ASSERT_TRUE(sender.update(moved, at(0.2)).has_value());
    EXPECT_EQ(sender.lastTrigger(), CamTrigger::position);

    EXPECT_FALSE(sender.update(moved, at(0.25)).has_value());
    EXPECT_FALSE(sender.update(moved, at(0.5)).has_value());

    EgoReport coarse = moved;
    coarse.accuracyMeters = 50.0;
    EXPECT_FALSE(sender.update(coarse, at(0.7)).has_value());

    const auto& statistics = sender.statistics();
    EXPECT_EQ(statistics.sent, 2u);
    EXPECT_EQ(statistics.byFirst, 1u);
    EXPECT_EQ(statistics.byPosition, 1u);
    EXPECT_EQ(statistics.suppressedTooSoon, 1u);
    EXPECT_EQ(statistics.suppressedNoChange, 1u);
    EXPECT_EQ(statistics.suppressedTooCoarse, 1u);
    EXPECT_EQ(statistics.suppressed(), 3u);
}

/**
 * Die Güte von Kurs und Tempo wird übernommen, wenn die Quelle sie liefert –
 * die Fahrt-Aufzeichnung tut das, die Live-Meldung noch nicht
 */
TEST(CamSender, PassesThroughSpeedAndHeadingAccuracy)
{
    CamSender sender(stationId);
    EgoReport report = goodReport();
    report.speedAccuracyMps = 0.4;
    report.headingAccuracyDeg = 8.0;

    const auto state = sender.update(report, at(0.0));
    ASSERT_TRUE(state.has_value());
    EXPECT_NEAR(state->speedConfidenceMps, 0.4, 1e-9);
    EXPECT_NEAR(state->headingConfidenceDeg, 8.0, 1e-9);
}
