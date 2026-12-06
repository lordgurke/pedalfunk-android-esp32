// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "challenge_auth.hpp"
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <cctype>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace citsbike
{

namespace
{

constexpr std::size_t minimumPskSize = 16;

} // namespace

ChallengeAuthenticator::ChallengeAuthenticator(std::vector<std::uint8_t> psk, const Parameters& parameters) :
    psk_(std::move(psk)),
    parameters_(parameters)
{
    if (psk_.size() < minimumPskSize) {
        throw std::invalid_argument("PSK zu kurz (mindestens 16 Byte)");
    }
}

std::vector<std::uint8_t> ChallengeAuthenticator::computeResponse(std::span<const std::uint8_t> psk, std::span<const std::uint8_t> challenge)
{
    std::vector<std::uint8_t> response(responseSize);
    unsigned int length = 0;
    if (!HMAC(EVP_sha256(), psk.data(), static_cast<int>(psk.size()), challenge.data(), challenge.size(), response.data(), &length)
        || length != responseSize) {
        throw std::runtime_error("HMAC-Berechnung fehlgeschlagen");
    }
    return response;
}

bool ChallengeAuthenticator::isLocked(const std::string& clientId, Clock::time_point now)
{
    const auto entry = failures_.find(clientId);
    if (entry == failures_.end() || !entry->second.lockedUntil) {
        return false;
    }
    if (now >= *entry->second.lockedUntil) {
        failures_.erase(entry);
        return false;
    }
    return true;
}

void ChallengeAuthenticator::registerFailure(const std::string& clientId, Clock::time_point now)
{
    FailureState& state = failures_[clientId];
    if (++state.failures >= parameters_.maxFailures) {
        state.lockedUntil = now + parameters_.lockoutDuration;
    }
}

std::optional<std::vector<std::uint8_t>> ChallengeAuthenticator::issueChallenge(const std::string& clientId, Clock::time_point now)
{
    if (isLocked(clientId, now)) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> challenge(challengeSize);
    if (RAND_bytes(challenge.data(), static_cast<int>(challenge.size())) != 1) {
        throw std::runtime_error("Zufallszahlen nicht verfügbar");
    }
    pending_[clientId] = PendingChallenge { challenge, now };
    return challenge;
}

bool ChallengeAuthenticator::verifyResponse(const std::string& clientId, std::span<const std::uint8_t> response, Clock::time_point now)
{
    if (isLocked(clientId, now)) {
        return false;
    }
    const auto entry = pending_.find(clientId);
    if (entry == pending_.end()) {
        registerFailure(clientId, now);
        return false;
    }
    // Einmalig verwendbar – auch bei Fehlschlag verbraucht
    const PendingChallenge pending = std::move(entry->second);
    pending_.erase(entry);

    const bool expired = now - pending.issued > parameters_.challengeLifetime;
    const std::vector<std::uint8_t> expected = computeResponse(psk_, pending.challenge);
    const bool matches = response.size() == expected.size()
        && CRYPTO_memcmp(response.data(), expected.data(), expected.size()) == 0;

    if (expired || !matches) {
        registerFailure(clientId, now);
        return false;
    }
    failures_.erase(clientId);
    authenticated_.insert(clientId);
    return true;
}

bool ChallengeAuthenticator::isAuthenticated(const std::string& clientId) const
{
    return authenticated_.contains(clientId);
}

void ChallengeAuthenticator::revoke(const std::string& clientId)
{
    authenticated_.erase(clientId);
    pending_.erase(clientId);
}

std::vector<std::uint8_t> loadPskFile(const std::string& path)
{
    std::ifstream file(path);
    if (!file) {
        throw std::runtime_error("PSK-Datei nicht lesbar: " + path);
    }
    std::ostringstream content;
    content << file.rdbuf();

    std::string hex;
    for (const char character : content.str()) {
        if (!std::isspace(static_cast<unsigned char>(character))) {
            hex.push_back(character);
        }
    }
    if (hex.size() % 2 != 0) {
        throw std::runtime_error("PSK-Datei: ungerade Anzahl Hex-Zeichen");
    }

    std::vector<std::uint8_t> psk;
    psk.reserve(hex.size() / 2);
    for (std::size_t iFor1 = 0; iFor1 < hex.size(); iFor1 += 2) {
        const auto nibble = [](char character) -> int {
            if (character >= '0' && character <= '9') return character - '0';
            if (character >= 'a' && character <= 'f') return character - 'a' + 10;
            if (character >= 'A' && character <= 'F') return character - 'A' + 10;
            return -1;
        };
        const int high = nibble(hex[iFor1]);
        const int low = nibble(hex[iFor1 + 1]);
        if (high < 0 || low < 0) {
            throw std::runtime_error("PSK-Datei: ungültiges Hex-Zeichen");
        }
        psk.push_back(static_cast<std::uint8_t>((high << 4) | low));
    }
    return psk;
}

} // namespace citsbike
