// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

/*
 * Leser der Fahrt-Aufzeichnung, geprüft gegen das Format aus RideLog.kt und tools/ride/ride.py.
 */

#include "ride_log.hpp"
#include <gtest/gtest.h>
#include <string>

using namespace citsbike;

namespace
{

const std::string header = "# citsbike-ride 1\n";

std::string withHeader(const std::string& body)
{
    return header + "H,1762000000000,1000000000,Testgerät,1.2.3\n" + body;
}

} // namespace

TEST(RideLog, ReadsPositionsWithAllAccuracies)
{
    const auto track = parseRideLog(withHeader(
        "G,1000000000,51.2580566,7.1545078,5.00,305.9,4.0,0.5,10.0,180.5\n"
        "G,2000000000,51.2581000,7.1544000,5.20,306.2,3.5,0.4,8.0,181.0\n"));

    ASSERT_EQ(track.fixes.size(), 2u);
    EXPECT_EQ(track.device, "Testgerät");
    EXPECT_EQ(track.appVersion, "1.2.3");
    EXPECT_EQ(track.startUnixMs, 1762000000000);
    EXPECT_EQ(track.skipped, 0u);

    const RideFix& first = track.fixes.front();
    EXPECT_NEAR(first.timeSeconds, 0.0, 1e-9);
    EXPECT_NEAR(first.position.latitudeDeg, 51.2580566, 1e-9);
    EXPECT_NEAR(first.position.longitudeDeg, 7.1545078, 1e-9);
    ASSERT_TRUE(first.speedMps.has_value());
    EXPECT_NEAR(*first.speedMps, 5.0, 1e-9);
    ASSERT_TRUE(first.bearingDeg.has_value());
    EXPECT_NEAR(*first.bearingDeg, 305.9, 1e-9);
    ASSERT_TRUE(first.accuracyMeters.has_value());
    EXPECT_NEAR(*first.accuracyMeters, 4.0, 1e-9);
    // Diese beiden ignoriert das Python-Werkzeug, der Sendepfad braucht sie
    ASSERT_TRUE(first.speedAccuracyMps.has_value());
    EXPECT_NEAR(*first.speedAccuracyMps, 0.5, 1e-9);
    ASSERT_TRUE(first.bearingAccuracyDeg.has_value());
    EXPECT_NEAR(*first.bearingAccuracyDeg, 10.0, 1e-9);
    ASSERT_TRUE(first.altitudeMeters.has_value());
    EXPECT_NEAR(*first.altitudeMeters, 180.5, 1e-9);

    EXPECT_NEAR(track.fixes.back().timeSeconds, 1.0, 1e-9);
    EXPECT_NEAR(track.durationSeconds(), 1.0, 1e-9);
}

/**
 * Die F-Zeile gehört zum vorhergehenden Standort
 */
TEST(RideLog, FusedHeadingBelongsToPrecedingFix)
{
    const auto track = parseRideLog(withHeader(
        "G,1000000000,51.25,7.15,5.00,300.0,4.0,0.5,10.0,180.0\n"
        "F,1000000000,302.5,1,-8.5,left\n"));

    ASSERT_EQ(track.fixes.size(), 1u);
    const RideFix& fix = track.fixes.front();
    ASSERT_TRUE(fix.fusedHeadingDeg.has_value());
    EXPECT_NEAR(*fix.fusedHeadingDeg, 302.5, 1e-9);
    EXPECT_TRUE(fix.headingTrusted);
    ASSERT_TRUE(fix.yawRateDegPerSec.has_value());
    EXPECT_NEAR(*fix.yawRateDegPerSec, -8.5, 1e-9);

    // Verlässlicher fusionierter Kurs schlägt den des GNSS
    ASSERT_TRUE(fix.heading().has_value());
    EXPECT_NEAR(*fix.heading(), 302.5, 1e-9);
}

TEST(RideLog, UntrustedFusedHeadingFallsBackToGnss)
{
    const auto track = parseRideLog(withHeader(
        "G,1000000000,51.25,7.15,5.00,300.0,4.0,,,\n"
        "F,1000000000,302.5,0,-8.5,none\n"));

    ASSERT_EQ(track.fixes.size(), 1u);
    const RideFix& fix = track.fixes.front();
    EXPECT_FALSE(fix.headingTrusted);
    ASSERT_TRUE(fix.heading().has_value());
    EXPECT_NEAR(*fix.heading(), 300.0, 1e-9);
    // Leere Felder sind erlaubt und bedeuten "unbekannt"
    EXPECT_FALSE(fix.speedAccuracyMps.has_value());
    EXPECT_FALSE(fix.bearingAccuracyDeg.has_value());
}

/**
 * Ältere Aufzeichnungen haben die Güte von Tempo und Kurs noch nicht
 */
TEST(RideLog, AcceptsShortPositionLines)
{
    const auto track = parseRideLog(withHeader("G,1000000000,51.25,7.15,5.00,300.0,4.0\n"));
    ASSERT_EQ(track.fixes.size(), 1u);
    EXPECT_FALSE(track.fixes.front().speedAccuracyMps.has_value());
    EXPECT_EQ(track.skipped, 0u);
}

TEST(RideLog, SkipsBrokenLinesAndCountsThem)
{
    const auto track = parseRideLog(withHeader(
        "G,1000000000,51.25,7.15,5.00,300.0,4.0\n"
        "G,2000000000,999.0,7.15,5.00,300.0,4.0\n"        // Breite außerhalb des Bereichs
        "G,3000000000,51.25,7.15,keine-zahl,300.0,4.0\n"  // unlesbares Feld
        "G,4000000000\n"                                  // zu wenige Felder
        "X,5000000000,irgendwas\n"                        // unbekannte Art: wird übergangen
        "G,6000000000,51.26,7.16,5.00,300.0,4.0\n"));

    EXPECT_EQ(track.fixes.size(), 2u);
    EXPECT_EQ(track.skipped, 3u);
}

TEST(RideLog, RejectsFilesWithoutHeader)
{
    EXPECT_THROW(parseRideLog("G,1000000000,51.25,7.15,5.00,300.0,4.0\n"), std::runtime_error);
    EXPECT_THROW(parseRideLog(""), std::runtime_error);
}

/**
 * Die Zeit beginnt beim ersten Datensatz, nicht bei der rohen Nanosekundenzahl
 */
TEST(RideLog, TimeStartsAtTheFirstRecord)
{
    const auto track = parseRideLog(header
        + "G,500000000000,51.25,7.15,5.00,300.0,4.0\n"
          "G,502000000000,51.26,7.16,5.00,300.0,4.0\n");

    ASSERT_EQ(track.fixes.size(), 2u);
    EXPECT_NEAR(track.fixes.front().timeSeconds, 0.0, 1e-9);
    EXPECT_NEAR(track.fixes.back().timeSeconds, 2.0, 1e-9);
}

/**
 * Was der Sendepfad daraus macht: eine Positionsmeldung wie zur Fahrtzeit
 */
TEST(RideLog, ConvertsToEgoReport)
{
    const auto track = parseRideLog(withHeader(
        "G,1000000000,51.25,7.15,5.00,300.0,4.0,0.5,10.0,180.0\n"
        "F,1000000000,302.5,1,-8.5,left\n"));
    ASSERT_EQ(track.fixes.size(), 1u);

    const EgoReport report = track.fixes.front().toEgoReport(0.3);
    EXPECT_NEAR(report.position.latitudeDeg, 51.25, 1e-9);
    ASSERT_TRUE(report.headingDeg.has_value());
    EXPECT_NEAR(*report.headingDeg, 302.5, 1e-9);
    EXPECT_TRUE(report.headingTrusted);
    ASSERT_TRUE(report.speedAccuracyMps.has_value());
    EXPECT_NEAR(*report.speedAccuracyMps, 0.5, 1e-9);
    ASSERT_TRUE(report.headingAccuracyDeg.has_value());
    EXPECT_NEAR(*report.headingAccuracyDeg, 10.0, 1e-9);
    ASSERT_TRUE(report.yawRateDegPerSec.has_value());
    EXPECT_NEAR(*report.yawRateDegPerSec, -8.5, 1e-9);
    EXPECT_NEAR(report.ageSeconds, 0.3, 1e-9);

    // Und die Meldung muss den Prüfungen des Projekts genügen
    EXPECT_FALSE(validateEgoReport(report, EgoReportLimits {}).has_value());
}
