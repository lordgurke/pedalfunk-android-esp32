// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace citsbike
{

/**
 * Eine bestellte Kartenregion, so wie die App sie aus dem geprüften Karten-Index kennt
 */
struct MapOrderEntry
{
    // ISO 3166-2 ("DE-NW"), "LI" für Liechtenstein
    std::string regionId;
    std::uint64_t size = 0;
    // 64 Hex-Zeichen, klein
    std::string sha256;

    // <Region>-<erste 16 Stellen des SHA-256>.cbrm, wie die Datei auf dem Kartenserver heißt
    std::string fileName() const;

    bool operator==(const MapOrderEntry&) const = default;
};

/**
 * Bestellung der App: Diese Regionen soll der Pi haben, alle anderen nicht mehr (docs/karten-verteilung.md).
 * Eine leere Bestellung heißt: keine Region.
 */
struct MapOrder
{
    std::vector<MapOrderEntry> regions;

    bool operator==(const MapOrder&) const = default;
};

constexpr std::size_t maximumOrderedRegions = 64;
// Größte Region im DACH-Gebiet: 48 MB
constexpr std::uint64_t maximumRegionSize = 512ull * 1024 * 1024;

/**
 * Die Bestellung kommt von einem Funk-Client und wird zu Dateinamen und Adressen: nur genau die erwartete Form.
 *
 * @return false bei zu vielen oder doppelten Regionen, ungültiger ID, Größe oder Prüfsumme
 */
bool isValidMapOrder(const MapOrder& order);

/**
 * Regionskarte aus einem Dateinamen, wie ihn der Kartenserver vergibt
 *
 * @return Name ohne ".cbrm" ("DE-NW-5ca3a173d3796543") oder nullopt, wenn die Datei nicht so heißt
 */
std::optional<std::string> regionMapName(std::string_view fileName);

} // namespace citsbike
