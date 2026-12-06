// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "crc32.hpp"
#include <array>

namespace citsbike
{

namespace
{

constexpr std::array<std::uint32_t, 256> createTable()
{
    std::array<std::uint32_t, 256> table {};
    for (std::uint32_t iFor1 = 0; iFor1 < table.size(); ++iFor1) {
        std::uint32_t value = iFor1;
        for (int iFor2 = 0; iFor2 < 8; ++iFor2) {
            value = (value & 1) ? (value >> 1) ^ 0xEDB88320u : value >> 1;
        }
        table[iFor1] = value;
    }
    return table;
}

constexpr std::array<std::uint32_t, 256> crcTable = createTable();

} // namespace

std::uint32_t crc32(std::span<const std::uint8_t> data)
{
    std::uint32_t crc = 0xFFFFFFFFu;
    for (const std::uint8_t byte : data) {
        crc = crcTable[(crc ^ byte) & 0xFF] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

} // namespace citsbike
