// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

/*
 * Luftzeit eines Rahmens im 10-MHz-Kanal. Zwei Stellen brauchen sie: die Grenzprüfung beim Senden
 * für Ton (tx/tx_limits.c) und der Empfang für die Schätzung der Kanalauslastung (radio.c).
 *
 * Reines C ohne ESP-IDF. Gegenstück in C++: src/core/air_time.hpp, geprüft gegen dieselben Werte.
 */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Im 10-MHz-Kanal dauert ein OFDM-Symbol 8 µs, die Präambel 32 µs und das SIGNAL-Feld 8 µs.
 * QPSK 1/2 (6 Mbit/s) ist der Normalfall bei ITS-G5 und trägt 48 Datenbits je Symbol.
 */
#define AIR_BITS_PER_SYMBOL_QPSK_HALF 48
#define AIR_BITS_PER_SYMBOL_BPSK_HALF 24
#define AIR_PREAMBLE_US 32
#define AIR_SIGNAL_US 8
#define AIR_SYMBOL_US 8
// SERVICE-Feld und Tail kommen zur Nutzlast hinzu
#define AIR_SERVICE_BITS 16
#define AIR_TAIL_BITS 6

/**
 * @param frame_bytes Länge der MPDU einschließlich FCS
 * @param bits_per_symbol Datenbits je Symbol, siehe die AIR_BITS_PER_SYMBOL_*-Konstanten
 * @return Dauer in Mikrosekunden
 */
uint32_t air_time_us(size_t frame_bytes, unsigned bits_per_symbol);

#ifdef __cplusplus
}
#endif
