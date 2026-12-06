// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "ride_log.hpp"
#include <zlib.h>
#include <array>
#include <charconv>
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace citsbike
{

namespace
{

// Dieselben Grenzen wie tools/ride/ride.py
constexpr std::string_view rideHeader = "# citsbike-ride 1";
constexpr std::size_t maximumLines = 20'000'000;
constexpr std::size_t maximumLineLength = 300;
// Eine Fahrt von mehreren Stunden mit 50 Hz Sensorik bleibt deutlich darunter
constexpr std::size_t maximumUncompressedSize = 2ull * 1024 * 1024 * 1024;

/**
 * Zahl aus einem Feld, nullopt bei leerem Feld
 *
 * @return nullopt wenn das Feld leer ist; bei unlesbarem oder unplausiblem Inhalt schlägt `valid` fehl
 */
std::optional<double> number(std::string_view field, double minimum, double maximum, bool& valid)
{
    if (field.empty()) {
        return std::nullopt;
    }
    double value = 0.0;
    const auto* const end = field.data() + field.size();
    const auto result = std::from_chars(field.data(), end, value);
    if (result.ec != std::errc {} || result.ptr != end || !std::isfinite(value)
        || value < minimum || value > maximum) {
        valid = false;
        return std::nullopt;
    }
    return value;
}

std::optional<std::int64_t> integer(std::string_view field, bool& valid)
{
    if (field.empty()) {
        return std::nullopt;
    }
    std::int64_t value = 0;
    const auto* const end = field.data() + field.size();
    const auto result = std::from_chars(field.data(), end, value);
    if (result.ec != std::errc {} || result.ptr != end) {
        valid = false;
        return std::nullopt;
    }
    return value;
}

std::vector<std::string_view> split(std::string_view line)
{
    std::vector<std::string_view> fields;
    std::size_t start = 0;
    while (start <= line.size()) {
        const std::size_t comma = line.find(',', start);
        if (comma == std::string_view::npos) {
            fields.push_back(line.substr(start));
            break;
        }
        fields.push_back(line.substr(start, comma - start));
        start = comma + 1;
    }
    return fields;
}

/**
 * Entpackt gzip. Eine abgebrochene Datei liefert, was bis zur Bruchstelle lesbar ist –
 * die App kann beendet worden sein, bevor der Strom abgeschlossen war.
 */
std::string inflateGzip(const std::string& compressed, bool& truncated)
{
    z_stream stream {};
    // 16 + MAX_WBITS: gzip-Rahmen statt reinem zlib
    if (inflateInit2(&stream, 16 + MAX_WBITS) != Z_OK) {
        throw std::runtime_error("zlib lässt sich nicht einrichten");
    }
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(compressed.data()));
    stream.avail_in = static_cast<uInt>(compressed.size());

    std::string output;
    std::array<char, 65536> chunk {};
    int result = Z_OK;
    while (result == Z_OK) {
        stream.next_out = reinterpret_cast<Bytef*>(chunk.data());
        stream.avail_out = static_cast<uInt>(chunk.size());
        result = inflate(&stream, Z_NO_FLUSH);
        if (result != Z_OK && result != Z_STREAM_END) {
            break;
        }
        output.append(chunk.data(), chunk.size() - stream.avail_out);
        if (output.size() > maximumUncompressedSize) {
            inflateEnd(&stream);
            throw std::runtime_error("Aufzeichnung ist zu groß");
        }
        if (stream.avail_in == 0 && result == Z_OK) {
            break;
        }
    }
    inflateEnd(&stream);
    truncated = result != Z_STREAM_END;
    if (output.empty()) {
        throw std::runtime_error("Aufzeichnung lässt sich nicht entpacken");
    }
    return output;
}

bool looksLikeGzip(const std::string& data)
{
    return data.size() >= 2 && static_cast<unsigned char>(data[0]) == 0x1F
        && static_cast<unsigned char>(data[1]) == 0x8B;
}

} // namespace

EgoReport RideFix::toEgoReport(double ageSeconds) const
{
    EgoReport report;
    report.position = position;
    report.speedMps = speedMps;
    report.headingDeg = heading();
    report.accuracyMeters = accuracyMeters;
    report.speedAccuracyMps = speedAccuracyMps;
    report.headingAccuracyDeg = bearingAccuracyDeg;
    report.yawRateDegPerSec = yawRateDegPerSec;
    report.headingTrusted = headingTrusted;
    report.ageSeconds = ageSeconds;
    return report;
}

RideTrack parseRideLog(std::string_view text)
{
    RideTrack track;
    std::optional<std::int64_t> origin;
    bool firstLine = true;
    std::size_t lineCount = 0;

    std::size_t start = 0;
    while (start <= text.size()) {
        if (++lineCount > maximumLines) {
            throw std::runtime_error("Aufzeichnung hat zu viele Zeilen");
        }
        std::size_t end = text.find('\n', start);
        const bool lastLine = end == std::string_view::npos;
        std::string_view line = text.substr(start, lastLine ? std::string_view::npos : end - start);
        start = lastLine ? text.size() + 1 : end + 1;
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }

        if (firstLine) {
            firstLine = false;
            if (line != rideHeader) {
                throw std::runtime_error("Keine Fahrt-Aufzeichnung (Kopfzeile fehlt)");
            }
            continue;
        }
        if (line.empty()) {
            continue;
        }
        if (line.size() > maximumLineLength) {
            ++track.skipped;
            continue;
        }

        const auto fields = split(line);
        if (fields.size() < 2) {
            ++track.skipped;
            continue;
        }
        const std::string_view kind = fields[0];
        bool valid = true;

        if (kind == "H") {
            if (fields.size() < 5) {
                ++track.skipped;
                continue;
            }
            const auto unixMs = integer(fields[1], valid);
            const auto nanos = integer(fields[2], valid);
            if (!valid || !unixMs || !nanos) {
                ++track.skipped;
                continue;
            }
            track.startUnixMs = *unixMs;
            track.device = std::string(fields[3]);
            track.appVersion = std::string(fields[4]);
            origin = *nanos;
            continue;
        }

        const auto nanos = integer(fields[1], valid);
        if (!valid || !nanos) {
            ++track.skipped;
            continue;
        }
        if (!origin) {
            origin = *nanos;
        }
        const double time = static_cast<double>(*nanos - *origin) / 1e9;

        if (kind == "G") {
            if (fields.size() < 7) {
                ++track.skipped;
                continue;
            }
            RideFix fix;
            fix.timeSeconds = time;
            const auto latitude = number(fields[2], -85.0, 85.0, valid);
            const auto longitude = number(fields[3], -180.0, 180.0, valid);
            fix.speedMps = number(fields[4], 0.0, 100.0, valid);
            fix.bearingDeg = number(fields[5], 0.0, 360.0, valid);
            fix.accuracyMeters = number(fields[6], 0.0, 100000.0, valid);
            if (fields.size() > 7) {
                fix.speedAccuracyMps = number(fields[7], 0.0, 100.0, valid);
            }
            if (fields.size() > 8) {
                fix.bearingAccuracyDeg = number(fields[8], 0.0, 360.0, valid);
            }
            if (fields.size() > 9) {
                fix.altitudeMeters = number(fields[9], -1000.0, 10000.0, valid);
            }
            if (!valid || !latitude || !longitude) {
                ++track.skipped;
                continue;
            }
            fix.position = { *latitude, *longitude };
            track.fixes.push_back(fix);
        } else if (kind == "F") {
            // Gehört zum letzten Standort; ohne einen ist sie bedeutungslos
            if (track.fixes.empty() || fields.size() < 5) {
                ++track.skipped;
                continue;
            }
            RideFix& fix = track.fixes.back();
            const auto fused = number(fields[2], 0.0, 360.0, valid);
            const auto yawRate = number(fields[4], -2000.0, 2000.0, valid);
            if (!valid) {
                ++track.skipped;
                continue;
            }
            fix.fusedHeadingDeg = fused;
            fix.headingTrusted = fields[3] == "1";
            fix.yawRateDegPerSec = yawRate;
        }
        // R, A, V, T und M braucht der Sendepfad nicht
    }

    return track;
}

RideTrack readRideLog(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        throw std::runtime_error("Aufzeichnung nicht lesbar: " + path.string());
    }
    std::string data((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    if (data.empty()) {
        throw std::runtime_error("Aufzeichnung ist leer: " + path.string());
    }

    bool truncated = false;
    if (looksLikeGzip(data)) {
        data = inflateGzip(data, truncated);
    }
    RideTrack track = parseRideLog(data);
    track.truncated = truncated;
    return track;
}

} // namespace citsbike
