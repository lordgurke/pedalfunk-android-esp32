// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "map_order.hpp"
#include <algorithm>
#include <set>

namespace citsbike
{

namespace
{

constexpr std::size_t sha256HexLength = 64;
constexpr std::size_t fileHashLength = 16;
constexpr std::string_view mapFileSuffix = ".cbrm";

bool isUpper(char character)
{
    return character >= 'A' && character <= 'Z';
}

bool isDigit(char character)
{
    return character >= '0' && character <= '9';
}

bool isLowerHex(std::string_view text)
{
    return std::all_of(text.begin(), text.end(), [](char character) {
        return isDigit(character) || (character >= 'a' && character <= 'f');
    });
}

/**
 * Zwei Großbuchstaben, optional "-" und ein bis drei Großbuchstaben oder Ziffern
 */
bool isRegionId(std::string_view id)
{
    if (id.size() < 2 || !isUpper(id[0]) || !isUpper(id[1])) {
        return false;
    }
    if (id.size() == 2) {
        return true;
    }
    const std::string_view subdivision = id.substr(3);
    return id[2] == '-' && !subdivision.empty() && subdivision.size() <= 3
        && std::all_of(subdivision.begin(), subdivision.end(), [](char character) { return isUpper(character) || isDigit(character); });
}

} // namespace

std::string MapOrderEntry::fileName() const
{
    return regionId + "-" + sha256.substr(0, fileHashLength) + std::string(mapFileSuffix);
}

bool isValidMapOrder(const MapOrder& order)
{
    if (order.regions.size() > maximumOrderedRegions) {
        return false;
    }
    std::set<std::string_view> seen;
    for (const MapOrderEntry& entry : order.regions) {
        if (!isRegionId(entry.regionId) || entry.sha256.size() != sha256HexLength || !isLowerHex(entry.sha256)
            || entry.size == 0 || entry.size > maximumRegionSize || !seen.insert(entry.regionId).second) {
            return false;
        }
    }
    return true;
}

std::optional<std::string> regionMapName(std::string_view fileName)
{
    if (!fileName.ends_with(mapFileSuffix)) {
        return std::nullopt;
    }
    const std::string_view name = fileName.substr(0, fileName.size() - mapFileSuffix.size());
    // <Region>-<16 Hex>: Der Hash steht hinter dem letzten Bindestrich
    const std::size_t separator = name.rfind('-');
    if (separator == std::string_view::npos || name.size() - separator - 1 != fileHashLength
        || !isLowerHex(name.substr(separator + 1)) || !isRegionId(name.substr(0, separator))) {
        return std::nullopt;
    }
    return std::string(name);
}

} // namespace citsbike
