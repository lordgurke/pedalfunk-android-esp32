// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "road_map.hpp"
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace citsbike
{

// Zoomstufe, solange keine Karte geladen ist (die der Kartenbau verwendet, tools/roadmap)
constexpr int roadMapDefaultZoom = 14;

/**
 * Mehrere Kartendateien als eine Karte: eine einzelne Datei und/oder alle *.cbrm eines Verzeichnisses
 * (je Region eine Datei, docs/karten-verteilung.md).
 *
 * Der Bestand lässt sich im Betrieb neu einlesen (rescan). Wer die Menge als RoadTileSource hält, merkt davon
 * nichts außer anderen Kacheln – die Menge selbst bleibt dasselbe Objekt, auch wenn sie gerade leer ist.
 *
 * Kacheln am Rand zweier Regionen stehen in beiden Dateien und sind gleich; es gewinnt die erste Datei,
 * die eine Kachel lesbar liefert.
 */
class RoadMapSet : public RoadTileSource
{
public:
    /**
     * Was ein rescan() verändert hat (Dateinamen ohne Verzeichnis)
     */
    struct Change
    {
        std::vector<std::string> opened;
        std::vector<std::string> closed;
        // Neu vorgefunden, aber nicht nutzbar (keine Karte, andere Zoomstufe, Grenze erreicht)
        std::vector<std::string> rejected;

        bool any() const { return !opened.empty() || !closed.empty() || !rejected.empty(); }
    };

    /**
     * Liest noch nichts ein – das macht der erste rescan().
     *
     * @param file einzelne Kartendatei, leer = keine
     * @param directory Verzeichnis mit Kartendateien (*.cbrm, ohne Unterverzeichnisse), leer = keines
     * @param maximumFiles so viele Dateien höchstens (das Verzeichnis kommt von außen)
     */
    RoadMapSet(std::filesystem::path file, std::filesystem::path directory, std::size_t maximumFiles = 64);

    /**
     * Gleicht den Bestand mit dem Dateisystem ab: Neue und geänderte Dateien (Größe oder Änderungszeit) werden
     * geöffnet, verschwundene geschlossen. Eine unbrauchbare Datei wird einmal gemeldet und erst wieder
     * angefasst, wenn sie sich ändert. Wirft nicht.
     */
    Change rescan();

    // Zoomstufe der geladenen Karten; ohne Karte roadMapDefaultZoom
    int zoom() const override { return zoom_; }
    std::shared_ptr<const RoadTile> tile(int tileX, int tileY) override;

    /**
     * Ampeln der Kachel aus der ersten Karte, die sie führt. Karten ohne Ampeln (ältere Stände)
     * liefern nullptr und werden übergangen.
     */
    std::shared_ptr<const RoadSignals> signals(int tileX, int tileY) override;

    std::size_t fileCount() const { return maps_.size(); }
    // Namen der geladenen Dateien ohne Verzeichnis, sortiert
    std::vector<std::string> fileNames() const;
    // Summe über die Dateien; Randkacheln zählen je Datei
    std::size_t tileCount() const;

private:
    struct FileState
    {
        std::uintmax_t size = 0;
        std::filesystem::file_time_type modified;

        bool operator==(const FileState&) const = default;
    };

    struct Entry
    {
        FileState state;
        std::unique_ptr<RoadMapFile> map;
    };

    std::map<std::filesystem::path, FileState> wantedFiles() const;

    std::filesystem::path file_;
    std::filesystem::path directory_;
    std::size_t maximumFiles_;
    int zoom_ = roadMapDefaultZoom;
    // Nach Pfad sortiert: feste Reihenfolge bei gleichen Randkacheln
    std::map<std::filesystem::path, Entry> maps_;
    // Unbrauchbare Dateien in dem Zustand, in dem sie abgelehnt wurden
    std::map<std::filesystem::path, FileState> rejected_;
};

} // namespace citsbike
