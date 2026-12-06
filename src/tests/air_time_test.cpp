// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

/*
 * Luftzeit eines Rahmens im 10-MHz-Kanal. Sie entscheidet über Ton und Duty Cycle
 * nach EN 302 571, Abschnitt 4.2.10, und geht in die CBR-Schätzung ein.
 */

#include "air_time.hpp"
#include <gtest/gtest.h>

using namespace citsbike;

/**
 * Nachgerechnet für den Rahmen, den its-cam-pcap erzeugt: 204 Byte ohne FCS, 208 mit.
 * Bei 6 Mbit/s sind das (16 + 8*208 + 6) / 48 = 36 Symbole, also 40 + 36*8 = 328 µs.
 */
TEST(AirTime, MatchesHandCalculationForACyclistCam)
{
    EXPECT_EQ(dot11pAirTimeMicroseconds(208, Dot11pDataRate::qpskHalf), 328);
    EXPECT_EQ(dot11pAirTimeMicroseconds(208, Dot11pDataRate::bpskHalf), 608);
}

/**
 * Ein leerer Rahmen besteht nur aus Präambel, SIGNAL und einem aufgefüllten Symbol
 */
TEST(AirTime, SmallestFrameIsPreamblePlusOneSymbol)
{
    EXPECT_EQ(dot11pAirTimeMicroseconds(0, Dot11pDataRate::qpskHalf), 48);
}

/**
 * Das letzte Symbol wird aufgefüllt, die Zeit wächst also in Stufen von 8 µs
 */
TEST(AirTime, GrowsInWholeSymbols)
{
    const auto base = dot11pAirTimeMicroseconds(100, Dot11pDataRate::qpskHalf);
    for (std::size_t iFor1 = 1; iFor1 <= 5; ++iFor1) {
        const auto grown = dot11pAirTimeMicroseconds(100 + iFor1, Dot11pDataRate::qpskHalf);
        EXPECT_EQ((grown - base) % dot11pSymbolMicroseconds, 0) << "bei " << (100 + iFor1) << " Byte";
        EXPECT_GE(grown, base);
    }
}

/**
 * Höhere Rate heißt kürzere Luftzeit
 */
TEST(AirTime, HigherRateIsShorter)
{
    const auto slow = dot11pAirTimeMicroseconds(400, Dot11pDataRate::bpskHalf);
    const auto medium = dot11pAirTimeMicroseconds(400, Dot11pDataRate::qpskHalf);
    const auto fast = dot11pAirTimeMicroseconds(400, Dot11pDataRate::qam16Half);
    EXPECT_GT(slow, medium);
    EXPECT_GT(medium, fast);
}

/**
 * Die Grenze der Norm: Ton höchstens 4 ms. Ein voller 802.11-Rahmen muss sie bei den
 * üblichen Raten einhalten, sonst dürfte er gar nicht gesendet werden.
 */
TEST(AirTime, FullSizedFrameStaysBelowFourMilliseconds)
{
    // größter Rahmen, den die Firmware durchlässt
    EXPECT_LE(dot11pAirTimeMicroseconds(2400, Dot11pDataRate::qpskHalf), 4000);
    // bei der langsamsten Rate reicht es nicht mehr – das muss die Grenzprüfung abfangen
    EXPECT_GT(dot11pAirTimeMicroseconds(2400, Dot11pDataRate::bpskHalf), 4000);
}

/**
 * Eine CAM mit 10 Hz bleibt weit unter den erlaubten 3 % Duty Cycle
 */
TEST(AirTime, CyclistCamAtTenHertzIsWellBelowThreePercent)
{
    const auto perFrame = dot11pAirTimeMicroseconds(208, Dot11pDataRate::qpskHalf);
    const double dutyCyclePercent = perFrame * 10 / 10000.0;
    EXPECT_LT(dutyCyclePercent, 0.5);
    EXPECT_NEAR(dutyCyclePercent, 0.33, 0.01);
}
