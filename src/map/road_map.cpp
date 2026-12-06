// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "road_map.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <zlib.h>

namespace citsbike
{

namespace
{

constexpr double earthCircumferenceMeters = 40075016.686;
constexpr double maximumMercatorLatitude = 85.0511;
constexpr std::size_t headerSize = 16;
constexpr std::size_t indexEntrySize = 20;
// Schutz vor kaputten oder präparierten Dateien
constexpr std::uint32_t maximumTileCount = 4'000'000;
constexpr std::uint32_t maximumCompressedTileSize = 4u * 1024u * 1024u;
constexpr std::size_t maximumTileSize = 16u * 1024u * 1024u;
constexpr std::size_t maximumCachedTiles = 16;

std::uint32_t readU16(const std::uint8_t* data)
{
    return static_cast<std::uint32_t>(data[0]) | (static_cast<std::uint32_t>(data[1]) << 8);
}

std::uint32_t readU32(const std::uint8_t* data)
{
    return readU16(data) | (readU16(data + 2) << 16);
}

std::uint64_t readU64(const std::uint8_t* data)
{
    return static_cast<std::uint64_t>(readU32(data)) | (static_cast<std::uint64_t>(readU32(data + 4)) << 32);
}

int readI16(const std::uint8_t* data)
{
    return static_cast<std::int16_t>(readU16(data));
}

/**
 * @return entpackte Daten, leer bei Fehler oder Überschreiten der Obergrenze
 */
std::vector<std::uint8_t> inflateTile(const std::vector<std::uint8_t>& compressed)
{
    z_stream stream {};
    if (inflateInit(&stream) != Z_OK) {
        return {};
    }
    stream.next_in = const_cast<Bytef*>(compressed.data());
    stream.avail_in = static_cast<uInt>(compressed.size());

    std::vector<std::uint8_t> output;
    std::array<std::uint8_t, 16384> chunk {};
    int result = Z_OK;
    while (result == Z_OK) {
        stream.next_out = chunk.data();
        stream.avail_out = static_cast<uInt>(chunk.size());
        result = inflate(&stream, Z_NO_FLUSH);
        if (result != Z_OK && result != Z_STREAM_END) {
            break;
        }
        output.insert(output.end(), chunk.data(), chunk.data() + (chunk.size() - stream.avail_out));
        if (output.size() > maximumTileSize) {
            result = Z_DATA_ERROR;
        }
    }
    inflateEnd(&stream);
    return result == Z_STREAM_END ? output : std::vector<std::uint8_t> {};
}

} // namespace

MapPoint projectToMap(const GeoPosition& position, int zoom)
{
    const double scale = std::ldexp(1.0, zoom) * roadMapExtent;
    const double latitude = std::clamp(position.latitudeDeg, -maximumMercatorLatitude, maximumMercatorLatitude);
    const double sinLatitude = std::sin(latitude * std::numbers::pi / 180.0);
    return MapPoint {
        (position.longitudeDeg + 180.0) / 360.0 * scale,
        (0.5 - std::log((1.0 + sinLatitude) / (1.0 - sinLatitude)) / (4.0 * std::numbers::pi)) * scale,
    };
}

GeoPosition unprojectFromMap(const MapPoint& point, int zoom)
{
    const double scale = std::ldexp(1.0, zoom) * roadMapExtent;
    const double mercator = std::numbers::pi * (1.0 - 2.0 * point.y / scale);
    return GeoPosition { std::atan(std::sinh(mercator)) * 180.0 / std::numbers::pi, point.x / scale * 360.0 - 180.0 };
}

double metersPerMapUnit(double latitudeDeg, int zoom)
{
    return earthCircumferenceMeters * std::cos(latitudeDeg * std::numbers::pi / 180.0) / (std::ldexp(1.0, zoom) * roadMapExtent);
}

namespace
{

/**
 * Liest die Linienzüge einer Kachel und sagt, wo sie enden – dahinter stehen die Ampeln.
 *
 * @param lines nullptr, wenn nur das Ende gesucht ist
 * @return Offset hinter dem letzten gelesenen Linienzug
 */
std::size_t parseRoadLines(const std::vector<std::uint8_t>& data, int version, int tileX, int tileY, RoadTile* lines)
{
    if (data.size() < 2) {
        return data.size();
    }
    const std::size_t lineHeaderSize = version >= 2 ? 9 : 7;
    const double originX = static_cast<double>(tileX) * roadMapExtent;
    const double originY = static_cast<double>(tileY) * roadMapExtent;
    const std::uint32_t lineCount = readU16(data.data());
    std::size_t offset = 2;
    for (std::uint32_t iFor1 = 0; iFor1 < lineCount; ++iFor1) {
        if (offset + lineHeaderSize > data.size()) {
            break;
        }
        const std::uint8_t* header = data.data() + offset;
        RoadLine line;
        line.kind = header[0] & 0x0F;
        if (version >= 2) {
            line.flags = header[1] | (static_cast<unsigned>((header[0] >> 4) & 0x07) << 8);
            line.speedLimit = header[2];
            line.layer = roadLayerFromFlags(line.flags);
        }
        const std::uint32_t pointCount = readU16(header + lineHeaderSize - 6);
        double x = readU16(header + lineHeaderSize - 4);
        double y = readU16(header + lineHeaderSize - 2);
        offset += lineHeaderSize;
        if (pointCount < 2 || offset + (pointCount - 1) * 4u > data.size()) {
            break;
        }
        if (lines) {
            line.points.reserve(pointCount);
            line.points.push_back(MapPoint { originX + x, originY + y });
        }
        for (std::uint32_t iFor2 = 1; iFor2 < pointCount; ++iFor2) {
            x += readI16(data.data() + offset);
            y += readI16(data.data() + offset + 2);
            offset += 4;
            if (lines) {
                line.points.push_back(MapPoint { originX + x, originY + y });
            }
        }
        if (lines) {
            lines->push_back(std::move(line));
        }
    }
    return offset;
}

} // namespace

RoadTile decodeRoadTile(const std::vector<std::uint8_t>& data, int version, int tileX, int tileY)
{
    RoadTile lines;
    parseRoadLines(data, version, tileX, tileY, &lines);
    return lines;
}

RoadSignals decodeRoadSignals(const std::vector<std::uint8_t>& data, int version, int tileX, int tileY)
{
    RoadSignals signals;
    std::size_t offset = parseRoadLines(data, version, tileX, tileY, nullptr);
    // Ältere Karten hören hinter den Linienzügen auf
    if (offset + 2 > data.size()) {
        return signals;
    }
    const std::uint32_t count = readU16(data.data() + offset);
    offset += 2;
    const double originX = static_cast<double>(tileX) * roadMapExtent;
    const double originY = static_cast<double>(tileY) * roadMapExtent;
    signals.reserve(count);
    for (std::uint32_t iFor1 = 0; iFor1 < count; ++iFor1) {
        if (offset + 5 > data.size()) {
            break;
        }
        RoadSignal signal;
        signal.point = MapPoint { originX + readU16(data.data() + offset), originY + readU16(data.data() + offset + 2) };
        signal.layer = static_cast<std::int8_t>(data[offset + 4]);
        offset += 5;
        signals.push_back(signal);
    }
    return signals;
}

RoadMapFile::RoadMapFile(const std::filesystem::path& path) :
    file_(path, std::ios::binary)
{
    if (!file_) {
        throw std::runtime_error("Kartendatei nicht lesbar: " + path.string());
    }
    std::array<std::uint8_t, headerSize> header {};
    file_.read(reinterpret_cast<char*>(header.data()), header.size());
    // Magic: "CBRM", Versionsziffer, drei Nullbytes
    const bool magicValid = file_ && header[0] == 'C' && header[1] == 'B' && header[2] == 'R' && header[3] == 'M'
        && header[5] == 0 && header[6] == 0 && header[7] == 0;
    version_ = header[4] - '0';
    zoom_ = header[8];
    // Byte 9 war reserviert; Bit 0 zeigt an, dass die Kacheln Ampeln führen
    hasSignals_ = (header[9] & 0x01) != 0;
    const std::uint32_t count = readU32(header.data() + 12);
    if (!magicValid || version_ < 1 || version_ > 2 || zoom_ < 1 || zoom_ > 20 || count > maximumTileCount) {
        throw std::runtime_error("Keine gültige Karte (CBRM): " + path.string());
    }

    const std::uint64_t fileSize = std::filesystem::file_size(path);
    const std::uint64_t dataStart = headerSize + static_cast<std::uint64_t>(count) * indexEntrySize;
    if (dataStart > fileSize) {
        throw std::runtime_error("Kartenindex abgeschnitten: " + path.string());
    }
    std::vector<std::uint8_t> indexBytes(static_cast<std::size_t>(count) * indexEntrySize);
    file_.read(reinterpret_cast<char*>(indexBytes.data()), static_cast<std::streamsize>(indexBytes.size()));
    if (!file_) {
        throw std::runtime_error("Kartenindex nicht lesbar: " + path.string());
    }
    for (std::uint32_t iFor1 = 0; iFor1 < count; ++iFor1) {
        const std::uint8_t* entry = indexBytes.data() + static_cast<std::size_t>(iFor1) * indexEntrySize;
        const std::uint32_t tileX = readU32(entry);
        const std::uint32_t tileY = readU32(entry + 4);
        const std::uint64_t offset = readU64(entry + 8);
        const std::uint32_t length = readU32(entry + 16);
        const std::uint32_t tilesPerAxis = 1u << zoom_;
        if (tileX >= tilesPerAxis || tileY >= tilesPerAxis || length == 0 || length > maximumCompressedTileSize
            || offset < dataStart || offset > fileSize - length) {
            throw std::runtime_error("Ungültiger Eintrag im Kartenindex: " + path.string());
        }
        index_[TileKey { static_cast<int>(tileX), static_cast<int>(tileY) }] = IndexEntry { offset, length };
    }
}

std::shared_ptr<const RoadTile> RoadMapFile::tile(int tileX, int tileY)
{
    const CachedTile* cached = load(TileKey { tileX, tileY });
    return cached ? cached->lines : nullptr;
}

std::shared_ptr<const RoadSignals> RoadMapFile::signals(int tileX, int tileY)
{
    if (!hasSignals_) {
        return nullptr;
    }
    const CachedTile* cached = load(TileKey { tileX, tileY });
    return cached ? cached->signals : nullptr;
}

/**
 * Kachel aus dem Zwischenspeicher oder von der Platte; Linienzüge und Ampeln kommen gemeinsam, weil
 * sie in denselben entpackten Daten stehen
 */
const RoadMapFile::CachedTile* RoadMapFile::load(const TileKey& key)
{
    for (auto cached = cache_.begin(); cached != cache_.end(); ++cached) {
        if (cached->first == key) {
            cache_.splice(cache_.begin(), cache_, cached);
            return &cache_.front().second;
        }
    }
    const auto entry = index_.find(key);
    if (entry == index_.end()) {
        return nullptr;
    }
    std::vector<std::uint8_t> compressed(entry->second.length);
    file_.clear();
    file_.seekg(static_cast<std::streamoff>(entry->second.offset));
    file_.read(reinterpret_cast<char*>(compressed.data()), static_cast<std::streamsize>(compressed.size()));
    if (!file_) {
        return nullptr;
    }
    const std::vector<std::uint8_t> data = inflateTile(compressed);
    if (data.empty()) {
        return nullptr;
    }
    CachedTile loaded;
    loaded.lines = std::make_shared<const RoadTile>(decodeRoadTile(data, version_, key.first, key.second));
    loaded.signals = std::make_shared<const RoadSignals>(decodeRoadSignals(data, version_, key.first, key.second));
    cache_.emplace_front(key, std::move(loaded));
    if (cache_.size() > maximumCachedTiles) {
        cache_.pop_back();
    }
    return &cache_.front().second;
}

} // namespace citsbike
