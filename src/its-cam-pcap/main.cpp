// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

/*
 * its-cam-pcap – erzeugt die CAMs, die ein Rad von sich senden würde, und schreibt sie als
 * 802.11-Rahmen in ein pcap (Linktyp 105).
 *
 * Damit lässt sich der Sendepfad über die Luft prüfen, ohne die Firmware anzufassen: Der HackRF
 * spielt die Datei ab (tools/rf-test/srd-send.sh replay), ein zweites Pedalfunk-Gerät empfängt.
 * Siehe docs/plan-senden.md, Stufe 2.
 *
 * Mit --ride wird es zum Trockentest: Aus einer echten Fahrt entsteht, was das Rad gesendet hätte,
 * samt Auswertung. Damit lässt sich beurteilen, ob Rate, Auslöser und Güte sinnvoll aussehen,
 * ohne dass je ein Rahmen über die Luft geht.
 *
 * Gefunkt wird hier nichts – es entsteht nur eine Datei.
 */

#include "air_time.hpp"
#include "cam_sender.hpp"
#include "its_transmitter.hpp"
#include "ride_log.hpp"
#include "timeline.hpp"
#include <boost/program_options.hpp>
#include <vanetza/common/manual_runtime.hpp>
#include <boost/date_time/posix_time/posix_time.hpp>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <algorithm>
#include <deque>
#include <random>
#include <string>
#include <vector>

namespace po = boost::program_options;
using namespace citsbike;

namespace
{

constexpr std::uint32_t pcapMagicMicroseconds = 0xA1B2C3D4;
constexpr std::uint32_t linkTypeIeee80211 = 105;
constexpr std::uint32_t pcapSnapLength = 262144;

/**
 * Runtime, die das Werkzeug selbst weiterstellt – es läuft nicht in Echtzeit
 */
class SteppedRuntime : public RuntimeDriver
{
public:
    explicit SteppedRuntime(double startSeconds) :
        runtime_(clockAt(startSeconds))
    {
    }

    vanetza::Runtime& runtime() override { return runtime_; }
    void schedule() override {}

    void advanceTo(double seconds) { runtime_.trigger(clockAt(seconds)); }

    static vanetza::Clock::time_point clockAt(double utcSeconds)
    {
        const auto whole = static_cast<std::time_t>(std::floor(utcSeconds));
        const auto microseconds = std::lround((utcSeconds - static_cast<double>(whole)) * 1e6);
        return vanetza::Clock::at(boost::posix_time::from_time_t(whole)
                                  + boost::posix_time::microseconds(microseconds));
    }

private:
    vanetza::ManualRuntime runtime_;
};

/**
 * Schreibt rohe 802.11-Rahmen als pcap, wie tools/record/pfusb2pcap.py ohne Radiotap
 */
class PcapWriter
{
public:
    explicit PcapWriter(const std::filesystem::path& path) :
        stream_(path, std::ios::binary)
    {
        if (!stream_) {
            throw std::runtime_error("Datei nicht beschreibbar: " + path.string());
        }
        writeWord(pcapMagicMicroseconds);
        writeHalf(2);
        writeHalf(4);
        writeWord(0);
        writeWord(0);
        writeWord(pcapSnapLength);
        writeWord(linkTypeIeee80211);
    }

    void add(double utcSeconds, const std::vector<std::uint8_t>& frame)
    {
        const auto seconds = static_cast<std::uint32_t>(std::floor(utcSeconds));
        const auto microseconds =
            static_cast<std::uint32_t>(std::lround((utcSeconds - std::floor(utcSeconds)) * 1e6));
        writeWord(seconds);
        writeWord(microseconds);
        writeWord(static_cast<std::uint32_t>(frame.size()));
        writeWord(static_cast<std::uint32_t>(frame.size()));
        stream_.write(reinterpret_cast<const char*>(frame.data()), static_cast<std::streamsize>(frame.size()));
    }

private:
    void writeWord(std::uint32_t value)
    {
        const std::uint8_t bytes[4] { static_cast<std::uint8_t>(value), static_cast<std::uint8_t>(value >> 8),
                                      static_cast<std::uint8_t>(value >> 16), static_cast<std::uint8_t>(value >> 24) };
        stream_.write(reinterpret_cast<const char*>(bytes), sizeof(bytes));
    }

    void writeHalf(std::uint16_t value)
    {
        const std::uint8_t bytes[2] { static_cast<std::uint8_t>(value), static_cast<std::uint8_t>(value >> 8) };
        stream_.write(reinterpret_cast<const char*>(bytes), sizeof(bytes));
    }

    std::ofstream stream_;
};

StationType parseStationType(const std::string& name)
{
    for (int iFor1 = 0; iFor1 <= static_cast<int>(StationType::roadSideUnit); ++iFor1) {
        const auto candidate = static_cast<StationType>(iFor1);
        if (stationTypeKey(candidate) == name) {
            return candidate;
        }
    }
    throw std::runtime_error("Unbekannter Stationstyp: " + name);
}

/**
 * Eine Positionsmeldung der Fahrt, mit der Zeit, zu der sie vorlag
 */
struct TrackPoint
{
    double timeSeconds = 0.0;
    EgoReport report;
};

/**
 * Fahrt aus einer Zeitleiste von tools/scenario
 */
std::vector<TrackPoint> trackFromTimeline(const std::string& path, double accuracyMeters)
{
    const Timeline timeline = loadTimeline(path);
    if (timeline.ego.empty()) {
        throw std::runtime_error("Die Zeitleiste enthält keine Fahrt des Rads");
    }
    std::vector<TrackPoint> track;
    for (std::size_t iFor1 = 0; iFor1 < timeline.ego.size(); ++iFor1) {
        const TimelineEgoSample& sample = timeline.ego[iFor1];
        TrackPoint point;
        point.timeSeconds = static_cast<double>(iFor1) * timeline.egoIntervalSeconds;
        point.report.position = sample.position;
        point.report.speedMps = sample.speedMps;
        point.report.headingDeg = sample.headingDeg;
        point.report.yawRateDegPerSec = sample.yawRateDegPerSec;
        point.report.accuracyMeters = accuracyMeters;
        // Die Spur ist gerechnet, der Kurs gilt also auch im Stand
        point.report.headingTrusted = true;
        track.push_back(point);
    }
    return track;
}

/**
 * Fahrt aus einer echten Aufzeichnung der App – mit den gemessenen Güten, nicht mit Annahmen
 */
std::vector<TrackPoint> trackFromRide(const std::string& path, const RideTrack& ride)
{
    if (ride.fixes.empty()) {
        throw std::runtime_error("Die Aufzeichnung enthält keine Standorte: " + path);
    }
    std::vector<TrackPoint> track;
    const double origin = ride.fixes.front().timeSeconds;
    for (const RideFix& fix : ride.fixes) {
        TrackPoint point;
        point.timeSeconds = fix.timeSeconds - origin;
        // Der Standort wird sofort verarbeitet, also ohne Alter
        point.report = fix.toEgoReport(0.0);
        track.push_back(point);
    }
    return track;
}

/**
 * Gerade Fahrt ab einer Stelle, wenn keine Aufzeichnung angegeben ist
 */
std::vector<TrackPoint> trackFromStraightLine(const GeoPosition& origin, double speedMps, double headingDeg,
                                              double seconds, double interval, double accuracyMeters)
{
    std::vector<TrackPoint> track;
    const LocalProjection projection(origin);
    const LocalPoint direction = headingToUnitVector(headingDeg);
    for (double elapsed = 0.0; elapsed <= seconds; elapsed += interval) {
        TrackPoint point;
        point.timeSeconds = elapsed;
        point.report.position = projection.unproject(LocalPoint { direction.east * speedMps * elapsed,
                                                                  direction.north * speedMps * elapsed });
        point.report.speedMps = speedMps;
        point.report.headingDeg = headingDeg;
        point.report.accuracyMeters = accuracyMeters;
        point.report.headingTrusted = true;
        track.push_back(point);
    }
    return track;
}

/**
 * Hält mit, was über die Fahrt gesendet wurde – die Grundlage der Auswertung
 */
class SendLog
{
public:
    void add(double timeSeconds, std::size_t frameBytes)
    {
        if (!times_.empty()) {
            gaps_.push_back(timeSeconds - times_.back());
        }
        times_.push_back(timeSeconds);
        sizes_.push_back(frameBytes);
        // Luftzeit mit FCS, die die Funkschnittstelle ergänzt
        airTimes_.push_back(dot11pAirTimeMicroseconds(frameBytes + 4, Dot11pDataRate::qpskHalf));
    }

    std::size_t count() const { return times_.size(); }

    std::int64_t totalAirTimeMicroseconds() const
    {
        std::int64_t total = 0;
        for (const std::int64_t value : airTimes_) {
            total += value;
        }
        return total;
    }

    /**
     * Größter Anteil der Sendezeit in einem Fenster von einer Sekunde – das ist der Wert,
     * den EN 302 571 auf 3 % begrenzt
     */
    double peakDutyCyclePercent() const
    {
        double peak = 0.0;
        for (std::size_t iFor1 = 0; iFor1 < times_.size(); ++iFor1) {
            std::int64_t window = 0;
            for (std::size_t iFor2 = iFor1; iFor2 < times_.size() && times_[iFor2] < times_[iFor1] + 1.0; ++iFor2) {
                window += airTimes_[iFor2];
            }
            peak = std::max(peak, static_cast<double>(window) / 10000.0);
        }
        return peak;
    }

    /**
     * @return kleinster, mittlerer und größter Abstand zwischen zwei CAMs, in Sekunden
     */
    std::array<double, 3> gapRange() const
    {
        if (gaps_.empty()) {
            return { 0.0, 0.0, 0.0 };
        }
        std::vector<double> sorted = gaps_;
        std::sort(sorted.begin(), sorted.end());
        return { sorted.front(), sorted[sorted.size() / 2], sorted.back() };
    }

    std::array<std::size_t, 2> sizeRange() const
    {
        if (sizes_.empty()) {
            return { 0, 0 };
        }
        const auto [smallest, largest] = std::minmax_element(sizes_.begin(), sizes_.end());
        return { *smallest, *largest };
    }

private:
    std::vector<double> times_;
    std::vector<std::size_t> sizes_;
    std::vector<std::int64_t> airTimes_;
    std::vector<double> gaps_;
};

/**
 * @return kleinster, mittlerer und größter Wert, oder lauter Nullen ohne Werte
 */
std::array<double, 3> range(std::vector<double> values)
{
    if (values.empty()) {
        return { 0.0, 0.0, 0.0 };
    }
    std::sort(values.begin(), values.end());
    return { values.front(), values[values.size() / 2], values.back() };
}

double trackLengthMeters(const std::vector<TrackPoint>& track)
{
    double total = 0.0;
    for (std::size_t iFor1 = 1; iFor1 < track.size(); ++iFor1) {
        const LocalProjection projection(track[iFor1 - 1].report.position);
        const LocalPoint point = projection.project(track[iFor1].report.position);
        total += std::hypot(point.east, point.north);
    }
    return total;
}

} // namespace

int main(int argc, char* argv[])
{
    std::string output = "cyclist-cam.pcap";
    std::string timelineFile;
    std::string rideFile;
    std::string typeName = "cyclist";
    GeoPosition origin { 52.5163, 13.3777 };
    double speedMps = 5.0;
    double headingDeg = 90.0;
    double seconds = 10.0;
    double interval = 0.1;
    double accuracyMeters = 4.0;
    std::uint32_t stationId = 0;

    po::options_description options("its-cam-pcap – eigene CAMs als pcap");
    options.add_options()
        ("help,h", "Hilfe anzeigen")
        ("output,o", po::value(&output)->default_value(output), "Zieldatei (pcap, Linktyp 105); leer = nur auswerten")
        ("ride", po::value(&rideFile), "Fahrt-Aufzeichnung der App (.ride oder .ride.gz) als Quelle")
        ("play", po::value(&timelineFile), "Zeitleiste von tools/scenario als Quelle")
        ("type", po::value(&typeName)->default_value(typeName), "Stationstyp, z.B. cyclist oder pedestrian")
        ("station-id", po::value(&stationId), "Pseudonym (Vorgabe: zufällig)")
        ("latitude", po::value(&origin.latitudeDeg)->default_value(origin.latitudeDeg), "Startbreite")
        ("longitude", po::value(&origin.longitudeDeg)->default_value(origin.longitudeDeg), "Startlänge")
        ("speed", po::value(&speedMps)->default_value(speedMps), "Geschwindigkeit [m/s]")
        ("heading", po::value(&headingDeg)->default_value(headingDeg), "Kurs [Grad]")
        ("seconds", po::value(&seconds)->default_value(seconds), "Dauer der Fahrt [s]")
        ("interval", po::value(&interval)->default_value(interval), "Abstand der Positionsmeldungen [s]")
        ("accuracy", po::value(&accuracyMeters)->default_value(accuracyMeters),
         "Genauigkeit der Position [m, 68 %]; bei --ride nur, wo die Aufzeichnung keine hat");

    po::variables_map arguments;
    try {
        po::store(po::parse_command_line(argc, argv, options), arguments);
        po::notify(arguments);
    } catch (const std::exception& error) {
        std::cerr << error.what() << "\n" << options << "\n";
        return 2;
    }
    if (arguments.count("help")) {
        std::cout << options << "\n";
        return 0;
    }

    try {
        if (interval <= 0.0) {
            throw std::runtime_error("--interval muss größer als null sein");
        }
        if (!rideFile.empty() && !timelineFile.empty()) {
            throw std::runtime_error("--ride und --play schließen sich aus");
        }
        if (stationId == 0) {
            std::random_device device;
            std::uniform_int_distribution<std::uint32_t> distribution(1, 0xFFFFFFFE);
            stationId = distribution(device);
        }

        const StationType stationType = parseStationType(typeName);

        std::vector<TrackPoint> track;
        std::string source;
        // Startzeit der pcap-Zeitstempel: bei einer echten Fahrt deren Uhrzeit
        double startTime = 1762000000.0;
        RideTrack ride;
        if (!rideFile.empty()) {
            ride = readRideLog(rideFile);
            track = trackFromRide(rideFile, ride);
            source = "Aufzeichnung " + rideFile;
            if (ride.startUnixMs > 0) {
                startTime = static_cast<double>(ride.startUnixMs) / 1000.0;
            }
        } else if (!timelineFile.empty()) {
            track = trackFromTimeline(timelineFile, accuracyMeters);
            source = "Zeitleiste " + timelineFile;
        } else {
            track = trackFromStraightLine(origin, speedMps, headingDeg, seconds, interval, accuracyMeters);
            source = "gerade Strecke";
        }
        if (track.size() < 2) {
            throw std::runtime_error("Die Fahrt hat zu wenige Standorte");
        }

        SteppedRuntime driver(startTime);
        std::optional<PcapWriter> writer;
        if (!output.empty()) {
            writer.emplace(output);
        }

        double frameTime = startTime;
        double elapsed = 0.0;
        SendLog sendLog;

        ItsTransmitterSettings settings;
        settings.stationId = stationId;
        settings.stationType = stationType;
        settings.macAddress = macFromStationId(stationId);
        ItsTransmitter transmitter(driver, [&](std::vector<std::uint8_t>&& frame) {
            sendLog.add(elapsed, frame.size());
            if (writer) {
                writer->add(frameTime, frame);
            }
        }, settings);

        CamSender sender(stationId, stationType);
        std::vector<double> reportedAccuracy;
        std::vector<double> sentSpeeds;
        for (const TrackPoint& point : track) {
            elapsed = point.timeSeconds;
            frameTime = startTime + elapsed;
            driver.advanceTo(frameTime);

            EgoReport report = point.report;
            if (!report.accuracyMeters && !rideFile.empty()) {
                // Die Aufzeichnung hatte hier keine Güte; ohne sie wird nicht gesendet
                report.accuracyMeters = std::nullopt;
            }
            if (report.accuracyMeters) {
                reportedAccuracy.push_back(*report.accuracyMeters);
            }

            const auto now = TimePoint {} + std::chrono::milliseconds(std::llround(elapsed * 1000.0));
            if (const auto state = sender.update(report, now)) {
                if (state->speedMps) {
                    sentSpeeds.push_back(*state->speedMps);
                }
                transmitter.sendCam(*state);
            }
        }

        const auto& statistics = sender.statistics();
        const auto transmitterStatistics = transmitter.statistics();
        const double duration = track.back().timeSeconds - track.front().timeSeconds;
        const auto gaps = sendLog.gapRange();
        const auto sizes = sendLog.sizeRange();
        const auto accuracy = range(reportedAccuracy);
        const auto speeds = range(sentSpeeds);

        std::cout << "Quelle: " << source << "\n";
        if (!rideFile.empty()) {
            std::cout << "  Gerät: " << (ride.device.empty() ? "unbekannt" : ride.device)
                      << ", App " << (ride.appVersion.empty() ? "unbekannt" : ride.appVersion) << "\n";
            if (ride.skipped > 0 || ride.truncated) {
                std::cout << "  übersprungene Zeilen: " << ride.skipped
                          << (ride.truncated ? ", Datei bricht ab" : "") << "\n";
            }
        }
        std::cout << "Fahrt: " << track.size() << " Standorte über " << duration << " s, "
                  << trackLengthMeters(track) << " m\n"
                  << "  Positionsgüte [m, 68 %]: " << accuracy[0] << " / " << accuracy[1] << " / " << accuracy[2]
                  << " (klein / mittel / groß)\n";

        std::cout << "\nCAMs: " << statistics.sent;
        if (duration > 0.0) {
            std::cout << " in " << duration << " s = " << (statistics.sent / duration) << " Hz im Mittel";
        }
        std::cout << "\n"
                  << "  Auslöser: Strecke " << statistics.byPosition
                  << ", Kurs " << statistics.byHeading
                  << ", Tempo " << statistics.bySpeed
                  << ", Zeitablauf " << statistics.byElapsed
                  << ", Kurs wurde verlässlich " << statistics.byHeadingAvailability
                  << ", erste " << statistics.byFirst << "\n"
                  << "  nicht gesendet: " << statistics.suppressed() << " ("
                  << "Güte " << statistics.suppressedTooCoarse
                  << ", veraltet " << statistics.suppressedTooOld
                  << ", unplausibel " << statistics.suppressedImplausible
                  << ", zu früh " << statistics.suppressedTooSoon
                  << ", unverändert " << statistics.suppressedNoChange << ")\n";
        if (statistics.sent > 1) {
            std::cout << "  Abstände [s]: " << gaps[0] << " / " << gaps[1] << " / " << gaps[2]
                      << " (kurz / mittel / längste Lücke)\n";
        }
        if (!sentSpeeds.empty()) {
            std::cout << "  gemeldetes Tempo [m/s]: " << speeds[0] << " / " << speeds[1] << " / " << speeds[2] << "\n";
        }

        std::cout << "\nFunk: " << sendLog.count() << " Rahmen, " << sizes[0] << " bis " << sizes[1]
                  << " Byte ohne FCS\n"
                  << "  Luftzeit bei 6 Mbit/s: " << (sendLog.totalAirTimeMicroseconds() / 1000.0) << " ms";
        if (duration > 0.0) {
            std::cout << ", im Mittel " << (sendLog.totalAirTimeMicroseconds() / (duration * 10000.0)) << " %";
        }
        std::cout << "\n  Spitze je Sekunde: " << sendLog.peakDutyCyclePercent() << " % (erlaubt sind 3 %)\n"
                  << "  DCC: " << transmitterStatistics.dccState << ", Abstand " << transmitterStatistics.dccIntervalMs
                  << " ms; vom Router abgelehnt " << transmitterStatistics.rejected
                  << ", von DCC verworfen " << transmitterStatistics.droppedByDcc << "\n";

        std::cout << "\nPseudonym: " << stationId << ", Typ: " << stationTypeKey(stationType) << "\n";
        if (writer) {
            std::cout << "Datei: " << output << " (Linktyp 105, ohne FCS)\n"
                      << "Senden: tools/rf-test/srd-send.sh replay " << output << " 5825 <tx-vga>\n";
        } else {
            std::cout << "Keine Datei geschrieben (--output leer)\n";
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Fehler: " << error.what() << "\n";
        return 1;
    }
}
