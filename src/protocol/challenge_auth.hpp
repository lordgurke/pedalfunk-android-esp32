// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace citsbike
{

/**
 * Challenge-Response mit Pre-Shared Key: Antwort = HMAC-SHA256(PSK, Challenge).
 *
 * Clients werden über eine Kennung unterschieden (bei BLE der D-Bus-Pfad des Geräts).
 * Eine Challenge gilt einmalig und nur kurz; nach mehreren Fehlversuchen wird der
 * Client für eine Weile gesperrt.
 */
class ChallengeAuthenticator
{
public:
    using Clock = std::chrono::steady_clock;

    static constexpr std::size_t challengeSize = 16;
    static constexpr std::size_t responseSize = 32;

    struct Parameters
    {
        std::chrono::seconds challengeLifetime { 30 };
        unsigned maxFailures = 3;
        std::chrono::seconds lockoutDuration { 60 };
    };

    /**
     * @param psk mindestens 16 Byte
     * @throws std::invalid_argument bei zu kurzem Schlüssel
     */
    ChallengeAuthenticator(std::vector<std::uint8_t> psk, const Parameters& parameters);
    explicit ChallengeAuthenticator(std::vector<std::uint8_t> psk) : ChallengeAuthenticator(std::move(psk), Parameters {}) {}

    /**
     * Neue Zufalls-Challenge für einen Client (ersetzt eine offene)
     * @return nullopt, solange der Client gesperrt ist
     */
    std::optional<std::vector<std::uint8_t>> issueChallenge(const std::string& clientId, Clock::time_point now);

    /**
     * Prüft die Antwort auf die offene Challenge (einmalig verwendbar)
     */
    bool verifyResponse(const std::string& clientId, std::span<const std::uint8_t> response, Clock::time_point now);

    bool isAuthenticated(const std::string& clientId) const;
    bool anyAuthenticated() const { return !authenticated_.empty(); }
    void revoke(const std::string& clientId);

    /**
     * HMAC-SHA256 – auch vom Test und vom PSK-Werkzeug genutzt
     */
    static std::vector<std::uint8_t> computeResponse(std::span<const std::uint8_t> psk, std::span<const std::uint8_t> challenge);

private:
    struct PendingChallenge
    {
        std::vector<std::uint8_t> challenge;
        Clock::time_point issued;
    };

    struct FailureState
    {
        unsigned failures = 0;
        std::optional<Clock::time_point> lockedUntil;
    };

    bool isLocked(const std::string& clientId, Clock::time_point now);
    void registerFailure(const std::string& clientId, Clock::time_point now);

    std::vector<std::uint8_t> psk_;
    Parameters parameters_;
    std::map<std::string, PendingChallenge> pending_;
    std::map<std::string, FailureState> failures_;
    std::set<std::string> authenticated_;
};

/**
 * Liest einen PSK als Hex-String (Leerraum wird ignoriert)
 * @throws std::runtime_error bei Lese-/Formatfehlern
 */
std::vector<std::uint8_t> loadPskFile(const std::string& path);

} // namespace citsbike
