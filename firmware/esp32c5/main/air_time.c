// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "air_time.h"

uint32_t air_time_us(size_t frame_bytes, unsigned bits_per_symbol)
{
    if (bits_per_symbol == 0) {
        return 0;
    }
    const size_t bits = AIR_SERVICE_BITS + 8 * frame_bytes + AIR_TAIL_BITS;
    // Das letzte Symbol wird aufgefüllt
    const size_t symbols = (bits + bits_per_symbol - 1) / bits_per_symbol;
    return (uint32_t)(AIR_PREAMBLE_US + AIR_SIGNAL_US + symbols * AIR_SYMBOL_US);
}
