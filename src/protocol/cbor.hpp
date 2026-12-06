// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace citsbike::cbor
{

using Bytes = std::vector<std::uint8_t>;

/**
 * Minimaler CBOR-Encoder (RFC 8949) für das BLE-Protokoll:
 * Integer, Float64, Bool, Null, Text, Byte-Strings, Arrays und Maps mit Integer-Schlüsseln.
 */
class Writer
{
public:
    void unsignedInteger(std::uint64_t value);
    void signedInteger(std::int64_t value);
    void floatingPoint(double value);
    void boolean(bool value);
    void null();
    void text(std::string_view value);
    // Rohe Bytes (z.B. ein 802.11-Rahmen für den ESP); als Array von Zahlen wären sie dreimal so groß
    void byteString(std::span<const std::uint8_t> value);
    void beginArray(std::size_t count);
    void beginMap(std::size_t count);
    // Bereits CBOR-kodiertes Element anhängen (z.B. vorab gebaute Map-Werte)
    void appendEncoded(std::span<const std::uint8_t> encoded);

    const Bytes& bytes() const { return bytes_; }
    Bytes release() { return std::move(bytes_); }

private:
    void head(std::uint8_t majorType, std::uint64_t argument);

    Bytes bytes_;
};

struct Value;
using Array = std::vector<Value>;
using Map = std::map<std::int64_t, Value>;

/**
 * Dekodierter Wert. Maps nur mit Integer-Schlüsseln (mehr braucht das Protokoll nicht).
 */
struct Value
{
    std::variant<std::nullptr_t, bool, std::int64_t, double, std::string, Bytes, std::shared_ptr<Array>,
                 std::shared_ptr<Map>> content;

    const Map* map() const;
    const Array* array() const;
    std::optional<std::int64_t> integer() const;
    // Integer werden auch als Zahl akzeptiert
    std::optional<double> number() const;
    std::optional<bool> boolean() const;
    const std::string* text() const;
    const Bytes* byteString() const;
    bool isNull() const;
};

struct DecodeLimits
{
    std::size_t maxDepth = 8;
    std::size_t maxItems = 1024;
    std::size_t maxTextLength = 256;
    // Byte-Strings dürfen länger sein als Text: ein 802.11-Rahmen samt USB-Rahmung passt hinein
    std::size_t maxByteStringLength = 2560;
};

/**
 * Dekodiert genau ein CBOR-Element, das die Eingabe vollständig ausfüllt.
 * Eingaben stammen von Funk-Clients: jede Grenzverletzung führt zu nullopt.
 */
std::optional<Value> decode(std::span<const std::uint8_t> input, const DecodeLimits& limits = {});

/**
 * @return Wert zu einem Schlüssel oder nullptr
 */
const Value* find(const Map& map, std::int64_t key);

} // namespace citsbike::cbor
