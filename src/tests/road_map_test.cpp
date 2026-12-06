// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

/*
 * Kartenleser gegen src/tests/fixtures/roadmap-test.cbrm (erzeugt mit tools/roadmap, drei Wege in zwei Kacheln)
 */
#include "road_map.hpp"
#include "road_map_set.hpp"
#include <gtest/gtest.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace citsbike;

namespace
{

const std::filesystem::path fixturePath = std::filesystem::path(CITSBIKE_FIXTURE_DIR) / "roadmap-test.cbrm";

std::vector<char> fixtureBytes()
{
    std::ifstream file(fixturePath, std::ios::binary);
    return std::vector<char>(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

/** Schreibt eine veränderte Kopie der Fixture in eine temporäre Datei */
std::filesystem::path writeTemporary(const std::vector<char>& bytes, const std::string& name)
{
    const std::filesystem::path path = std::filesystem::temp_directory_path() / ("citsbike-" + name + ".cbrm");
    std::ofstream(path, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return path;
}

} // namespace

TEST(RoadMap, ReadsTilesWrittenByThePythonTool)
{
    RoadMapFile map(fixturePath);
    EXPECT_EQ(map.version(), 2);
    EXPECT_EQ(map.zoom(), 14);
    EXPECT_EQ(map.tileCount(), 2u);

    const auto tile = map.tile(8800, 5373);
    ASSERT_NE(tile, nullptr);
    ASSERT_EQ(tile->size(), 2u);
    // Hauptstraße: Einbahn in Linienrichtung, Tempo 50
    EXPECT_EQ((*tile)[0].kind, 1);
    EXPECT_EQ((*tile)[0].flags, roadOnewayForward);
    EXPECT_EQ((*tile)[0].speedLimit, 50);
    ASSERT_EQ((*tile)[0].points.size(), 3u);
    // Globale Einheiten: Kachel * 4096 + lokale Koordinate
    EXPECT_DOUBLE_EQ((*tile)[0].points[0].x, 8800.0 * 4096 + 3099);
    EXPECT_DOUBLE_EQ((*tile)[0].points[0].y, 5373.0 * 4096 + 2024);
    EXPECT_EQ((*tile)[1].kind, 3);

    const auto east = map.tile(8801, 5373);
    ASSERT_NE(east, nullptr);
    EXPECT_EQ(east->front().flags, roadOnewayForward | roadBicycleBothWays);
    EXPECT_EQ(east->front().speedLimit, 30);

    EXPECT_EQ(map.tile(1, 1), nullptr);
    // Zweiter Zugriff kommt aus dem Zwischenspeicher
    EXPECT_EQ(map.tile(8800, 5373), tile);
}

TEST(RoadMap, ReadsSignalsBehindTheLines)
{
    // Ein Linienzug, dahinter zwei Ampeln: (100,200) ebenerdig und (300,400) auf der Brücke
    const std::vector<std::uint8_t> data {
        1, 0,
        1, 0, 30, 2, 0, 10, 0, 20, 0, 5, 0, 0xFB, 0xFF,
        2, 0,
        100, 0, 200, 0, 0,
        44, 1, 144, 1, 1,
    };
    const RoadSignals signals = decodeRoadSignals(data, 2, 1, 2);
    ASSERT_EQ(signals.size(), 2u);
    // Die Punkte liegen in globalen Einheiten, also samt Kachelursprung
    EXPECT_DOUBLE_EQ(signals[0].point.x, 1.0 * roadMapExtent + 100);
    EXPECT_DOUBLE_EQ(signals[0].point.y, 2.0 * roadMapExtent + 200);
    EXPECT_EQ(signals[0].layer, 0);
    EXPECT_EQ(signals[1].layer, 1);
    // Die Linienzüge kommen unverändert heraus
    EXPECT_EQ(decodeRoadTile(data, 2, 1, 2).size(), 1u);
}

TEST(RoadMap, TunnelSignalsKeepTheirNegativeLevel)
{
    const std::vector<std::uint8_t> data { 0, 0, 1, 0, 10, 0, 20, 0, 0xFF };
    const RoadSignals signals = decodeRoadSignals(data, 2, 0, 0);
    ASSERT_EQ(signals.size(), 1u);
    EXPECT_EQ(signals[0].layer, -1);
}

TEST(RoadMap, OlderTilesWithoutSignalsAreEmptyNotBroken)
{
    // Karte vor dem Ampelblock: hinter dem Linienzug kommt nichts mehr
    const std::vector<std::uint8_t> data { 1, 0, 1, 0, 30, 2, 0, 10, 0, 20, 0, 5, 0, 0xFB, 0xFF };
    EXPECT_TRUE(decodeRoadSignals(data, 2, 0, 0).empty());
    EXPECT_TRUE(decodeRoadSignals({}, 2, 0, 0).empty());
    // Abgeschnitten mitten im Block: was gültig war, zählt
    const std::vector<std::uint8_t> truncated { 0, 0, 2, 0, 10, 0, 20, 0, 1, 99 };
    EXPECT_EQ(decodeRoadSignals(truncated, 2, 0, 0).size(), 1u);
}

TEST(RoadMap, FixtureWithoutSignalsReportsNone)
{
    // Die Fixture stammt aus der Zeit vor dem Ampelblock – sie darf keine melden
    RoadMapFile map(fixturePath);
    EXPECT_FALSE(map.hasSignals());
    EXPECT_EQ(map.signals(0, 0), nullptr);
}

TEST(RoadMap, ProjectionRoundTrip)
{
    const GeoPosition position { 52.5163, 13.3777 };
    const MapPoint point = projectToMap(position, 14);
    EXPECT_EQ(static_cast<int>(point.x / roadMapExtent), 8800);
    EXPECT_EQ(static_cast<int>(point.y / roadMapExtent), 5373);
    const GeoPosition back = unprojectFromMap(point, 14);
    EXPECT_NEAR(back.latitudeDeg, position.latitudeDeg, 1e-9);
    EXPECT_NEAR(back.longitudeDeg, position.longitudeDeg, 1e-9);
    // Eine Kachel ist dort gut 1,4 km breit
    EXPECT_NEAR(metersPerMapUnit(52.5163, 14) * roadMapExtent, 1489.0, 5.0);
}

TEST(RoadMap, RejectsFilesThatAreNotMaps)
{
    EXPECT_THROW(RoadMapFile("/nonexistent/map.cbrm"), std::runtime_error);

    std::vector<char> wrongMagic = fixtureBytes();
    wrongMagic[0] = 'X';
    EXPECT_THROW(RoadMapFile(writeTemporary(wrongMagic, "magic")), std::runtime_error);

    std::vector<char> futureVersion = fixtureBytes();
    futureVersion[4] = '9';
    EXPECT_THROW(RoadMapFile(writeTemporary(futureVersion, "version")), std::runtime_error);

    std::vector<char> truncated = fixtureBytes();
    truncated.resize(truncated.size() - 10);
    EXPECT_THROW(RoadMapFile(writeTemporary(truncated, "truncated")), std::runtime_error);

    // Kachelzahl riesig
    std::vector<char> hugeCount = fixtureBytes();
    hugeCount[12] = hugeCount[13] = hugeCount[14] = '\x7F';
    EXPECT_THROW(RoadMapFile(writeTemporary(hugeCount, "count")), std::runtime_error);
}

TEST(RoadMap, DamagedTileIsTreatedAsMissing)
{
    std::vector<char> damaged = fixtureBytes();
    for (std::size_t iFor1 = 60; iFor1 < 70; ++iFor1) {
        damaged[iFor1] = 0x55;
    }
    RoadMapFile map(writeTemporary(damaged, "damaged"));
    EXPECT_EQ(map.tile(8800, 5373), nullptr);
}

TEST(RoadMap, DecodesTruncatedTileDataWithoutOverrun)
{
    // Kopf kündigt zwei Linienzüge an, die Daten enden nach dem ersten
    const std::vector<std::uint8_t> data {
        2, 0,
        1, 0, 30, 2, 0, 10, 0, 20, 0, 5, 0, 0xFB, 0xFF,
        2, 0, 0, 9,
    };
    const RoadTile tile = decodeRoadTile(data, 2, 0, 0);
    ASSERT_EQ(tile.size(), 1u);
    EXPECT_EQ(tile[0].speedLimit, 30);
    EXPECT_DOUBLE_EQ(tile[0].points[1].x, 15.0);
    EXPECT_DOUBLE_EQ(tile[0].points[1].y, 15.0);
    EXPECT_TRUE(decodeRoadTile({}, 2, 0, 0).empty());
}

namespace
{

/**
 * Kopie der Fixture, deren Kacheln um eine Spalte nach Osten verschoben sind – als wäre es die Nachbarregion.
 * (Kopf 16 Byte, je Kachel 20 Byte Index, darin zuerst die Spalte als 32 Bit Little Endian.)
 */
std::vector<char> shiftedFixtureBytes(int columns)
{
    std::vector<char> bytes = fixtureBytes();
    for (std::size_t iFor1 = 16; iFor1 < 16 + 2 * 20; iFor1 += 20) {
        bytes[iFor1] = static_cast<char>(static_cast<unsigned char>(bytes[iFor1]) + columns);
    }
    return bytes;
}

/** Leeres Verzeichnis für einen Test, bei jedem Aufruf frisch */
std::filesystem::path freshDirectory(const std::string& name)
{
    const std::filesystem::path directory = std::filesystem::temp_directory_path() / ("citsbike-set-" + name);
    std::filesystem::remove_all(directory);
    std::filesystem::create_directories(directory);
    return directory;
}

void writeFile(const std::filesystem::path& path, const std::vector<char>& bytes)
{
    std::ofstream(path, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

/** Andere Änderungszeit erzwingen: Zwei Schreibvorgänge im selben Zeittakt des Dateisystems sähen sonst gleich aus */
void touchLater(const std::filesystem::path& path, int seconds)
{
    std::filesystem::last_write_time(path, std::filesystem::last_write_time(path) + std::chrono::seconds(seconds));
}

} // namespace

TEST(RoadMapSet, EmptySetHasNoTilesButAZoom)
{
    RoadMapSet set({}, freshDirectory("empty"));
    EXPECT_FALSE(set.rescan().any());
    EXPECT_EQ(set.fileCount(), 0u);
    EXPECT_EQ(set.zoom(), roadMapDefaultZoom);
    EXPECT_EQ(set.tile(8800, 5373), nullptr);

    // Auch ganz ohne Datei und Verzeichnis, oder mit einem Verzeichnis, das es nicht gibt
    RoadMapSet nothing({}, {});
    EXPECT_FALSE(nothing.rescan().any());
    RoadMapSet missing("/nonexistent/roads.cbrm", "/nonexistent/maps");
    EXPECT_FALSE(missing.rescan().any());
    EXPECT_EQ(missing.tile(8800, 5373), nullptr);
}

TEST(RoadMapSet, CombinesSingleFileAndDirectory)
{
    const auto directory = freshDirectory("combine");
    writeFile(directory / "DE-HE-0000000000000000.cbrm", shiftedFixtureBytes(2));
    // Was nicht auf .cbrm endet, ist keine fertige Karte
    writeFile(directory / "DE-BY-0000000000000000.cbrm.part", fixtureBytes());
    std::filesystem::create_directories(directory / "unterverzeichnis.cbrm");

    RoadMapSet set(fixturePath, directory);
    const auto change = set.rescan();
    EXPECT_EQ(change.opened.size(), 2u);
    EXPECT_TRUE(change.closed.empty());
    EXPECT_TRUE(change.rejected.empty());
    EXPECT_EQ(set.fileCount(), 2u);
    EXPECT_EQ(set.tileCount(), 4u);
    EXPECT_EQ(set.zoom(), 14);

    // Kacheln aus beiden Dateien, mit ihren eigenen Koordinaten
    ASSERT_NE(set.tile(8800, 5373), nullptr);
    const auto neighbour = set.tile(8802, 5373);
    ASSERT_NE(neighbour, nullptr);
    EXPECT_DOUBLE_EQ(neighbour->front().points[0].x, 8802.0 * 4096 + 3099);
    EXPECT_EQ(set.tile(8799, 5373), nullptr);

    // Ohne Änderung im Dateisystem passiert nichts
    EXPECT_FALSE(set.rescan().any());
}

TEST(RoadMapSet, PicksUpNewChangedAndRemovedFilesWhileRunning)
{
    const auto directory = freshDirectory("reload");
    RoadMapSet set({}, directory);
    set.rescan();
    EXPECT_EQ(set.tile(8800, 5373), nullptr);

    // Neue Region
    const auto region = directory / "DE-NW-0000000000000000.cbrm";
    writeFile(region, fixtureBytes());
    auto change = set.rescan();
    EXPECT_EQ(change.opened, std::vector<std::string> { "DE-NW-0000000000000000.cbrm" });
    ASSERT_NE(set.tile(8800, 5373), nullptr);

    // Dieselbe Datei mit neuem Inhalt (gleiche Größe): Die Änderungszeit entscheidet
    writeFile(region, shiftedFixtureBytes(4));
    touchLater(region, 5);
    change = set.rescan();
    EXPECT_EQ(change.opened.size(), 1u);
    EXPECT_TRUE(change.closed.empty());
    EXPECT_EQ(set.tile(8800, 5373), nullptr);
    EXPECT_NE(set.tile(8804, 5373), nullptr);

    // Region gelöscht
    std::filesystem::remove(region);
    change = set.rescan();
    EXPECT_EQ(change.closed, std::vector<std::string> { "DE-NW-0000000000000000.cbrm" });
    EXPECT_EQ(set.fileCount(), 0u);
    EXPECT_EQ(set.tile(8804, 5373), nullptr);
}

TEST(RoadMapSet, RejectsUnusableFilesOnceAndRetriesWhenTheyChange)
{
    const auto directory = freshDirectory("reject");
    const auto broken = directory / "DE-SL-0000000000000000.cbrm";
    std::vector<char> noMap = fixtureBytes();
    noMap[0] = 'X';
    writeFile(broken, noMap);

    RoadMapSet set(fixturePath, directory);
    auto change = set.rescan();
    EXPECT_EQ(change.rejected, std::vector<std::string> { "DE-SL-0000000000000000.cbrm" });
    EXPECT_EQ(set.fileCount(), 1u);
    // Nicht bei jedem Durchlauf erneut melden
    EXPECT_FALSE(set.rescan().any());

    // Repariert: wird jetzt geöffnet
    writeFile(broken, shiftedFixtureBytes(2));
    touchLater(broken, 5);
    change = set.rescan();
    EXPECT_EQ(change.opened, std::vector<std::string> { "DE-SL-0000000000000000.cbrm" });
    EXPECT_TRUE(change.rejected.empty());
    EXPECT_EQ(set.fileCount(), 2u);
}

TEST(RoadMapSet, RejectsOtherZoomAndFilesBeyondTheLimit)
{
    const auto directory = freshDirectory("limits");
    // Byte 8 des Kopfs ist die Zoomstufe. 15 statt 14: Die Kachelnummern passten nicht zu den anderen Karten.
    std::vector<char> otherZoom = fixtureBytes();
    otherZoom[8] = 15;
    writeFile(directory / "b-zoom.cbrm", otherZoom);
    writeFile(directory / "a-first.cbrm", fixtureBytes());
    writeFile(directory / "c-third.cbrm", shiftedFixtureBytes(2));
    writeFile(directory / "d-fourth.cbrm", shiftedFixtureBytes(4));

    RoadMapSet set({}, directory, 2);
    const auto change = set.rescan();
    // In Namensreihenfolge: a wird geöffnet und legt die Zoomstufe fest, b passt nicht, c geht noch, d ist zu viel
    EXPECT_EQ(change.opened, (std::vector<std::string> { "a-first.cbrm", "c-third.cbrm" }));
    EXPECT_EQ(change.rejected, (std::vector<std::string> { "b-zoom.cbrm", "d-fourth.cbrm" }));
    EXPECT_EQ(set.zoom(), 14);
}

TEST(RoadMapSet, DamagedTileFallsThroughToTheNextFile)
{
    const auto directory = freshDirectory("fallthrough");
    // Wie in DamagedTileIsTreatedAsMissing: Kacheldaten zerstört, Index heil
    std::vector<char> damaged = fixtureBytes();
    for (std::size_t iFor1 = 16 + 2 * 20; iFor1 < damaged.size(); ++iFor1) {
        damaged[iFor1] = static_cast<char>(0x55);
    }
    writeFile(directory / "a-damaged.cbrm", damaged);
    writeFile(directory / "b-intact.cbrm", fixtureBytes());

    RoadMapSet set({}, directory);
    set.rescan();
    ASSERT_EQ(set.fileCount(), 2u);
    // Randkacheln stehen in beiden Regionen: Die zweite Datei liefert, was die erste nicht lesen kann
    EXPECT_NE(set.tile(8800, 5373), nullptr);
}
