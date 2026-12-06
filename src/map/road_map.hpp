// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "geo.hpp"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <list>
#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace citsbike
{

/**
 * Punkt in globalen Karteneinheiten: Web-Mercator bei fester Zoomstufe, eine Kachel = roadMapExtent Einheiten.
 * x wächst nach Osten, y nach Süden.
 */
struct MapPoint
{
    double x = 0.0;
    double y = 0.0;
};

constexpr int roadMapExtent = 4096;

// Kennzeichen eines Linienzugs (Format CBRM2, siehe tools/roadmap/roadmap.py)
constexpr unsigned roadOnewayForward = 1u << 0;
constexpr unsigned roadOnewayReverse = 1u << 1;
constexpr unsigned roadBicycleBothWays = 1u << 2;
// Teil eines Kreisverkehrs (ältere Karten setzen das Bit nie)
constexpr unsigned roadRoundabout = 1u << 3;
// Radweg-Kennzeichen (in der Datei die oberen Bits des Klassen-Bytes; ältere Karten setzen sie nie):
// baulich getrennter Radweg rechts bzw. links der Straße in Linienrichtung, oder der Linienzug ist selbst ein Radweg
constexpr unsigned roadCycleTrackRight = 1u << 8;
constexpr unsigned roadCycleTrackLeft = 1u << 9;
constexpr unsigned roadCycleway = 1u << 10;

/**
 * Ebene aus dem Kennzeichen-Byte (Bit 4–7, Zweierkomplement): 0 ebenerdig, Brücken darüber, Tunnel darunter
 */
constexpr int roadLayerFromFlags(unsigned flags)
{
    const int raw = static_cast<int>((flags >> 4) & 0x0Fu);
    return raw >= 8 ? raw - 16 : raw;
}

struct RoadLine
{
    // 0 Fernstraße, 1 Hauptstraße, 2 Nebenstraße, 3 Rad-/Feldweg
    int kind = 0;
    unsigned flags = 0;
    // km/h, 0 = unbekannt, 255 = keine Begrenzung
    int speedLimit = 0;
    // Ebene laut Karte; ältere Karten kennen nur 0
    int layer = 0;
    // Globale Karteneinheiten, in Richtung des OSM-Wegs
    std::vector<MapPoint> points;
};

using RoadTile = std::vector<RoadLine>;

/**
 * Eine in der Karte eingetragene Lichtsignalanlage (OSM: highway=traffic_signals bzw. eine Furt mit
 * Signal). Die Ebene erbt sie vom Weg, an dem sie hängt – damit lässt sich eine Kreuzung auf einer
 * Brücke von der Straße darunter unterscheiden, was die MAPEM selbst nicht hergeben.
 *
 * Nur Karten ab dem Kennzeichen mapHasSignals führen sie.
 */
struct RoadSignal
{
    // Globale Karteneinheiten
    MapPoint point;
    int layer = 0;
};

using RoadSignals = std::vector<RoadSignal>;

MapPoint projectToMap(const GeoPosition& position, int zoom);
GeoPosition unprojectFromMap(const MapPoint& point, int zoom);

/**
 * @return Meter je Karteneinheit auf dieser Breite
 */
double metersPerMapUnit(double latitudeDeg, int zoom);

/**
 * Quelle der Straßenkacheln – im Betrieb die Kartendatei, in Tests der Speicher
 */
class RoadTileSource
{
public:
    virtual int zoom() const = 0;

    /**
     * @return Linienzüge der Kachel oder nullptr, wenn sie fehlt oder beschädigt ist
     */
    virtual std::shared_ptr<const RoadTile> tile(int tileX, int tileY) = 0;

    /**
     * Ampeln der Kachel. Quellen ohne diese Angabe (ältere Karten, Tests) liefern nullptr – das ist
     * etwas anderes als eine leere Liste, die heißt "hier ist keine Ampel".
     */
    virtual std::shared_ptr<const RoadSignals> signals(int, int) { return nullptr; }

    virtual ~RoadTileSource() = default;
};

/**
 * Offline-Straßenkarte im Format CBRM1/CBRM2 (erzeugt von tools/roadmap).
 *
 * Der Index wird beim Öffnen gelesen, Kacheln bei Bedarf entpackt und in kleiner Zahl im Speicher gehalten.
 * Die Datei kommt von außen: Längen und Offsets werden geprüft.
 */
class RoadMapFile : public RoadTileSource
{
public:
    /**
     * @throws std::runtime_error wenn die Datei fehlt oder keine gültige Karte ist
     */
    explicit RoadMapFile(const std::filesystem::path& path);

    int zoom() const override { return zoom_; }
    int version() const { return version_; }
    // Führt diese Karte Ampeln? (Kennzeichen im Kopf; ältere Karten: nein)
    bool hasSignals() const { return hasSignals_; }
    std::size_t tileCount() const { return index_.size(); }

    std::shared_ptr<const RoadTile> tile(int tileX, int tileY) override;
    std::shared_ptr<const RoadSignals> signals(int tileX, int tileY) override;

private:
    struct IndexEntry
    {
        std::uint64_t offset = 0;
        std::uint32_t length = 0;
    };

    using TileKey = std::pair<int, int>;

    struct CachedTile
    {
        std::shared_ptr<const RoadTile> lines;
        std::shared_ptr<const RoadSignals> signals;
    };

    const CachedTile* load(const TileKey& key);

    std::ifstream file_;
    int version_ = 0;
    int zoom_ = 0;
    bool hasSignals_ = false;
    std::map<TileKey, IndexEntry> index_;
    // Zuletzt benutzte Kacheln vorn
    std::list<std::pair<TileKey, CachedTile>> cache_;
};

/**
 * Entpackte Kacheldaten in Linienzüge (globale Einheiten). Abgeschnittene Daten liefern, was bis dahin gültig war.
 *
 * @param version 1 = ohne Kennzeichen/Tempolimit, 2 = mit
 */
RoadTile decodeRoadTile(const std::vector<std::uint8_t>& data, int version, int tileX, int tileY);

/**
 * Ampeln aus denselben Kacheldaten. Sie stehen hinter den Linienzügen; fehlt der Block (ältere Karte),
 * ist das Ergebnis leer.
 */
RoadSignals decodeRoadSignals(const std::vector<std::uint8_t>& data, int version, int tileX, int tileY);

} // namespace citsbike
