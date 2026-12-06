// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "cbor.hpp"
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>

namespace citsbike::cbor
{

namespace
{

constexpr std::uint8_t majorUnsigned = 0;
constexpr std::uint8_t majorNegative = 1;
constexpr std::uint8_t majorBytes = 2;
constexpr std::uint8_t majorText = 3;
constexpr std::uint8_t majorArray = 4;
constexpr std::uint8_t majorMap = 5;
constexpr std::uint8_t majorSimple = 7;

constexpr std::uint8_t simpleFalse = 20;
constexpr std::uint8_t simpleTrue = 21;
constexpr std::uint8_t simpleNull = 22;
constexpr std::uint8_t additionalFloat16 = 25;
constexpr std::uint8_t additionalFloat32 = 26;
constexpr std::uint8_t additionalFloat64 = 27;

double halfToDouble(std::uint16_t half)
{
    const int exponent = (half >> 10) & 0x1F;
    const int mantissa = half & 0x3FF;
    double value;
    if (exponent == 0) {
        value = std::ldexp(mantissa, -24);
    } else if (exponent != 31) {
        value = std::ldexp(mantissa + 1024, exponent - 25);
    } else {
        value = mantissa == 0 ? std::numeric_limits<double>::infinity() : std::numeric_limits<double>::quiet_NaN();
    }
    return (half & 0x8000) ? -value : value;
}

class Decoder
{
public:
    Decoder(std::span<const std::uint8_t> input, const DecodeLimits& limits) :
        input_(input), limits_(limits)
    {
    }

    std::optional<Value> decodeAll()
    {
        auto value = decodeItem(0);
        if (!value || position_ != input_.size()) {
            return std::nullopt;
        }
        return value;
    }

private:
    bool read(std::size_t count, std::uint64_t& result)
    {
        if (input_.size() - position_ < count) {
            return false;
        }
        result = 0;
        for (std::size_t iFor1 = 0; iFor1 < count; ++iFor1) {
            result = (result << 8) | input_[position_++];
        }
        return true;
    }

    bool readArgument(std::uint8_t additional, std::uint64_t& argument)
    {
        if (additional < 24) {
            argument = additional;
            return true;
        }
        switch (additional) {
            case 24: return read(1, argument);
            case 25: return read(2, argument);
            case 26: return read(4, argument);
            case 27: return read(8, argument);
            default: return false; // indefinite length / reserviert: nicht unterstützt
        }
    }

    bool countItem()
    {
        return ++items_ <= limits_.maxItems;
    }

    std::optional<Value> decodeItem(std::size_t depth)
    {
        if (depth > limits_.maxDepth || !countItem() || position_ >= input_.size()) {
            return std::nullopt;
        }
        const std::uint8_t initial = input_[position_++];
        const std::uint8_t major = initial >> 5;
        const std::uint8_t additional = initial & 0x1F;

        if (major == majorSimple) {
            return decodeSimple(additional);
        }

        std::uint64_t argument = 0;
        if (!readArgument(additional, argument)) {
            return std::nullopt;
        }

        switch (major) {
            case majorUnsigned:
                if (argument > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
                    return std::nullopt;
                }
                return Value { static_cast<std::int64_t>(argument) };
            case majorNegative:
                if (argument > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
                    return std::nullopt;
                }
                return Value { -1 - static_cast<std::int64_t>(argument) };
            case majorBytes: {
                if (argument > limits_.maxByteStringLength || input_.size() - position_ < argument) {
                    return std::nullopt;
                }
                Bytes value(input_.data() + position_, input_.data() + position_ + argument);
                position_ += argument;
                return Value { std::move(value) };
            }
            case majorText: {
                if (argument > limits_.maxTextLength || input_.size() - position_ < argument) {
                    return std::nullopt;
                }
                std::string text(reinterpret_cast<const char*>(input_.data() + position_), argument);
                position_ += argument;
                return Value { std::move(text) };
            }
            case majorArray: {
                if (argument > limits_.maxItems) {
                    return std::nullopt;
                }
                auto array = std::make_shared<Array>();
                for (std::uint64_t iFor1 = 0; iFor1 < argument; ++iFor1) {
                    auto element = decodeItem(depth + 1);
                    if (!element) {
                        return std::nullopt;
                    }
                    array->push_back(std::move(*element));
                }
                return Value { std::move(array) };
            }
            case majorMap: {
                if (argument > limits_.maxItems) {
                    return std::nullopt;
                }
                auto map = std::make_shared<Map>();
                for (std::uint64_t iFor1 = 0; iFor1 < argument; ++iFor1) {
                    auto key = decodeItem(depth + 1);
                    if (!key || !key->integer()) {
                        return std::nullopt;
                    }
                    auto element = decodeItem(depth + 1);
                    if (!element || !map->emplace(*key->integer(), std::move(*element)).second) {
                        // doppelte Schlüssel ablehnen
                        return std::nullopt;
                    }
                }
                return Value { std::move(map) };
            }
            default:
                // Byte-Strings und Tags braucht das Protokoll nicht
                return std::nullopt;
        }
    }

    std::optional<Value> decodeSimple(std::uint8_t additional)
    {
        std::uint64_t raw = 0;
        switch (additional) {
            case simpleFalse: return Value { false };
            case simpleTrue: return Value { true };
            case simpleNull: return Value { nullptr };
            case additionalFloat16:
                if (!read(2, raw)) return std::nullopt;
                return Value { halfToDouble(static_cast<std::uint16_t>(raw)) };
            case additionalFloat32:
                if (!read(4, raw)) return std::nullopt;
                return Value { static_cast<double>(std::bit_cast<float>(static_cast<std::uint32_t>(raw))) };
            case additionalFloat64:
                if (!read(8, raw)) return std::nullopt;
                return Value { std::bit_cast<double>(raw) };
            default:
                return std::nullopt;
        }
    }

    std::span<const std::uint8_t> input_;
    DecodeLimits limits_;
    std::size_t position_ = 0;
    std::size_t items_ = 0;
};

} // namespace

void Writer::head(std::uint8_t majorType, std::uint64_t argument)
{
    const std::uint8_t major = static_cast<std::uint8_t>(majorType << 5);
    if (argument < 24) {
        bytes_.push_back(static_cast<std::uint8_t>(major | argument));
        return;
    }
    int byteCount;
    std::uint8_t additional;
    if (argument <= 0xFF) {
        byteCount = 1;
        additional = 24;
    } else if (argument <= 0xFFFF) {
        byteCount = 2;
        additional = 25;
    } else if (argument <= 0xFFFFFFFFull) {
        byteCount = 4;
        additional = 26;
    } else {
        byteCount = 8;
        additional = 27;
    }
    bytes_.push_back(static_cast<std::uint8_t>(major | additional));
    for (int iFor1 = byteCount - 1; iFor1 >= 0; --iFor1) {
        bytes_.push_back(static_cast<std::uint8_t>(argument >> (iFor1 * 8)));
    }
}

void Writer::unsignedInteger(std::uint64_t value)
{
    head(majorUnsigned, value);
}

void Writer::signedInteger(std::int64_t value)
{
    if (value >= 0) {
        head(majorUnsigned, static_cast<std::uint64_t>(value));
    } else {
        head(majorNegative, static_cast<std::uint64_t>(-1 - value));
    }
}

void Writer::floatingPoint(double value)
{
    bytes_.push_back(static_cast<std::uint8_t>((majorSimple << 5) | additionalFloat64));
    const std::uint64_t raw = std::bit_cast<std::uint64_t>(value);
    for (int iFor1 = 7; iFor1 >= 0; --iFor1) {
        bytes_.push_back(static_cast<std::uint8_t>(raw >> (iFor1 * 8)));
    }
}

void Writer::boolean(bool value)
{
    bytes_.push_back(static_cast<std::uint8_t>((majorSimple << 5) | (value ? simpleTrue : simpleFalse)));
}

void Writer::null()
{
    bytes_.push_back(static_cast<std::uint8_t>((majorSimple << 5) | simpleNull));
}

void Writer::text(std::string_view value)
{
    head(majorText, value.size());
    bytes_.insert(bytes_.end(), value.begin(), value.end());
}

void Writer::byteString(std::span<const std::uint8_t> value)
{
    head(majorBytes, value.size());
    bytes_.insert(bytes_.end(), value.begin(), value.end());
}

void Writer::beginArray(std::size_t count)
{
    head(majorArray, count);
}

void Writer::beginMap(std::size_t count)
{
    head(majorMap, count);
}

void Writer::appendEncoded(std::span<const std::uint8_t> encoded)
{
    bytes_.insert(bytes_.end(), encoded.begin(), encoded.end());
}

const Map* Value::map() const
{
    const auto* pointer = std::get_if<std::shared_ptr<Map>>(&content);
    return pointer ? pointer->get() : nullptr;
}

const Array* Value::array() const
{
    const auto* pointer = std::get_if<std::shared_ptr<Array>>(&content);
    return pointer ? pointer->get() : nullptr;
}

std::optional<std::int64_t> Value::integer() const
{
    if (const auto* value = std::get_if<std::int64_t>(&content)) {
        return *value;
    }
    return std::nullopt;
}

std::optional<double> Value::number() const
{
    if (const auto* value = std::get_if<double>(&content)) {
        return *value;
    }
    if (const auto* value = std::get_if<std::int64_t>(&content)) {
        return static_cast<double>(*value);
    }
    return std::nullopt;
}

std::optional<bool> Value::boolean() const
{
    if (const auto* value = std::get_if<bool>(&content)) {
        return *value;
    }
    return std::nullopt;
}

const Bytes* Value::byteString() const
{
    return std::get_if<Bytes>(&content);
}

const std::string* Value::text() const
{
    return std::get_if<std::string>(&content);
}

bool Value::isNull() const
{
    return std::holds_alternative<std::nullptr_t>(content);
}

std::optional<Value> decode(std::span<const std::uint8_t> input, const DecodeLimits& limits)
{
    return Decoder(input, limits).decodeAll();
}

const Value* find(const Map& map, std::int64_t key)
{
    const auto entry = map.find(key);
    return entry == map.end() ? nullptr : &entry->second;
}

} // namespace citsbike::cbor
