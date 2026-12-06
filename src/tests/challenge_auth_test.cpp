// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "challenge_auth.hpp"
#include <gtest/gtest.h>
#include <cstdio>
#include <fstream>

using namespace citsbike;
using namespace std::chrono_literals;

namespace
{

const std::vector<std::uint8_t> psk(32, 0x42);

} // namespace

TEST(ChallengeAuth, HmacMatchesRfc4231TestCase2)
{
    const std::string key = "Jefe";
    const std::string data = "what do ya want for nothing?";
    const auto mac = ChallengeAuthenticator::computeResponse(
        std::span(reinterpret_cast<const std::uint8_t*>(key.data()), key.size()),
        std::span(reinterpret_cast<const std::uint8_t*>(data.data()), data.size()));
    const std::vector<std::uint8_t> expected {
        0x5b, 0xdc, 0xc1, 0x46, 0xbf, 0x60, 0x75, 0x4e, 0x6a, 0x04, 0x24, 0x26, 0x08, 0x95, 0x75, 0xc7,
        0x5a, 0x00, 0x3f, 0x08, 0x9d, 0x27, 0x39, 0x83, 0x9d, 0xec, 0x58, 0xb9, 0x64, 0xec, 0x38, 0x43,
    };
    EXPECT_EQ(mac, expected);
}

TEST(ChallengeAuth, CorrectResponseAuthenticates)
{
    ChallengeAuthenticator authenticator(psk);
    const auto now = ChallengeAuthenticator::Clock::time_point {};
    const auto challenge = authenticator.issueChallenge("dev1", now);
    ASSERT_TRUE(challenge.has_value());
    EXPECT_EQ(challenge->size(), ChallengeAuthenticator::challengeSize);

    const auto response = ChallengeAuthenticator::computeResponse(psk, *challenge);
    EXPECT_TRUE(authenticator.verifyResponse("dev1", response, now + 1s));
    EXPECT_TRUE(authenticator.isAuthenticated("dev1"));
    EXPECT_FALSE(authenticator.isAuthenticated("dev2"));

    authenticator.revoke("dev1");
    EXPECT_FALSE(authenticator.anyAuthenticated());
}

TEST(ChallengeAuth, ChallengeIsSingleUseAndExpires)
{
    ChallengeAuthenticator authenticator(psk);
    const auto now = ChallengeAuthenticator::Clock::time_point {};

    const auto challenge = authenticator.issueChallenge("dev1", now);
    const auto response = ChallengeAuthenticator::computeResponse(psk, *challenge);
    EXPECT_TRUE(authenticator.verifyResponse("dev1", response, now));
    // Wiederholung (Replay) derselben Antwort
    EXPECT_FALSE(authenticator.verifyResponse("dev1", response, now));

    const auto late = authenticator.issueChallenge("dev2", now);
    EXPECT_FALSE(authenticator.verifyResponse("dev2", ChallengeAuthenticator::computeResponse(psk, *late), now + 60s));
}

TEST(ChallengeAuth, WrongKeyAndResponseOfOtherClientFail)
{
    ChallengeAuthenticator authenticator(psk);
    const auto now = ChallengeAuthenticator::Clock::time_point {};
    const std::vector<std::uint8_t> wrongKey(32, 0x13);

    const auto challenge = authenticator.issueChallenge("dev1", now);
    EXPECT_FALSE(authenticator.verifyResponse("dev1", ChallengeAuthenticator::computeResponse(wrongKey, *challenge), now));

    const auto otherChallenge = authenticator.issueChallenge("dev2", now);
    EXPECT_FALSE(authenticator.verifyResponse("dev3", ChallengeAuthenticator::computeResponse(psk, *otherChallenge), now));
}

TEST(ChallengeAuth, LockoutAfterRepeatedFailures)
{
    ChallengeAuthenticator authenticator(psk, { 30s, 3, 60s });
    const auto now = ChallengeAuthenticator::Clock::time_point {};
    const std::vector<std::uint8_t> garbage(32, 0x00);

    for (int iFor1 = 0; iFor1 < 3; ++iFor1) {
        authenticator.issueChallenge("dev1", now);
        EXPECT_FALSE(authenticator.verifyResponse("dev1", garbage, now));
    }
    EXPECT_FALSE(authenticator.issueChallenge("dev1", now + 10s).has_value());
    EXPECT_TRUE(authenticator.issueChallenge("dev1", now + 61s).has_value());
}

TEST(ChallengeAuth, RejectsShortKey)
{
    EXPECT_THROW(ChallengeAuthenticator(std::vector<std::uint8_t>(8, 1)), std::invalid_argument);
}

TEST(ChallengeAuth, LoadsHexPskFile)
{
    const std::string path = testing::TempDir() + "psk-test.hex";
    {
        std::ofstream file(path);
        file << "00112233445566778899aabbccddeeff\n0011 2233\n";
    }
    const auto loaded = loadPskFile(path);
    ASSERT_EQ(loaded.size(), 20u);
    EXPECT_EQ(loaded[0], 0x00);
    EXPECT_EQ(loaded[15], 0xFF);
    EXPECT_EQ(loaded[19], 0x33);
    std::remove(path.c_str());

    EXPECT_THROW(loadPskFile("/nonexistent/psk"), std::runtime_error);
}
