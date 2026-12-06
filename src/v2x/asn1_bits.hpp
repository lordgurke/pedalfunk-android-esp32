// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <vanetza/asn1/support/BIT_STRING.h>
#include <vanetza/asn1/asn1c_wrapper.hpp>
#include <cstddef>
#include <cstdint>
#include <initializer_list>

namespace citsbike
{

/**
 * Setzt Bits in einem ASN.1-BIT STRING und legt den Puffer dafür an.
 *
 * Bit 0 ist das höchstwertige des ersten Bytes, wie in den ETSI-Tabellen gezählt.
 * Das Gegenstück zum Lesen ist isBitSet() in message_decoder.cpp.
 *
 * @param target wird überschrieben; der Puffer gehört danach dem asn1c-Objekt
 * @param bitCount Länge des BIT STRING laut ASN.1-Definition
 * @param bits die zu setzenden Bitnummern
 */
inline void setBits(BIT_STRING_t& target, unsigned bitCount, std::initializer_list<unsigned> bits)
{
    const std::size_t size = (bitCount + 7) / 8;
    target.buf = static_cast<std::uint8_t*>(vanetza::asn1::allocate(size));
    target.size = size;
    target.bits_unused = static_cast<int>(size * 8 - bitCount);
    for (const unsigned bit : bits) {
        target.buf[bit / 8] = static_cast<std::uint8_t>(target.buf[bit / 8] | (0x80u >> (bit % 8)));
    }
}

} // namespace citsbike
