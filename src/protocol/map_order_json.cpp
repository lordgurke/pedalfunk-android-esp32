// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "map_order_json.hpp"
#include <boost/json.hpp>

namespace citsbike
{

std::string mapOrderToJson(const MapOrder& order)
{
    boost::json::array regions;
    for (const MapOrderEntry& entry : order.regions) {
        regions.push_back(boost::json::object {
            { "file", entry.fileName() },
            { "size", entry.size },
            { "sha256", entry.sha256 },
        });
    }
    return boost::json::serialize(boost::json::object { { "regions", std::move(regions) } });
}

} // namespace citsbike
