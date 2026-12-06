// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

/*
 * its-record-report: wertet eine Sitzung von its-record.service aus (docs/mitschnitt.md).
 *
 * Spielt die empfangenen Rahmen durch denselben Empfangsweg wie its-rx (GN-Router, BTP, Dekoder) und den
 * Ampel-Tracker mit der GNSS-Spur der Sitzung. Schreibt in das Ausgabeverzeichnis:
 *     report.txt     je Sender und Kreuzung: wann, wie weit weg, wie stark, angezeigt oder warum nicht
 *     report.gpx     eigene Spur, Kreuzungen und Sender als Wegpunkte
 *     timeline.csv   je Sekunde Position, Anzeige und nächstgelegene Kreuzung mit Diagnose
 * Der Bericht geht zusätzlich nach stdout.
 */
#include "replay.hpp"
#include "report.hpp"
#include "station_log.hpp"
#include <boost/program_options.hpp>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

namespace
{

using namespace citsbike;

/**
 * "+0200" / "-0130" in Sekunden
 */
std::optional<int> parseUtcOffset(std::string_view text)
{
    if (text.size() != 5 || (text[0] != '+' && text[0] != '-')) {
        return std::nullopt;
    }
    int hours = 0;
    int minutes = 0;
    const auto hoursResult = std::from_chars(text.data() + 1, text.data() + 3, hours);
    const auto minutesResult = std::from_chars(text.data() + 3, text.data() + 5, minutes);
    if (hoursResult.ec != std::errc {} || hoursResult.ptr != text.data() + 3 || minutesResult.ec != std::errc {}
        || minutesResult.ptr != text.data() + 5 || hours > 14 || minutes > 59) {
        return std::nullopt;
    }
    const int seconds = hours * 3600 + minutes * 60;
    return text[0] == '-' ? -seconds : seconds;
}

template<typename Writer>
void writeFile(const std::filesystem::path& path, Writer&& writer)
{
    std::ofstream output(path);
    if (!output) {
        throw std::runtime_error("kann nicht schreiben: " + path.string());
    }
    writer(output);
    if (!output) {
        throw std::runtime_error("Fehler beim Schreiben: " + path.string());
    }
}

} // namespace

int main(int argc, char* argv[])
{
    namespace po = boost::program_options;
    std::string sessionText;
    std::string outputText;
    std::string roleText;
    std::string utcOffsetText;
    std::string mapText;
    std::string mapDirectoryText;
    po::options_description options("its-record-report <sitzung> [Optionen]");
    options.add_options()
        ("help,h", "Hilfe")
        ("session", po::value(&sessionText), "Verzeichnis einer Sitzung (rx.pcap*, gnss.jsonl, stations.txt)")
        ("output,o", po::value(&outputText), "Ausgabeverzeichnis (Standard: die Sitzung)")
        ("role", po::value(&roleText)->default_value("cyclist"), "Rolle für die Ampelauswahl: cyclist | car | pedestrian")
        ("utc-offset", po::value(&utcOffsetText)->default_value("+0000"), "Uhrzeiten im Bericht mit diesem Versatz zu UTC, z.B. +0200")
        ("map", po::value(&mapText), "Straßenkarte (CBRM2) für die Bewertung – ohne sie fehlen Brücken-, Kreisverkehr- und Radweg-Regel")
        ("map-directory", po::value(&mapDirectoryText), "Verzeichnis mit Regionskarten");
    po::positional_options_description positional;
    positional.add("session", 1);

    try {
        po::variables_map variables;
        po::store(po::command_line_parser(argc, argv).options(options).positional(positional).run(), variables);
        po::notify(variables);
        if (variables.count("help") || sessionText.empty()) {
            std::cout << options << "\n";
            return sessionText.empty() && !variables.count("help") ? 2 : 0;
        }

        const auto role = roadUserRoleFromKey(roleText);
        const auto utcOffset = parseUtcOffset(utcOffsetText);
        if (!role || !utcOffset) {
            std::cerr << "Ungültige Rolle oder ungültiger UTC-Versatz\n";
            return 2;
        }
        const std::filesystem::path session(sessionText);
        const bool isCapture = std::filesystem::is_regular_file(session);
        if (!isCapture && !std::filesystem::is_directory(session)) {
            std::cerr << "Keine Sitzung und kein Mitschnitt: " << session << "\n";
            return 2;
        }
        // Bei einer einzelnen Datei liegen die Ergebnisse neben ihr
        const std::filesystem::path defaultOutput = isCapture ? session.parent_path() : session;
        const std::filesystem::path outputDirectory =
            outputText.empty() ? (defaultOutput.empty() ? std::filesystem::path(".") : defaultOutput)
                               : std::filesystem::path(outputText);
        if (!std::filesystem::is_directory(outputDirectory)) {
            std::cerr << "Ausgabeverzeichnis fehlt: " << outputDirectory << "\n";
            return 2;
        }

        ReplayInput input;
        input.role = *role;
        input.mapFile = mapText;
        input.mapDirectory = mapDirectoryText;
        if (!mapText.empty() && !std::filesystem::exists(mapText)) {
            std::cerr << "Karte fehlt: " << mapText << "\n";
            return 2;
        }
        ReportSettings settings;
        std::vector<StationSample> stationSamples;
        std::optional<double> clockOffset;

        if (isCapture) {
            std::ifstream capture(session, std::ios::binary);
            if (!capture) {
                std::cerr << "Kann nicht lesen: " << session << "\n";
                return 2;
            }
            const UsbCaptureContent content = readUsbCapture(capture);
            input.captureFrames = content.frames;
            input.fixes = content.fixes;
            input.motionSamples = content.motionSamples;
            stationSamples = content.stations;
            settings.capture = content;
            settings.sessionName = session.filename().string();
            if (!content.hasWallClock) {
                std::cerr << "Hinweis: Der Mitschnitt trägt keine Uhrzeit (keine Positionen mit Zeit). "
                             "Alle Zeiten sind Sekunden ab Mitschnittbeginn.\n";
            }
        } else {
            input.pcapFiles = sortedPcapFiles(session);
            if (std::ifstream gnss(session / "gnss.jsonl"); gnss) {
                input.fixes = readGnssTrack(gnss);
            }
            clockOffset = clockOffsetSeconds(input.fixes);
            input.clockOffsetSeconds = clockOffset.value_or(0.0);
            if (std::ifstream stations(session / "stations.txt"); stations) {
                stationSamples = readStationLog(stations);
            }
            settings.sessionName = std::filesystem::absolute(session).lexically_normal().filename().string();
            if (settings.sessionName.empty()) {
                settings.sessionName = std::filesystem::absolute(session).lexically_normal().parent_path().filename().string();
            }
        }

        settings.utcOffsetSeconds = *utcOffset;
        settings.role = *role;
        settings.mapUsed = !mapText.empty() || !mapDirectoryText.empty();
        settings.clockOffsetSeconds = clockOffset;
        settings.gnssFixCount = input.fixes.size();

        Report report(settings);
        const ReplayResult result = replay(input, report);
        report.addStationSamples(stationSamples);

        writeFile(outputDirectory / "report.txt", [&](std::ostream& output) { report.writeText(output, result); });
        writeFile(outputDirectory / "report.gpx", [&](std::ostream& output) { report.writeGpx(output, input.fixes); });
        writeFile(outputDirectory / "timeline.csv", [&](std::ostream& output) { report.writeTimeline(output); });
        report.writeText(std::cout, result);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "its-record-report: " << error.what() << "\n";
        return 1;
    }
}
