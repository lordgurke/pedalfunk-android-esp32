// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cstdint>
#include <span>

namespace citsbike
{

/**
 * CRC-32 wie IEEE 802.3 und zlib (Polynom 0x04C11DB7 gespiegelt): FCS der 802.11-Frames
 * und Prüfsumme des USB-Protokolls zum ESP32 (docs/plan-esp32.md)
 */
std::uint32_t crc32(std::span<const std::uint8_t> data);

} // namespace citsbike
