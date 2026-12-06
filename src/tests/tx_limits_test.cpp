// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

/*
 * Grenzprüfung der Sendefirmware (firmware/esp32c5/tx/tx_limits.c). Hier fällt die Entscheidung,
 * ob ein Rahmen über die Luft darf – nach ETSI EN 302 571, Abschnitt 4.2.10.
 *
 * Die Prüfung liegt im Gerät und nicht in der App, damit eine fehlerhafte App die Grenzen nicht
 * aushebeln kann. Deshalb wird sie hier so genau geprüft.
 */

#include "tx_limits.h"
#include "air_time.hpp"
#include <gtest/gtest.h>

namespace
{

constexpr std::size_t camFrameBytes = 208;

tx_limits_t makeLimits(std::uint32_t minimumOffUs = 100000, std::uint16_t maximumPermille = 30)
{
    tx_limits_config_t config {};
    config.minimum_off_time_us = minimumOffUs;
    config.maximum_duty_permille = maximumPermille;
    tx_limits_t limits {};
    tx_limits_init(&limits, &config);
    tx_limits_set_enabled(&limits, true);
    return limits;
}

} // namespace

/**
 * Die Luftzeit muss dieselbe sein wie in C++, sonst rechnen App und Gerät verschieden
 */
TEST(TxLimits, AirTimeAgreesWithTheCppImplementation)
{
    for (const std::size_t size : { std::size_t { 0 }, std::size_t { 1 }, std::size_t { 100 },
                                    std::size_t { 208 }, std::size_t { 400 }, std::size_t { 2404 } }) {
        EXPECT_EQ(tx_air_time_us(size),
                  citsbike::dot11pAirTimeMicroseconds(size, citsbike::Dot11pDataRate::qpskHalf))
            << "bei " << size << " Byte";
    }
}

TEST(TxLimits, NothingIsSentWhileDisabled)
{
    tx_limits_t limits = makeLimits();
    tx_limits_set_enabled(&limits, false);
    EXPECT_EQ(tx_limits_check(&limits, camFrameBytes, 1000000), TX_REJECTED_DISABLED);
    EXPECT_FALSE(tx_limits_enabled(&limits));
}

TEST(TxLimits, FirstFrameIsAllowed)
{
    const tx_limits_t limits = makeLimits();
    EXPECT_EQ(tx_limits_check(&limits, camFrameBytes, 0), TX_ALLOWED);
}

/**
 * Toff: Vor Ablauf des Mindestabstands wird abgelehnt, danach erlaubt
 */
TEST(TxLimits, EnforcesMinimumOffTime)
{
    tx_limits_t limits = makeLimits(100000);
    tx_limits_record(&limits, camFrameBytes, 1000000);

    EXPECT_EQ(tx_limits_check(&limits, camFrameBytes, 1000000 + 99999), TX_REJECTED_TOO_SOON);
    EXPECT_EQ(tx_limits_check(&limits, camFrameBytes, 1000000 + 100000), TX_ALLOWED);
}

/**
 * Ein zu langer Rahmen reißt Ton. Bei QPSK 1/2 passen rund 2400 Byte in 4 ms,
 * darüber muss abgelehnt werden.
 */
TEST(TxLimits, RejectsFramesWhoseAirTimeExceedsFourMilliseconds)
{
    const tx_limits_t limits = makeLimits();
    EXPECT_EQ(tx_limits_check(&limits, 2000, 0), TX_ALLOWED);
    EXPECT_EQ(tx_limits_check(&limits, 100000, 0), TX_REJECTED_LENGTH);

    // Die Schwelle liegt dort, wo die Luftzeit 4 ms übersteigt
    std::size_t largest = 0;
    for (std::size_t size = 1; size < 5000; ++size) {
        if (tx_air_time_us(size) <= TX_MAX_ON_TIME_US) {
            largest = size;
        }
    }
    EXPECT_EQ(tx_limits_check(&limits, largest, 0), TX_ALLOWED) << "größte erlaubte Länge " << largest;
    EXPECT_EQ(tx_limits_check(&limits, largest + 1, 0), TX_REJECTED_LENGTH);
}

/**
 * Duty Cycle: 3 % einer Sekunde sind 30 ms Luftzeit. Mit großen Rahmen muss die Grenze greifen,
 * und zwar genau dort – nicht früher und nicht später.
 */
TEST(TxLimits, EnforcesThreePercentDutyCycle)
{
    // Ohne Mindestabstand, damit allein der Duty Cycle begrenzt
    tx_limits_t limits = makeLimits(0, 30);
    const std::size_t bigFrame = 2000;
    const std::uint32_t airUs = tx_air_time_us(bigFrame);

    std::uint64_t now = 0;
    std::uint32_t sentAirUs = 0;
    int sent = 0;
    for (int iFor1 = 0; iFor1 < 40; ++iFor1) {
        if (tx_limits_check(&limits, bigFrame, now) == TX_ALLOWED) {
            tx_limits_record(&limits, bigFrame, now);
            sentAirUs += airUs;
            ++sent;
        }
        now += 10000;
    }

    // Alle Sendungen liegen in einem Fenster von 400 ms; erlaubt sind 30 ms Luftzeit
    EXPECT_LE(sentAirUs, 30000u);
    // Und es muss alles genutzt werden, was erlaubt ist: der nächste Rahmen hätte die Grenze gerissen
    EXPECT_GT(sentAirUs + airUs, 30000u);
    EXPECT_EQ(sent, static_cast<int>(30000 / airUs));
}

/**
 * Nach einer Sekunde ist das Fenster leer und es darf wieder gesendet werden
 */
TEST(TxLimits, WindowSlidesForward)
{
    tx_limits_t limits = makeLimits(0, 30);
    const std::size_t bigFrame = 2000;

    std::uint64_t now = 0;
    while (tx_limits_check(&limits, bigFrame, now) == TX_ALLOWED) {
        tx_limits_record(&limits, bigFrame, now);
        now += 1000;
    }
    EXPECT_EQ(tx_limits_check(&limits, bigFrame, now), TX_REJECTED_DUTY_CYCLE);

    // Eine Sekunde später zählt nichts davon mehr
    EXPECT_EQ(tx_limits_check(&limits, bigFrame, now + 1000001), TX_ALLOWED);
}

/**
 * Eine CAM mit 10 Hz muss durchgehen – sonst wäre die Firmware strenger als nötig
 */
TEST(TxLimits, CyclistCamAtTenHertzPassesForAFullMinute)
{
    tx_limits_t limits = makeLimits(100000, 30);
    int sent = 0;
    for (int iFor1 = 0; iFor1 < 600; ++iFor1) {
        const std::uint64_t now = static_cast<std::uint64_t>(iFor1) * 100000;
        if (tx_limits_check(&limits, camFrameBytes, now) == TX_ALLOWED) {
            tx_limits_record(&limits, camFrameBytes, now);
            ++sent;
        }
    }
    EXPECT_EQ(sent, 600) << "10 Hz über eine Minute müssen vollständig durchgehen";
    EXPECT_LE(tx_limits_duty_permille(&limits, 60000000), 10u);
}

/**
 * Der Ringpuffer darf nicht dazu führen, dass alte Sendungen den Duty Cycle verfälschen
 */
TEST(TxLimits, HistoryWrapAroundKeepsTheDutyCycleHonest)
{
    tx_limits_t limits = makeLimits(0, 1000);
    // Mehr Sendungen als Plätze im Ringpuffer
    for (int iFor1 = 0; iFor1 < TX_HISTORY_SIZE * 3; ++iFor1) {
        tx_limits_record(&limits, camFrameBytes, static_cast<std::uint64_t>(iFor1) * 1000);
    }
    // Der Puffer hält die letzten 64 Sendungen; alle liegen im Fenster
    const std::uint64_t now = static_cast<std::uint64_t>(TX_HISTORY_SIZE * 3) * 1000;
    const std::uint32_t expected = TX_HISTORY_SIZE * tx_air_time_us(camFrameBytes);
    EXPECT_EQ(tx_limits_duty_permille(&limits, now), expected * 1000 / TX_DUTY_CYCLE_WINDOW_US);
}

/**
 * Eine rückwärts laufende Uhr darf die Grenzen nicht aushebeln
 */
TEST(TxLimits, BackwardClockDoesNotAllowSending)
{
    tx_limits_t limits = makeLimits(100000);
    tx_limits_record(&limits, camFrameBytes, 5000000);
    EXPECT_EQ(tx_limits_check(&limits, camFrameBytes, 1000000), TX_REJECTED_TOO_SOON);
}

/**
 * Die Prüfung selbst verändert nichts – erst tx_limits_record() tut das
 */
TEST(TxLimits, CheckIsFreeOfSideEffects)
{
    tx_limits_t limits = makeLimits(100000);
    tx_limits_record(&limits, camFrameBytes, 0);
    for (int iFor1 = 0; iFor1 < 5; ++iFor1) {
        EXPECT_EQ(tx_limits_check(&limits, camFrameBytes, 50000), TX_REJECTED_TOO_SOON);
    }
    EXPECT_EQ(tx_limits_check(&limits, camFrameBytes, 100000), TX_ALLOWED);
    EXPECT_EQ(tx_limits_duty_permille(&limits, 100000), tx_air_time_us(camFrameBytes) * 1000 / TX_DUTY_CYCLE_WINDOW_US);
}
