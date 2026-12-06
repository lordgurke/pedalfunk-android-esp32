// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "map_order.hpp"
#include <string>

namespace citsbike
{

/**
 * Auftragsdatei für den Lade-Dienst: {"regions": [{"file": …, "size": …, "sha256": …}]}
 *
 * Eigene Datei, weil sie Boost.JSON braucht – map_order.hpp gehört zum CBOR-Protokoll der App.
 */
std::string mapOrderToJson(const MapOrder& order);

} // namespace citsbike
