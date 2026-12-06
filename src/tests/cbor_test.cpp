// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "cbor.hpp"
#include <gtest/gtest.h>
#include <cmath>

using namespace citsbike;

TEST(Cbor, EncodesRfcExamples)
{
    // Beispiele aus RFC 8949, Anhang A
    cbor::Writer writer;
    writer.unsignedInteger(0);
    writer.unsignedInteger(23);
    writer.unsignedInteger(24);
    writer.unsignedInteger(1000);
    writer.signedInteger(-1);
    writer.signedInteger(-1000);
    writer.boolean(true);
    writer.null();
    writer.text("a");
    const cbor::Bytes expected {
        0x00, 0x17, 0x18, 0x18, 0x19, 0x03, 0xE8, 0x20, 0x39, 0x03, 0xE7, 0xF5, 0xF6, 0x61, 0x61,
    };
    EXPECT_EQ(writer.bytes(), expected);
}

TEST(Cbor, RoundTripOfNestedStructure)
{
    cbor::Writer writer;
    writer.beginMap(3);
    writer.signedInteger(1);
    writer.signedInteger(-525163000);
    writer.signedInteger(2);
    writer.beginArray(2);
    writer.boolean(false);
    writer.floatingPoint(1.5);
    writer.signedInteger(3);
    writer.text("its");

    const auto decoded = cbor::decode(writer.bytes());
    ASSERT_TRUE(decoded.has_value());
    const cbor::Map* map = decoded->map();
    ASSERT_NE(map, nullptr);
    EXPECT_EQ(cbor::find(*map, 1)->integer(), -525163000);
    const cbor::Array* array = cbor::find(*map, 2)->array();
    ASSERT_NE(array, nullptr);
    ASSERT_EQ(array->size(), 2u);
    EXPECT_EQ((*array)[0].boolean(), false);
    EXPECT_DOUBLE_EQ(*(*array)[1].number(), 1.5);
    EXPECT_EQ(*cbor::find(*map, 3)->text(), "its");
    EXPECT_EQ(cbor::find(*map, 99), nullptr);
}

TEST(Cbor, DecodesHalfAndSinglePrecision)
{
    const cbor::Bytes half { 0xF9, 0x3E, 0x00 };           // 1.5
    const cbor::Bytes single { 0xFA, 0x47, 0xC3, 0x50, 0x00 }; // 100000.0
    EXPECT_DOUBLE_EQ(*cbor::decode(half)->number(), 1.5);
    EXPECT_DOUBLE_EQ(*cbor::decode(single)->number(), 100000.0);
}

TEST(Cbor, RejectsMalformedAndHostileInput)
{
    EXPECT_FALSE(cbor::decode(cbor::Bytes {}).has_value());
    // abgeschnittener Integer
    EXPECT_FALSE(cbor::decode(cbor::Bytes { 0x19, 0x03 }).has_value());
    // überzählige Bytes
    EXPECT_FALSE(cbor::decode(cbor::Bytes { 0x01, 0x02 }).has_value());
    // Text länger als die Eingabe
    EXPECT_FALSE(cbor::decode(cbor::Bytes { 0x65, 'a' }).has_value());
    // riesige Array-Länge ohne Inhalt
    EXPECT_FALSE(cbor::decode(cbor::Bytes { 0x9B, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF }).has_value());
    // unbestimmte Länge wird nicht unterstützt
    EXPECT_FALSE(cbor::decode(cbor::Bytes { 0x9F, 0x01, 0xFF }).has_value());
    // Map mit Text-Schlüssel
    EXPECT_FALSE(cbor::decode(cbor::Bytes { 0xA1, 0x61, 'a', 0x01 }).has_value());
    // doppelter Schlüssel
    EXPECT_FALSE(cbor::decode(cbor::Bytes { 0xA2, 0x01, 0x01, 0x01, 0x02 }).has_value());
    // Byte-String, dessen Länge über die Eingabe hinausweist
    EXPECT_FALSE(cbor::decode(cbor::Bytes { 0x43, 0x01, 0x02 }).has_value());
}

/**
 * Byte-Strings trägt das Protokoll seit den Rahmen für den ESP (type espWrite)
 */
TEST(Cbor, ReadsAndWritesByteStrings)
{
    const cbor::Bytes payload { 0x00, 0x88, 0xFF, 0x47 };
    cbor::Writer writer;
    writer.byteString(payload);
    const cbor::Bytes encoded = writer.release();
    // Major Type 2, Länge 4
    EXPECT_EQ(encoded.front(), 0x44);

    const auto decoded = cbor::decode(encoded);
    ASSERT_TRUE(decoded.has_value());
    ASSERT_NE(decoded->byteString(), nullptr);
    EXPECT_EQ(*decoded->byteString(), payload);
    // Ein Byte-String ist kein Text und keine Zahl
    EXPECT_EQ(decoded->text(), nullptr);
    EXPECT_FALSE(decoded->integer().has_value());
}

TEST(Cbor, ByteStringKeepsItsLengthLimit)
{
    cbor::Bytes long_one { 0x59, 0x0A, 0x01 };  // Byte-String mit 2561 Byte Länge
    long_one.resize(3 + 2561, 0x5A);
    EXPECT_FALSE(cbor::decode(long_one).has_value()) << "2561 Byte liegen über der Vorgabe";

    cbor::Bytes allowed { 0x59, 0x0A, 0x00 };   // 2560 Byte
    allowed.resize(3 + 2560, 0x5A);
    EXPECT_TRUE(cbor::decode(allowed).has_value());
}

/**
 * Ein Byte-String ist ein eigener Wert und nicht als Zahl oder Text zu verwechseln –
 * sonst könnte eine fremde Nachricht an der falschen Stelle durchkommen
 */
TEST(Cbor, ByteStringInsideAMap)
{
    const cbor::Bytes frame { 0x88, 0x00, 0x00, 0x00 };
    cbor::Writer writer;
    writer.beginMap(2);
    writer.signedInteger(0);
    writer.signedInteger(5);
    writer.signedInteger(1);
    writer.byteString(frame);

    const auto decoded = cbor::decode(writer.release());
    ASSERT_TRUE(decoded.has_value());
    ASSERT_NE(decoded->map(), nullptr);
    const cbor::Value* type = cbor::find(*decoded->map(), 0);
    const cbor::Value* bytes = cbor::find(*decoded->map(), 1);
    ASSERT_NE(type, nullptr);
    ASSERT_NE(bytes, nullptr);
    EXPECT_EQ(type->integer(), 5);
    ASSERT_NE(bytes->byteString(), nullptr);
    EXPECT_EQ(*bytes->byteString(), frame);
}

TEST(Cbor, EnforcesDepthLimit)
{
    cbor::Bytes nested(20, 0x81); // 20 verschachtelte Ein-Element-Arrays
    nested.push_back(0x00);
    EXPECT_FALSE(cbor::decode(nested).has_value());
    EXPECT_TRUE(cbor::decode(nested, cbor::DecodeLimits { 32, 1024, 256 }).has_value());
}
