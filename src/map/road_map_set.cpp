// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "road_map_set.hpp"
#include <exception>
#include <system_error>
#include <utility>

namespace citsbike
{

RoadMapSet::RoadMapSet(std::filesystem::path file, std::filesystem::path directory, std::size_t maximumFiles) :
    file_(std::move(file)),
    directory_(std::move(directory)),
    maximumFiles_(maximumFiles)
{
}

std::map<std::filesystem::path, RoadMapSet::FileState> RoadMapSet::wantedFiles() const
{
    std::map<std::filesystem::path, FileState> wanted;
    // Fehler (Datei verschwindet während des Lesens, Rechte) heißen nur: diese Datei gibt es gerade nicht
    const auto add = [&wanted](const std::filesystem::path& path) {
        std::error_code errorCode;
        if (!std::filesystem::is_regular_file(path, errorCode) || errorCode) {
            return;
        }
        const std::uintmax_t size = std::filesystem::file_size(path, errorCode);
        if (errorCode) {
            return;
        }
        const auto modified = std::filesystem::last_write_time(path, errorCode);
        if (errorCode) {
            return;
        }
        wanted[path] = FileState { size, modified };
    };

    if (!file_.empty()) {
        add(file_);
    }
    if (!directory_.empty()) {
        std::error_code errorCode;
        std::filesystem::directory_iterator entries(directory_, errorCode);
        for (; !errorCode && entries != std::filesystem::directory_iterator(); entries.increment(errorCode)) {
            // Nur fertige Karten: Ein Download legt seine Teildatei unter anderem Namen ab und benennt um
            if (entries->path().extension() == ".cbrm") {
                add(entries->path());
            }
        }
    }
    return wanted;
}

RoadMapSet::Change RoadMapSet::rescan()
{
    Change change;
    const auto wanted = wantedFiles();

    for (auto entry = maps_.begin(); entry != maps_.end();) {
        const auto still = wanted.find(entry->first);
        // Eine geänderte Datei wird unten neu geöffnet
        if (still == wanted.end() || still->second != entry->second.state) {
            if (still == wanted.end()) {
                change.closed.push_back(entry->first.filename().string());
            }
            entry = maps_.erase(entry);
        } else {
            ++entry;
        }
    }
    std::erase_if(rejected_, [&wanted](const auto& entry) {
        const auto still = wanted.find(entry.first);
        return still == wanted.end() || still->second != entry.second;
    });
    if (maps_.empty()) {
        // Ohne Karte ist die Zoomstufe wieder offen: Die nächste Datei legt sie fest
        zoom_ = roadMapDefaultZoom;
    }

    for (const auto& [path, state] : wanted) {
        if (maps_.contains(path) || rejected_.contains(path)) {
            continue;
        }
        std::unique_ptr<RoadMapFile> map;
        if (maps_.size() < maximumFiles_) {
            try {
                map = std::make_unique<RoadMapFile>(path);
            } catch (const std::exception&) {
                // Keine Karte oder gerade nicht lesbar
            }
        }
        // Alle Karten müssen dieselbe Zoomstufe haben, sonst passten die Kachelnummern nicht zusammen
        if (!map || (!maps_.empty() && map->zoom() != zoom_)) {
            rejected_[path] = state;
            change.rejected.push_back(path.filename().string());
            continue;
        }
        zoom_ = map->zoom();
        maps_[path] = Entry { state, std::move(map) };
        change.opened.push_back(path.filename().string());
    }
    return change;
}

std::shared_ptr<const RoadTile> RoadMapSet::tile(int tileX, int tileY)
{
    for (auto& [path, entry] : maps_) {
        if (auto found = entry.map->tile(tileX, tileY)) {
            return found;
        }
    }
    return nullptr;
}

std::shared_ptr<const RoadSignals> RoadMapSet::signals(int tileX, int tileY)
{
    for (auto& [path, entry] : maps_) {
        if (auto found = entry.map->signals(tileX, tileY)) {
            return found;
        }
    }
    return nullptr;
}

std::vector<std::string> RoadMapSet::fileNames() const
{
    std::vector<std::string> names;
    for (const auto& [path, entry] : maps_) {
        names.push_back(path.filename().string());
    }
    return names;
}

std::size_t RoadMapSet::tileCount() const
{
    std::size_t count = 0;
    for (const auto& [path, entry] : maps_) {
        count += entry.map->tileCount();
    }
    return count;
}

} // namespace citsbike
