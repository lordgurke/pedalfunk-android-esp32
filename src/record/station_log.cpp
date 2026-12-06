// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "station_log.hpp"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>

namespace citsbike
{

namespace
{

constexpr std::size_t maximumLineLength = 512;
constexpr std::size_t maximumChains = 4;

std::string_view trim(std::string_view text)
{
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) {
        text.remove_prefix(1);
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
        text.remove_suffix(1);
    }
    return text;
}

std::optional<int> parseInt(std::string_view text)
{
    text = trim(text);
    int value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc() || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

// "\tkey:\tvalue" -> value, wenn key passt
std::optional<std::string_view> valueOf(std::string_view line, std::string_view key)
{
    const std::string_view trimmed = trim(line);
    if (trimmed.size() <= key.size() || trimmed.substr(0, key.size()) != key || trimmed[key.size()] != ':') {
        return std::nullopt;
    }
    return trim(trimmed.substr(key.size() + 1));
}

} // namespace

bool isMacAddress(std::string_view text)
{
    if (text.size() != 17) {
        return false;
    }
    for (std::size_t index = 0; index < text.size(); ++index) {
        const char character = text[index];
        if (index % 3 == 2 ? character != ':' : !std::isxdigit(static_cast<unsigned char>(character))) {
            return false;
        }
    }
    return true;
}

bool parseSignal(std::string_view text, std::optional<int>& total, std::vector<int>& chains)
{
    text = trim(text);
    if (text.size() >= 3 && text.substr(text.size() - 3) == "dBm") {
        text = trim(text.substr(0, text.size() - 3));
    }
    const std::size_t bracket = text.find('[');
    total = parseInt(bracket == std::string_view::npos ? text : text.substr(0, bracket));
    if (!total) {
        return false;
    }
    chains.clear();
    if (bracket != std::string_view::npos) {
        const std::size_t closing = text.find(']', bracket);
        if (closing == std::string_view::npos) {
            return false;
        }
        std::string_view list = text.substr(bracket + 1, closing - bracket - 1);
        while (!list.empty() && chains.size() < maximumChains) {
            const std::size_t comma = list.find(',');
            const auto value = parseInt(list.substr(0, comma));
            if (!value) {
                return false;
            }
            chains.push_back(*value);
            if (comma == std::string_view::npos) {
                break;
            }
            list.remove_prefix(comma + 1);
        }
    }
    return true;
}

std::vector<StationSample> readStationLog(std::istream& input)
{
    std::vector<StationSample> samples;
    std::optional<double> blockTime;
    std::string line;
    while (std::getline(input, line)) {
        if (line.size() > maximumLineLength) {
            continue;
        }
        const std::string_view view(line);
        if (!view.empty() && view.front() == '@') {
            double time = 0.0;
            const std::string_view text = trim(view.substr(1));
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), time);
            blockTime = error == std::errc() && end == text.data() + text.size() && std::isfinite(time)
                ? std::optional<double>(time) : std::nullopt;
            continue;
        }
        if (view.starts_with("Station ")) {
            const std::string_view mac = view.substr(8, 17);
            if (!blockTime || !isMacAddress(mac)) {
                continue;
            }
            StationSample sample;
            sample.systemTimeSeconds = *blockTime;
            sample.mac = std::string(mac);
            std::transform(sample.mac.begin(), sample.mac.end(), sample.mac.begin(),
                [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
            samples.push_back(std::move(sample));
            continue;
        }
        if (samples.empty() || !blockTime || samples.back().systemTimeSeconds != *blockTime) {
            continue;
        }
        StationSample& sample = samples.back();
        if (const auto value = valueOf(view, "signal")) {
            if (!parseSignal(*value, sample.signalDbm, sample.chainSignalsDbm)) {
                sample.signalDbm.reset();
                sample.chainSignalsDbm.clear();
            }
        } else if (const auto packets = valueOf(view, "rx packets")) {
            std::uint64_t count = 0;
            const auto [end, error] = std::from_chars(packets->data(), packets->data() + packets->size(), count);
            if (error == std::errc() && end == packets->data() + packets->size()) {
                sample.rxPackets = count;
            }
        }
    }
    return samples;
}

} // namespace citsbike
