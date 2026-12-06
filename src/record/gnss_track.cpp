// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "gnss_track.hpp"
#include <boost/json/parse.hpp>
#include <boost/json/value.hpp>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <string>

namespace citsbike
{

namespace
{

// Gegen kaputte oder böswillige Dateien
constexpr std::size_t maximumLineLength = 4096;

std::optional<int> parseDigits(std::string_view text, std::size_t position, std::size_t length)
{
    if (position + length > text.size()) {
        return std::nullopt;
    }
    int value = 0;
    const char* begin = text.data() + position;
    const auto [end, error] = std::from_chars(begin, begin + length, value);
    if (error != std::errc() || end != begin + length) {
        return std::nullopt;
    }
    return value;
}

// Tage seit 1970-01-01 für ein Datum im gregorianischen Kalender (H. Hinnant, days_from_civil)
long daysFromCivil(int year, int month, int day)
{
    year -= month <= 2 ? 1 : 0;
    const long era = (year >= 0 ? year : year - 399) / 400;
    const long yearOfEra = year - era * 400;
    const long dayOfYear = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    const long dayOfEra = yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear;
    return era * 146097 + dayOfEra - 719468;
}

std::optional<double> numberField(const boost::json::object& object, std::string_view key)
{
    const auto* found = object.if_contains(key);
    if (!found || !found->is_number()) {
        return std::nullopt;
    }
    const double value = found->to_number<double>();
    return std::isfinite(value) ? std::optional<double>(value) : std::nullopt;
}

} // namespace

std::optional<double> parseIsoUtc(std::string_view text)
{
    // JJJJ-MM-TTTHH:MM:SS[.sss]Z
    if (text.size() < 20 || text[4] != '-' || text[7] != '-' || text[10] != 'T' || text[13] != ':' || text[16] != ':'
        || text.back() != 'Z') {
        return std::nullopt;
    }
    const auto year = parseDigits(text, 0, 4);
    const auto month = parseDigits(text, 5, 2);
    const auto day = parseDigits(text, 8, 2);
    const auto hour = parseDigits(text, 11, 2);
    const auto minute = parseDigits(text, 14, 2);
    const auto second = parseDigits(text, 17, 2);
    if (!year || !month || !day || !hour || !minute || !second || *month < 1 || *month > 12 || *day < 1 || *day > 31
        || *hour > 23 || *minute > 59 || *second > 60) {
        return std::nullopt;
    }
    double fraction = 0.0;
    const std::string_view rest = text.substr(19, text.size() - 20);
    if (!rest.empty()) {
        if (rest[0] != '.' || rest.size() < 2 || rest.size() > 10) {
            return std::nullopt;
        }
        double scale = 0.1;
        for (const char digit : rest.substr(1)) {
            if (digit < '0' || digit > '9') {
                return std::nullopt;
            }
            fraction += (digit - '0') * scale;
            scale /= 10.0;
        }
    }
    const long days = daysFromCivil(*year, *month, *day);
    return static_cast<double>(days) * 86400.0 + *hour * 3600.0 + *minute * 60.0 + *second + fraction;
}

std::optional<GnssFix> parseGnssLine(std::string_view line)
{
    if (line.size() > maximumLineLength) {
        return std::nullopt;
    }
    const std::size_t jsonStart = line.find('{');
    if (jsonStart == std::string_view::npos) {
        return std::nullopt;
    }
    // Präfix "... <Sekunden.Mikrosekunden>: "
    std::string_view prefix = line.substr(0, jsonStart);
    while (!prefix.empty() && (prefix.back() == ' ' || prefix.back() == ':')) {
        prefix.remove_suffix(1);
    }
    const std::size_t tokenStart = prefix.find_last_of(' ');
    const std::string_view systemTimeText = tokenStart == std::string_view::npos ? prefix : prefix.substr(tokenStart + 1);
    double systemTime = 0.0;
    const auto [end, error] = std::from_chars(systemTimeText.data(), systemTimeText.data() + systemTimeText.size(), systemTime);
    if (error != std::errc() || end != systemTimeText.data() + systemTimeText.size() || !std::isfinite(systemTime)) {
        return std::nullopt;
    }

    boost::system::error_code parseError;
    const boost::json::value json = boost::json::parse(line.substr(jsonStart), parseError);
    if (parseError || !json.is_object()) {
        return std::nullopt;
    }
    const boost::json::object& object = json.get_object();
    const auto* messageClass = object.if_contains("class");
    if (!messageClass || !messageClass->is_string() || messageClass->get_string() != "TPV") {
        return std::nullopt;
    }

    GnssFix fix;
    fix.systemTimeSeconds = systemTime;
    fix.mode = static_cast<int>(numberField(object, "mode").value_or(0.0));
    if (const auto* time = object.if_contains("time"); time && time->is_string()) {
        fix.gnssTimeSeconds = parseIsoUtc(std::string_view(time->get_string()));
    }
    const auto latitude = numberField(object, "lat");
    const auto longitude = numberField(object, "lon");
    if (!latitude || !longitude || std::abs(*latitude) > 90.0 || std::abs(*longitude) > 180.0) {
        // Ohne Position zählt die Zeile nicht als Fix
        fix.mode = std::min(fix.mode, 1);
    } else {
        fix.position = GeoPosition { *latitude, *longitude };
    }
    if (const auto speed = numberField(object, "speed"); speed && *speed >= 0.0) {
        fix.speedMps = speed;
    }
    if (const auto track = numberField(object, "track"); track && *track >= 0.0 && *track < 360.0) {
        fix.trackDeg = track;
    }
    return fix;
}

std::vector<GnssFix> readGnssTrack(std::istream& input)
{
    std::vector<GnssFix> fixes;
    std::string line;
    while (std::getline(input, line)) {
        if (auto fix = parseGnssLine(line)) {
            fixes.push_back(*fix);
        }
    }
    std::sort(fixes.begin(), fixes.end(),
        [](const GnssFix& a, const GnssFix& b) { return a.systemTimeSeconds < b.systemTimeSeconds; });
    return fixes;
}

std::optional<double> clockOffsetSeconds(const std::vector<GnssFix>& fixes)
{
    std::vector<double> offsets;
    for (const GnssFix& fix : fixes) {
        if (fix.hasFix() && fix.gnssTimeSeconds) {
            offsets.push_back(*fix.gnssTimeSeconds - fix.systemTimeSeconds);
        }
    }
    if (offsets.empty()) {
        return std::nullopt;
    }
    const auto middle = offsets.begin() + static_cast<std::ptrdiff_t>(offsets.size() / 2);
    std::nth_element(offsets.begin(), middle, offsets.end());
    return *middle;
}

} // namespace citsbike
