// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "map_order_json.hpp"
#include "message_cbor.hpp"
#include <boost/json.hpp>
#include <gtest/gtest.h>
#include <string>

using namespace citsbike;

namespace
{

const std::string sampleHash = "5ca3a173d37965430123456789abcdef0123456789abcdef0123456789abcdef";

MapOrderEntry entry(std::string id = "DE-NW", std::uint64_t size = 30239086, std::string sha256 = sampleHash)
{
    return MapOrderEntry { std::move(id), size, std::move(sha256) };
}

/** Bestellung, wie die App sie kodiert: {0: 18, 1: [[id, size, sha256], …]} */
cbor::Bytes encodeOrder(const std::vector<MapOrderEntry>& entries)
{
    cbor::Writer writer;
    writer.beginMap(2);
    writer.signedInteger(0); writer.signedInteger(cborprotocol::maps);
    writer.signedInteger(1);
    writer.beginArray(entries.size());
    for (const MapOrderEntry& item : entries) {
        writer.beginArray(3);
        writer.text(item.regionId);
        writer.unsignedInteger(item.size);
        writer.text(item.sha256);
    }
    return writer.release();
}

} // namespace

TEST(MapOrder, FileNameIsRegionAndStartOfHash)
{
    EXPECT_EQ(entry().fileName(), "DE-NW-5ca3a173d3796543.cbrm");
    EXPECT_EQ(entry("LI").fileName(), "LI-5ca3a173d3796543.cbrm");
}

TEST(MapOrder, AcceptsRegionsOfTheMapServer)
{
    EXPECT_TRUE(isValidMapOrder(MapOrder {}));
    EXPECT_TRUE(isValidMapOrder(MapOrder { { entry("DE-NW"), entry("AT-6"), entry("CH-ZH"), entry("LI") } }));
}

TEST(MapOrder, RejectsAnythingThatIsNotARegionSizeAndHash)
{
    // Die Bestellung wird zu Dateinamen und Adressen: Was nicht genau so aussieht, ist keine
    for (const char* id : { "", "D", "de-nw", "DE-", "DE-NRWX", "DE_NW", "../x", "DE-N/", "DE NW", "DE-nw" }) {
        EXPECT_FALSE(isValidMapOrder(MapOrder { { entry(id) } })) << id;
    }
    EXPECT_FALSE(isValidMapOrder(MapOrder { { entry("DE-NW", 0) } }));
    EXPECT_FALSE(isValidMapOrder(MapOrder { { entry("DE-NW", maximumRegionSize + 1) } }));
    EXPECT_FALSE(isValidMapOrder(MapOrder { { entry("DE-NW", 100, "kurz") } }));
    EXPECT_FALSE(isValidMapOrder(MapOrder { { entry("DE-NW", 100, std::string(64, 'G')) } }));
    EXPECT_FALSE(isValidMapOrder(MapOrder { { entry("DE-NW", 100, std::string(64, 'A')) } }));
    // Jede Region höchstens einmal, und nicht beliebig viele
    EXPECT_FALSE(isValidMapOrder(MapOrder { { entry("DE-NW"), entry("DE-NW") } }));
    MapOrder tooMany;
    for (std::size_t iFor1 = 0; iFor1 <= maximumOrderedRegions; ++iFor1) {
        tooMany.regions.push_back(entry("DE-" + std::to_string(100 + iFor1)));
    }
    EXPECT_FALSE(isValidMapOrder(tooMany));
}

TEST(MapOrder, WritesTheOrderFileForTheLoader)
{
    const boost::json::value parsed = boost::json::parse(mapOrderToJson(MapOrder { { entry(), entry("LI", 228511) } }));
    const boost::json::array& regions = parsed.at("regions").as_array();
    ASSERT_EQ(regions.size(), 2u);
    EXPECT_EQ(regions[0].at("file").as_string(), "DE-NW-5ca3a173d3796543.cbrm");
    EXPECT_EQ(regions[0].at("size").to_number<std::uint64_t>(), 30239086u);
    EXPECT_EQ(regions[0].at("sha256").as_string(), sampleHash);
    EXPECT_EQ(regions[1].at("file").as_string(), "LI-5ca3a173d3796543.cbrm");
    // Leere Bestellung: keine Region mehr gewünscht
    EXPECT_EQ(mapOrderToJson(MapOrder {}), R"({"regions":[]})");
}

TEST(MapOrder, RecognisesRegionMapsByTheirFileName)
{
    EXPECT_EQ(regionMapName("DE-NW-5ca3a173d3796543.cbrm"), std::optional<std::string>("DE-NW-5ca3a173d3796543"));
    EXPECT_EQ(regionMapName("LI-550b5f4437455539.cbrm"), std::optional<std::string>("LI-550b5f4437455539"));
    // Von Hand abgelegte Karten und alles andere zählen nicht
    for (const char* name : { "roads.cbrm", "DE-NW-5ca3a173d3796543.cbrm.part", "DE-NW-5ca3a173d379654.cbrm",
                              "DE-NW-5CA3A173D3796543.cbrm", "de-nw-5ca3a173d3796543.cbrm", "-5ca3a173d3796543.cbrm", "" }) {
        EXPECT_FALSE(regionMapName(name).has_value()) << name;
    }
}

TEST(MapOrder, ParsesTheOrderFromTheApp)
{
    const auto parsed = parseClientCbor(encodeOrder({ entry(), entry("LI", 228511) }));
    ASSERT_TRUE(parsed.has_value());
    const auto* order = std::get_if<MapOrder>(&*parsed);
    ASSERT_NE(order, nullptr);
    ASSERT_EQ(order->regions.size(), 2u);
    EXPECT_EQ(order->regions[0], entry());
    EXPECT_EQ(order->regions[1].regionId, "LI");

    // Leere Bestellung ist gültig
    const auto empty = parseClientCbor(encodeOrder({}));
    ASSERT_TRUE(empty.has_value());
    EXPECT_TRUE(std::get<MapOrder>(*empty).regions.empty());
}

TEST(MapOrder, RejectsMalformedOrdersFromTheApp)
{
    EXPECT_FALSE(parseClientCbor(encodeOrder({ entry("../etc") })).has_value());
    EXPECT_FALSE(parseClientCbor(encodeOrder({ entry("DE-NW", 100, "kein-hash") })).has_value());

    // Ohne Liste, mit Zahl statt Text, mit zu wenigen Feldern
    cbor::Writer withoutList;
    withoutList.beginMap(1);
    withoutList.signedInteger(0); withoutList.signedInteger(cborprotocol::maps);
    EXPECT_FALSE(parseClientCbor(withoutList.bytes()).has_value());

    cbor::Writer wrongTypes;
    wrongTypes.beginMap(2);
    wrongTypes.signedInteger(0); wrongTypes.signedInteger(cborprotocol::maps);
    wrongTypes.signedInteger(1);
    wrongTypes.beginArray(1);
    wrongTypes.beginArray(3);
    wrongTypes.signedInteger(1); wrongTypes.signedInteger(2); wrongTypes.signedInteger(3);
    EXPECT_FALSE(parseClientCbor(wrongTypes.bytes()).has_value());

    cbor::Writer tooShort;
    tooShort.beginMap(2);
    tooShort.signedInteger(0); tooShort.signedInteger(cborprotocol::maps);
    tooShort.signedInteger(1);
    tooShort.beginArray(1);
    tooShort.beginArray(2);
    tooShort.text("DE-NW"); tooShort.signedInteger(100);
    EXPECT_FALSE(parseClientCbor(tooShort.bytes()).has_value());

    // Die anderen Nachrichten der App gehen weiter ihren Weg
    cbor::Writer config;
    config.beginMap(2);
    config.signedInteger(0); config.signedInteger(cborprotocol::config);
    config.signedInteger(1); config.signedInteger(1);
    const auto parsedConfig = parseClientCbor(config.bytes());
    ASSERT_TRUE(parsedConfig.has_value());
    EXPECT_TRUE(std::holds_alternative<ClientConfig>(*parsedConfig));
}

TEST(MapOrder, StatusNamesLoadedMapsAndWhetherOrdersAreTaken)
{
    ReceiverStatus status;
    const auto decodeStatus = [](const ReceiverStatus& value) {
        const auto decoded = cbor::decode(statusToCbor(value), cbor::DecodeLimits { 8, 4096, 256 });
        return *decoded->map();
    };

    // Ohne Lade-Dienst: Bit nicht gesetzt, keine Liste
    cbor::Map plain = decodeStatus(status);
    EXPECT_EQ(*cbor::find(plain, 6)->integer() & cborprotocol::featureMapOrder, 0);
    EXPECT_EQ(cbor::find(plain, 9), nullptr);

    status.mapOrderSupported = true;
    status.loadedMaps = { "DE-NW-5ca3a173d3796543", "LI-550b5f4437455539" };
    cbor::Map withMaps = decodeStatus(status);
    EXPECT_NE(*cbor::find(withMaps, 6)->integer() & cborprotocol::featureMapOrder, 0);
    const cbor::Array* maps = cbor::find(withMaps, 9)->array();
    ASSERT_EQ(maps->size(), 2u);
    EXPECT_EQ(*(*maps)[0].text(), "DE-NW-5ca3a173d3796543");

    // Auch im Status des WebSocket
    const boost::json::value json = boost::json::parse(statusToJson(status));
    EXPECT_EQ(json.at("maps").as_array().size(), 2u);
}
