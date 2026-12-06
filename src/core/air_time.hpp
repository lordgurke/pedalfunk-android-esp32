// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cstddef>
#include <cstdint>

namespace citsbike
{

/**
 * Datenraten von ITS-G5 im 10-MHz-Kanal (IEEE 802.11, Tabelle 18-4, Takt halbiert).
 * Der Wert ist die Zahl der Datenbits je OFDM-Symbol.
 */
enum class Dot11pDataRate : int
{
    // BPSK 1/2 – 3 Mbit/s
    bpskHalf = 24,
    // BPSK 3/4 – 4,5 Mbit/s
    bpskThreeQuarters = 36,
    // QPSK 1/2 – 6 Mbit/s, der Normalfall bei ITS-G5
    qpskHalf = 48,
    // QPSK 3/4 – 9 Mbit/s
    qpskThreeQuarters = 72,
    // 16-QAM 1/2 – 12 Mbit/s
    qam16Half = 96,
};

/*
 * Im 10-MHz-Kanal sind alle Zeiten doppelt so lang wie bei 20 MHz: Präambel 32 µs,
 * SIGNAL-Feld 8 µs, danach Datensymbole von je 8 µs.
 */
constexpr std::int64_t dot11pPreambleMicroseconds = 32;
constexpr std::int64_t dot11pSignalMicroseconds = 8;
constexpr std::int64_t dot11pSymbolMicroseconds = 8;
// SERVICE-Feld (16 Bit) und Tail (6 Bit) kommen zur Nutzlast hinzu
constexpr std::size_t dot11pServiceBits = 16;
constexpr std::size_t dot11pTailBits = 6;

/**
 * Luftzeit eines Rahmens, also `Ton` im Sinne von EN 302 571, Abschnitt 4.2.10.
 *
 * @param frameBytes Länge der MPDU einschließlich FCS
 * @param rate Datenrate, mit der gesendet wird
 * @return Dauer in Mikrosekunden
 */
constexpr std::int64_t dot11pAirTimeMicroseconds(std::size_t frameBytes, Dot11pDataRate rate)
{
    const auto bitsPerSymbol = static_cast<std::size_t>(static_cast<int>(rate));
    const std::size_t bits = dot11pServiceBits + 8 * frameBytes + dot11pTailBits;
    // Das letzte Symbol wird aufgefüllt
    const std::size_t symbols = (bits + bitsPerSymbol - 1) / bitsPerSymbol;
    return dot11pPreambleMicroseconds + dot11pSignalMicroseconds
        + static_cast<std::int64_t>(symbols) * dot11pSymbolMicroseconds;
}

} // namespace citsbike
