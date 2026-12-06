// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

/*
 * its-map-query: fragt die Straßenkarte mit denselben Regeln ab wie its-rx im Fahrbetrieb.
 *
 * Eingabe (stdin): je Zeile "Breite,Länge,Kurs" in Grad; leere Zeilen und Zeilen mit # werden übersprungen.
 * Ausgabe (stdout): eine Kopfzeile, dann je Eingabezeile eine Zeile – in derselben Reihenfolge:
 *     matched,kind,layer,layerAmbiguous,roundabout,distance,cycleTrack,separateCycleway,layerAbove,layerBelow
 * Eine unbrauchbare Zeile (kein Kurs, Werte außerhalb des Bereichs) ergibt eine Zeile aus leeren Feldern.
 *
 * Für die Auswertung aufgezeichneter Fahrten, siehe docs/aufzeichnung.md.
 */
#include "junction_advisor.hpp"
#include "road_map.hpp"
#include <boost/program_options.hpp>
#include <charconv>
#include <cstdio>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

namespace
{

using namespace citsbike;

constexpr std::size_t maximumLineLength = 200;

std::optional<double> parseNumber(std::string_view text)
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) {
        text.remove_suffix(1);
    }
    double value = 0.0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || result.ec != std::errc {} || result.ptr != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

/**
 * @return Position und Kurs, oder nullopt bei einer unbrauchbaren Zeile
 */
std::optional<std::pair<GeoPosition, double>> parseLine(std::string_view line)
{
    if (line.size() > maximumLineLength) {
        return std::nullopt;
    }
    const std::size_t first = line.find(',');
    const std::size_t second = first == std::string_view::npos ? first : line.find(',', first + 1);
    if (second == std::string_view::npos || line.find(',', second + 1) != std::string_view::npos) {
        return std::nullopt;
    }
    const auto latitude = parseNumber(line.substr(0, first));
    const auto longitude = parseNumber(line.substr(first + 1, second - first - 1));
    const auto heading = parseNumber(line.substr(second + 1));
    if (!latitude || !longitude || !heading || *latitude < -85.0 || *latitude > 85.0 || *longitude < -180.0 || *longitude > 180.0
        || *heading < 0.0 || *heading >= 360.0) {
        return std::nullopt;
    }
    return std::pair { GeoPosition { *latitude, *longitude }, *heading };
}

} // namespace

int main(int argc, char** argv)
{
    namespace po = boost::program_options;
    std::string mapPath;
    po::options_description options("its-map-query");
    options.add_options()
        ("help,h", "Hilfe anzeigen")
        ("map", po::value(&mapPath)->required(), "Straßenkarte (CBRM2)");
    try {
        po::variables_map variables;
        po::store(po::parse_command_line(argc, argv, options), variables);
        if (variables.count("help")) {
            std::cout << options << "\nEingabe auf stdin: Breite,Länge,Kurs je Zeile\n";
            return 0;
        }
        po::notify(variables);

        RoadMapFile map(mapPath);
        JunctionAdvisor advisor(map);
        std::cout << "matched,kind,layer,layerAmbiguous,roundabout,distance,cycleTrack,separateCycleway,layerAbove,layerBelow\n";
        std::string line;
        while (std::getline(std::cin, line)) {
            if (line.empty() || line.front() == '#') {
                continue;
            }
            const auto query = parseLine(line);
            if (!query) {
                std::cout << ",,,,,,,,,\n";
                continue;
            }
            const MapPositionInfo info = advisor.describe(query->first, query->second);
            char distance[32];
            std::snprintf(distance, sizeof(distance), "%.1f", info.distanceMeters);
            std::cout << info.matched << ',' << info.kind << ',' << info.layer << ',' << info.layerAmbiguous << ','
                      << info.roundabout << ',' << distance << ',' << info.cycleTrack << ',' << info.separateCycleway << ','
                      << info.layerAbove << ',' << info.layerBelow << '\n';
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "its-map-query: " << error.what() << "\n";
        return 1;
    }
}
