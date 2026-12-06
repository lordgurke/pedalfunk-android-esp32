// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <charconv>
#include <cstdint>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace citsbike::fixtures
{

/**
 * Hex-Text der Fixtures als Bytes. Ungerade Länge oder fremde Zeichen sind ein Fehler im Fixture
 * und werfen, statt still falsch zu dekodieren.
 */
inline std::vector<std::uint8_t> fromHex(std::string_view hex)
{
    if (hex.size() % 2 != 0) {
        throw std::invalid_argument("Hex-Text mit ungerader Länge");
    }
    std::vector<std::uint8_t> bytes(hex.size() / 2);
    for (std::size_t iFor1 = 0; iFor1 < bytes.size(); ++iFor1) {
        const char* begin = hex.data() + 2 * iFor1;
        const auto [end, error] = std::from_chars(begin, begin + 2, bytes[iFor1], 16);
        if (error != std::errc() || end != begin + 2) {
            throw std::invalid_argument("Kein Hex-Text: " + std::string(begin, 2));
        }
    }
    return bytes;
}

} // namespace citsbike::fixtures
