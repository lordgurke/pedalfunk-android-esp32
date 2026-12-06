// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

/*
 * Mitschnitt (its-record.service): Leser für pcap, GNSS-Spur und Signalstärken, dazu die Auswertung
 * Ende zu Ende – echte GeoNetworking-Rahmen mit den (anonymisierten) Ampel-Fixtures durch Wiedergabe und Bericht.
 */
#include "fixtures/cam_messages.hpp"
#include "fixtures/gn_frame_factory.hpp"
#include "fixtures/hex.hpp"
#include "fixtures/traffic_light_messages.hpp"
#include "gnss_track.hpp"
#include "message_decoder.hpp"
#include "pcap_reader.hpp"
#include "replay.hpp"
#include "report.hpp"
#include "station_log.hpp"
#include "usb_capture.hpp"
#include <vanetza/btp/header.hpp>
#include <vanetza/btp/header_conversion.hpp>
#include <vanetza/btp/ports.hpp>
#include <vanetza/common/its_aid.hpp>
#include <vanetza/common/manual_runtime.hpp>
#include <vanetza/dcc/data_request.hpp>
#include <vanetza/dcc/interface.hpp>
#include <vanetza/geonet/data_confirm.hpp>
#include <vanetza/geonet/data_request.hpp>
#include <vanetza/geonet/mib.hpp>
#include <vanetza/geonet/router.hpp>
#include <vanetza/net/ethernet_header.hpp>
#include <vanetza/net/packet.hpp>
#include <vanetza/security/delegating_security_entity.hpp>
#include <vanetza/security/v3/sign_service.hpp>
#include <vanetza/security/verify_service.hpp>
#include <vanetza/units/angle.hpp>
#include <vanetza/units/length.hpp>
#include <boost/date_time/posix_time/posix_time.hpp>
#include <gtest/gtest.h>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace citsbike;
using citsbike::fixtures::FrameFactory;
using citsbike::fixtures::fromHex;

namespace
{

void put32(std::string& bytes, std::uint32_t value, bool bigEndian = false)
{
    for (int index = 0; index < 4; ++index) {
        const int shift = bigEndian ? (3 - index) * 8 : index * 8;
        bytes.push_back(static_cast<char>((value >> shift) & 0xff));
    }
}

void put16(std::string& bytes, std::uint16_t value, bool bigEndian = false)
{
    bytes.push_back(static_cast<char>(bigEndian ? value >> 8 : value & 0xff));
    bytes.push_back(static_cast<char>(bigEndian ? value & 0xff : value >> 8));
}

std::string pcapHeader(std::uint32_t magic = 0xa1b2c3d4, bool bigEndian = false)
{
    std::string bytes;
    put32(bytes, magic, bigEndian);
    put16(bytes, 2, bigEndian);
    put16(bytes, 4, bigEndian);
    put32(bytes, 0, bigEndian);
    put32(bytes, 0, bigEndian);
    put32(bytes, 262144, bigEndian);
    put32(bytes, PcapReader::linkTypeEthernet, bigEndian);
    return bytes;
}

std::string pcapRecord(std::uint32_t seconds, std::uint32_t fraction, const std::string& data, bool bigEndian = false,
                       std::optional<std::uint32_t> capturedBytes = std::nullopt)
{
    std::string bytes;
    put32(bytes, seconds, bigEndian);
    put32(bytes, fraction, bigEndian);
    put32(bytes, capturedBytes.value_or(static_cast<std::uint32_t>(data.size())), bigEndian);
    put32(bytes, static_cast<std::uint32_t>(data.size()), bigEndian);
    return bytes + data;
}

} // namespace

TEST(PcapReader, ReadsMicrosecondsLittleEndian)
{
    std::istringstream input(pcapHeader() + pcapRecord(100, 250000, "abc") + pcapRecord(101, 0, "de"));
    PcapReader reader(input);
    EXPECT_EQ(reader.linkType(), PcapReader::linkTypeEthernet);
    const auto first = reader.next();
    ASSERT_TRUE(first.has_value());
    EXPECT_DOUBLE_EQ(first->timeSeconds, 100.25);
    EXPECT_EQ(std::string(first->data.begin(), first->data.end()), "abc");
    const auto second = reader.next();
    ASSERT_TRUE(second.has_value());
    EXPECT_DOUBLE_EQ(second->timeSeconds, 101.0);
    EXPECT_FALSE(reader.next().has_value());
}

TEST(PcapReader, ReadsNanosecondsBigEndian)
{
    std::istringstream input(pcapHeader(0xa1b23c4d, true) + pcapRecord(7, 500000000, "x", true));
    PcapReader reader(input);
    const auto frame = reader.next();
    ASSERT_TRUE(frame.has_value());
    EXPECT_DOUBLE_EQ(frame->timeSeconds, 7.5);
}

TEST(PcapReader, StopsAtTruncatedFrameAndRejectsBrokenFiles)
{
    std::string truncated = pcapHeader() + pcapRecord(1, 0, "complete") + pcapRecord(2, 0, "cut off");
    truncated.resize(truncated.size() - 3);
    std::istringstream input(truncated);
    PcapReader reader(input);
    EXPECT_TRUE(reader.next().has_value());
    EXPECT_FALSE(reader.next().has_value());

    std::istringstream notPcap(std::string(24, 'x'));
    EXPECT_THROW(PcapReader { notPcap }, PcapError);

    std::istringstream oversized(pcapHeader() + pcapRecord(1, 0, "", false, PcapReader::maximumFrameBytes + 1));
    PcapReader oversizedReader(oversized);
    EXPECT_THROW(oversizedReader.next(), PcapError);
}

TEST(GnssTrack, ParsesIsoTime)
{
    EXPECT_DOUBLE_EQ(*parseIsoUtc("1970-01-01T00:00:00Z"), 0.0);
    EXPECT_NEAR(*parseIsoUtc("2026-10-16T19:15:59.200Z"), 1792178159.2, 1e-6);
    EXPECT_FALSE(parseIsoUtc("2026-10-16 19:15:59Z").has_value());
    EXPECT_FALSE(parseIsoUtc("2026-13-16T19:15:59Z").has_value());
    EXPECT_FALSE(parseIsoUtc("2026-10-16T19:15:59.2x0Z").has_value());
}

TEST(GnssTrack, ParsesTpvLinesFromGpspipe)
{
    const auto fix = parseGnssLine(
        R"(2026-10-16 19:15:59 1792178159.244446: {"class":"TPV","device":"/dev/ttyACM0","mode":3,)"
        R"("time":"2026-10-16T19:15:59.200Z","lat":52.5163,"lon":13.3777,"track":21.866,"speed":4.5})");
    ASSERT_TRUE(fix.has_value());
    EXPECT_DOUBLE_EQ(fix->systemTimeSeconds, 1792178159.244446);
    EXPECT_NEAR(*fix->gnssTimeSeconds, 1792178159.2, 1e-6);
    EXPECT_TRUE(fix->hasFix());
    EXPECT_DOUBLE_EQ(fix->position.latitudeDeg, 52.5163);
    EXPECT_DOUBLE_EQ(*fix->trackDeg, 21.866);
    EXPECT_DOUBLE_EQ(*fix->speedMps, 4.5);

    const auto noFix = parseGnssLine(R"(2026-10-16 19:15:59 1792178159.1: {"class":"TPV","mode":1})");
    ASSERT_TRUE(noFix.has_value());
    EXPECT_FALSE(noFix->hasFix());

    // Fix ohne Position zählt nicht
    EXPECT_FALSE(parseGnssLine(R"(1.0: {"class":"TPV","mode":3})")->hasFix());
    EXPECT_FALSE(parseGnssLine(R"(1.0: {"class":"SKY"})").has_value());
    EXPECT_FALSE(parseGnssLine("kaputt").has_value());
    EXPECT_FALSE(parseGnssLine(R"(x: {"class":"TPV"})").has_value());
    EXPECT_FALSE(parseGnssLine(R"(1.0: {"class":"TPV",)").has_value());
}

TEST(GnssTrack, ClockOffsetIsMedianOfFixes)
{
    std::vector<GnssFix> fixes;
    for (const double offset : { 3600.1, 3600.0, 3599.9, 0.0, 3600.0 }) {
        GnssFix fix;
        fix.systemTimeSeconds = 1000.0;
        fix.gnssTimeSeconds = 1000.0 + offset;
        fix.mode = 3;
        fixes.push_back(fix);
    }
    EXPECT_NEAR(*clockOffsetSeconds(fixes), 3600.0, 1e-9);

    fixes.front().mode = 1;
    fixes.resize(1);
    EXPECT_FALSE(clockOffsetSeconds(fixes).has_value());
}

TEST(StationLog, ReadsSignalPerSenderAndAntenna)
{
    std::istringstream input(
        "@1792178159.500000000\n"
        "Station 00:0D:41:12:39:0C (on its0)\n"
        "\tinactive time:\t120 ms\n"
        "\trx packets:\t12\n"
        "\tsignal:  \t-70 [-72, -75] dBm\n"
        "\tsignal avg:\t-71 [-73, -76] dBm\n"
        "Station 02:00:5e:10:00:01 (on its0)\n"
        "\tsignal:  \t-88 dBm\n"
        "@kaputt\n"
        "Station 02:00:5e:10:00:02 (on its0)\n"
        "@1792178161.5\n"
        "Station 00:0d:41:12:39:0c (on its0)\n"
        "\trx packets:\t15\n"
        "\tsignal:  \t-69 [-70, -80] dBm\n");
    const auto samples = readStationLog(input);
    ASSERT_EQ(samples.size(), 3u);
    EXPECT_EQ(samples[0].mac, "00:0d:41:12:39:0c");
    EXPECT_DOUBLE_EQ(samples[0].systemTimeSeconds, 1792178159.5);
    EXPECT_EQ(*samples[0].signalDbm, -70);
    EXPECT_EQ(samples[0].chainSignalsDbm, (std::vector<int> { -72, -75 }));
    EXPECT_EQ(*samples[0].rxPackets, 12u);
    EXPECT_EQ(*samples[1].signalDbm, -88);
    EXPECT_TRUE(samples[1].chainSignalsDbm.empty());
    EXPECT_FALSE(samples[1].rxPackets.has_value());
    EXPECT_EQ(*samples[2].rxPackets, 15u);
}

TEST(StationLog, RejectsBrokenSignalsAndAddresses)
{
    std::optional<int> total;
    std::vector<int> chains;
    EXPECT_FALSE(parseSignal("-70 [-72, x] dBm", total, chains));
    EXPECT_FALSE(parseSignal("dBm", total, chains));
    EXPECT_FALSE(parseSignal("-70 [-72 dBm", total, chains));
    EXPECT_TRUE(isMacAddress("00:0d:41:12:39:0c"));
    EXPECT_FALSE(isMacAddress("00:0d:41:12:39"));
    EXPECT_FALSE(isMacAddress("00-0d-41-12-39-0c"));
}

namespace
{

/**
 * Eine Stelle 30 m vor einer Haltlinie der Fixture-Kreuzung, an der die Anzeige die Ampel zeigt
 */
std::optional<std::pair<GeoPosition, double>> positionWithLight(const MapObservation& map, const SpatObservation& spat)
{
    TrafficLightTracker tracker;
    const TimePoint now {};
    tracker.updateMap(map, now);
    tracker.updateSpat(spat, now);
    const IntersectionGeometry& geometry = map.intersections.front();
    const LocalProjection projection(geometry.referencePoint);
    for (const MapLane& lane : geometry.ingressLanes) {
        if (lane.nodes.size() < 2) {
            continue;
        }
        const double headingDeg = bearingDeg(lane.nodes[1], lane.nodes[0]);
        const LocalPoint direction = headingToUnitVector(headingDeg);
        const LocalPoint point { lane.nodes[0].east - direction.east * 30.0, lane.nodes[0].north - direction.north * 30.0 };
        EgoState ego;
        ego.hasFix = true;
        ego.position = projection.unproject(point);
        ego.speedMps = 5.0;
        ego.headingDeg = headingDeg;
        if (tracker.evaluate(ego, now)) {
            return std::make_pair(ego.position, headingDeg);
        }
    }
    return std::nullopt;
}

class RecordReplayTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        session_ = std::filesystem::temp_directory_path()
            / std::format("citsbike-record-{}", ::testing::UnitTest::GetInstance()->random_seed());
        std::filesystem::remove_all(session_);
        std::filesystem::create_directories(session_);
    }

    void TearDown() override { std::filesystem::remove_all(session_); }

    std::filesystem::path session_;
};

} // namespace

TEST_F(RecordReplayTest, ReplaysSessionThroughReceiverAndTrafficLights)
{
    const auto mapBytes = fromHex(fixtures::mapemHex);
    const auto spatBytes = fromHex(fixtures::spatemStraightGreenHex);
    const MapObservation map = decodeMapem(mapBytes.data(), mapBytes.size()).value();
    const SpatObservation spat = decodeSpatem(spatBytes.data(), spatBytes.size()).value();
    const auto egoPlace = positionWithLight(map, spat);
    ASSERT_TRUE(egoPlace.has_value());
    const GeoPosition reference = map.intersections.front().referencePoint;

    // Die Uhr des Pi ging eine Stunde nach: pcap und Systemzeit der GNSS-Zeilen liegen 3600 s zurück
    const double start = *parseIsoUtc("2026-10-16T19:00:00Z");
    const double clockError = -3600.0;

    FrameFactory factory(start);
    std::string pcap = pcapHeader();
    const auto addFrame = [&](double time, const std::vector<std::uint8_t>& message, vanetza::btp::port_type port, vanetza::ItsAid aid) {
        const std::string frame = factory.frame(time, reference, message, port, aid);
        const double systemTime = time + clockError;
        const auto seconds = static_cast<std::uint32_t>(std::floor(systemTime));
        pcap += pcapRecord(seconds, static_cast<std::uint32_t>(std::lround((systemTime - seconds) * 1e6)), frame);
    };
    addFrame(start + 2.0, mapBytes, vanetza::btp::ports::TOPO, vanetza::aid::RLT);
    for (int iFor1 = 0; iFor1 < 30; ++iFor1) {
        addFrame(start + 2.05 + iFor1 * 0.1, spatBytes, vanetza::btp::ports::SPAT, vanetza::aid::TLM);
    }
    addFrame(start + 3.0, mapBytes, vanetza::btp::ports::TOPO, vanetza::aid::RLT);
    std::ofstream(session_ / "rx.pcap0", std::ios::binary) << pcap;
    // Leere Datei aus dem Ringpuffer (noch nichts geschrieben) wird übergangen
    std::ofstream(session_ / "rx.pcap1", std::ios::binary) << pcapHeader();

    {
        std::ofstream gnss(session_ / "gnss.jsonl");
        for (int second = 0; second <= 9; ++second) {
            gnss << std::format(R"(2026-10-16 18:00:{:02} {:.6f}: {{"class":"TPV","mode":3,"time":"2026-10-16T19:00:{:02}.000Z",)"
                                R"("lat":{:.8f},"lon":{:.8f},"speed":5.0,"track":{:.3f}}})",
                                second, start + second + clockError + 0.05, second, egoPlace->first.latitudeDeg,
                                egoPlace->first.longitudeDeg, egoPlace->second)
                 << "\n";
        }
    }
    {
        std::ofstream stations(session_ / "stations.txt");
        stations << std::format("@{:.9f}\nStation 02:00:5e:10:00:01 (on its0)\n\trx packets:\t10\n\tsignal:  \t-78 [-79, -92] dBm\n",
                                start + 2.5 + clockError);
    }

    ReplayInput input;
    input.pcapFiles = sortedPcapFiles(session_);
    ASSERT_EQ(input.pcapFiles.size(), 1u);
    std::ifstream gnss(session_ / "gnss.jsonl");
    input.fixes = readGnssTrack(gnss);
    ASSERT_EQ(input.fixes.size(), 10u);
    const auto offset = clockOffsetSeconds(input.fixes);
    ASSERT_TRUE(offset.has_value());
    EXPECT_NEAR(*offset, 3600.0, 0.1);
    input.clockOffsetSeconds = *offset;

    ReportSettings settings;
    settings.sessionName = "test";
    settings.clockOffsetSeconds = offset;
    settings.gnssFixCount = input.fixes.size();
    Report report(settings);
    const ReplayResult result = replay(input, report);
    std::ifstream stationsInput(session_ / "stations.txt");
    report.addStationSamples(readStationLog(stationsInput));

    // Alles kam durch Router und Dekoder, nichts wurde gesendet
    EXPECT_EQ(result.statistics.receivedFrames, 32u);
    EXPECT_EQ(result.statistics.mapemCount, 2u);
    EXPECT_EQ(result.statistics.spatemCount, 30u);
    EXPECT_EQ(result.statistics.routerDrops, 0u);
    EXPECT_EQ(result.statistics.undecodableCount, 0u);
    EXPECT_EQ(result.statistics.suppressedTransmissions, 0u);

    std::ostringstream text;
    report.writeText(text, result);
    const std::string reportText = text.str();
    EXPECT_NE(reportText.find("Systemzeit um +3600.0 s korrigiert"), std::string::npos) << reportText;
    EXPECT_NE(reportText.find("02:00:5e:10:00:01 · GN-Typ roadSideUnit"), std::string::npos) << reportText;
    // Zeiten korrigiert: der erste Rahmen kam um 19:00:02 UTC – abzüglich der 50 ms, die gpspipe die Position später bekam
    EXPECT_NE(reportText.find("gehört 19:00:01–19:00:04"), std::string::npos) << reportText;
    EXPECT_NE(reportText.find("SPATEM 30"), std::string::npos) << reportText;
    EXPECT_NE(reportText.find("Signal -78 … -78 dBm, Median -78 dBm aus 1 Messung;"), std::string::npos) << reportText;
    EXPECT_NE(reportText.find("Rolle:     Rad"), std::string::npos) << reportText;
    EXPECT_NE(reportText.find("je Antenne (Median): -79, -92 dBm"), std::string::npos) << reportText;
    EXPECT_NE(reportText.find("Anzeige: "), std::string::npos) << reportText;
    EXPECT_EQ(reportText.find("Anzeige: nie"), std::string::npos) << reportText;

    std::ostringstream gpx;
    report.writeGpx(gpx, input.fixes);
    EXPECT_NE(gpx.str().find("<trkpt"), std::string::npos);
    EXPECT_NE(gpx.str().find("<name>Kreuzung "), std::string::npos);
    EXPECT_NE(gpx.str().find("<time>2026-10-16T19:00:00.000Z</time>"), std::string::npos) << gpx.str();

    std::ostringstream timeline;
    report.writeTimeline(timeline);
    const std::string timelineText = timeline.str();
    EXPECT_NE(timelineText.find(",passed,"), std::string::npos) << timelineText;
    EXPECT_NE(timelineText.find(",stale-signals,"), std::string::npos) << timelineText;
}

TEST(DiagnosisText, NamesReasonAndValues)
{
    IntersectionDiagnosis diagnosis;
    diagnosis.failed = ApproachCheck::distance;
    diagnosis.alongMeters = 320.0;
    EXPECT_EQ(describeDiagnosis(diagnosis), "320 m vor der Haltlinie (höchstens 250 m)");
    diagnosis.alongMeters = -20.0;
    EXPECT_EQ(describeDiagnosis(diagnosis), "20 m hinter der Haltlinie (höchstens 8 m)");

    diagnosis.failed = ApproachCheck::staleSignals;
    diagnosis.signalAgeSeconds = 3.44;
    diagnosis.alongMeters = 40.0;
    diagnosis.acrossMeters = -3.0;
    diagnosis.headingDifferenceDeg = 12.0;
    EXPECT_EQ(describeDiagnosis(diagnosis),
              "SPATEM 3.4 s alt (höchstens 2 s); Lage zur besten Zufahrt: 40 m vor der Haltlinie, 3 m seitlich, Kurs 12° daneben");
}

namespace
{

/**
 * Baut einen Mitschnitt des USB-Stroms: Kennung, dann Blöcke aus Zeit (u64 LE, µs), Länge (u32 LE), Bytes
 */
class CaptureBuilder
{
public:
    CaptureBuilder() : content_("PFUSB001") {}

    void block(double writerSeconds, const std::vector<std::uint8_t>& bytes)
    {
        const auto micros = static_cast<std::uint64_t>(std::llround(writerSeconds * 1e6));
        for (int iFor1 = 0; iFor1 < 8; ++iFor1) {
            content_ += static_cast<char>(micros >> (8 * iFor1));
        }
        const auto length = static_cast<std::uint32_t>(bytes.size());
        for (int iFor1 = 0; iFor1 < 4; ++iFor1) {
            content_ += static_cast<char>(length >> (8 * iFor1));
        }
        content_.append(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    }

    const std::string& content() const { return content_; }

private:
    std::string content_;
};

std::vector<std::uint8_t> frameRecordBytes(const std::string& ethernet, double espSeconds, std::int8_t rssiDbm)
{
    const std::vector<std::uint8_t> raw(ethernet.begin(), ethernet.end());
    UsbFrameRecord record;
    record.espTimeMicros = static_cast<std::uint64_t>(std::llround(espSeconds * 1e6));
    record.rssiDbm = rssiDbm;
    record.hasFcs = true;
    record.frame = ethernetToDot11(raw, true);
    return encodeUsbRecord(record);
}

std::vector<std::uint8_t> statusRecordBytes(double espSeconds)
{
    UsbStatusRecord record;
    record.firmwareMinor = 2;
    record.channelMhz = 5900;
    record.radioReady = true;
    record.espTimeMicros = static_cast<std::uint64_t>(std::llround(espSeconds * 1e6));
    record.diagnostics = UsbStatusDiagnostics { 42, 0, 0, 0, 1 };
    return encodeUsbRecord(record);
}

std::vector<std::uint8_t> positionRecordBytes(double writerSeconds, const GeoPosition& position, double headingDeg,
                                              double clockSeconds, double speedMps = 5.0,
                                              std::optional<double> yawRateDegPerSec = std::nullopt,
                                              std::optional<double> accelerationMps2 = std::nullopt)
{
    UsbPositionRecord record;
    record.writerTimeMicros = static_cast<std::uint64_t>(std::llround(writerSeconds * 1e6));
    record.latitudeDeg = position.latitudeDeg;
    record.longitudeDeg = position.longitudeDeg;
    record.speedMps = speedMps;
    record.headingDeg = headingDeg;
    record.accuracyMeters = 4.0;
    record.clockTimeMs = static_cast<std::int64_t>(std::llround(clockSeconds * 1e3));
    record.yawRateDegPerSec = yawRateDegPerSec;
    record.accelerationMps2 = accelerationMps2;
    return encodeUsbRecord(record);
}

} // namespace

/**
 * Die App schreibt den letzten Fix erneut, wenn sich die Beschleunigung ändert – mit dessen
 * Gültigkeitszeitpunkt. Drehrate und Beschleunigung misst sie aber beim Senden: Zeit aus dem Block.
 */
TEST(UsbCaptureReader, MotionFollowsBlockTime)
{
    const double clockStart = *parseIsoUtc("2026-12-06T15:00:00Z");
    const double writerStart = 100.0;
    const GeoPosition place { 51.27, 7.19 };
    CaptureBuilder capture;
    capture.block(writerStart + 0.05, positionRecordBytes(writerStart, place, 90.0, clockStart, 5.0, 3.0, 0.1));
    // Derselbe Fix 0,6 s später nachgeschickt, jetzt bremst das Rad und lenkt nach rechts
    capture.block(writerStart + 0.65, positionRecordBytes(writerStart, place, 90.0, clockStart, 5.0, -8.0, -2.5));
    capture.block(writerStart + 1.05, positionRecordBytes(writerStart + 1.0, place, 90.0, clockStart + 1.0, 3.0));

    std::istringstream stream(capture.content());
    const UsbCaptureContent content = readUsbCapture(stream);

    ASSERT_EQ(content.motionSamples.size(), 3u);
    EXPECT_NEAR(content.motionSamples[0].timeSeconds, clockStart + 0.05, 1e-3);
    EXPECT_NEAR(*content.motionSamples[0].accelerationMps2, 0.1, 0.005);
    EXPECT_NEAR(*content.motionSamples[0].yawRateDegPerSec, 3.0, 0.005);
    EXPECT_NEAR(content.motionSamples[1].timeSeconds, clockStart + 0.65, 1e-3);
    EXPECT_NEAR(*content.motionSamples[1].accelerationMps2, -2.5, 0.005);
    // Ohne Werte (keine Sensoren, Achse nicht bestätigt) gelten auch keine mehr
    EXPECT_FALSE(content.motionSamples[2].accelerationMps2.has_value());
    EXPECT_FALSE(content.motionSamples[2].yawRateDegPerSec.has_value());

    // Die Wiedergabe für den Bericht übernimmt sie erst ab dieser Zeit
    ReplayEgo ego(content.fixes, 0.0, content.motionSamples);
    const TimePoint now = SteadyClock::now();
    const EgoState before = ego.at(clockStart + 0.3, now);
    EXPECT_NEAR(*before.accelerationMps2, 0.1, 0.005);
    EXPECT_NEAR(*before.yawRateDegPerSec, 3.0, 0.005);
    const EgoState braking = ego.at(clockStart + 0.7, now);
    EXPECT_NEAR(*braking.accelerationMps2, -2.5, 0.005);
    EXPECT_NEAR(*braking.yawRateDegPerSec, -8.0, 0.005);
    const EgoState after = ego.at(clockStart + 1.1, now);
    EXPECT_FALSE(after.accelerationMps2.has_value());
    EXPECT_FALSE(after.yawRateDegPerSec.has_value());
}

/**
 * Ein fusionierter Kurs gilt wie in der Engine auch im Stand; ein reiner GNSS-Kurs dort nicht
 */
TEST(UsbCaptureReader, TrustedHeadingCountsAtStandstill)
{
    const double clockStart = *parseIsoUtc("2026-12-06T15:00:00Z");
    const GeoPosition place { 51.27, 7.19 };
    const auto standing = [&](double second, double headingDeg, bool trusted) {
        UsbPositionRecord record;
        record.writerTimeMicros = static_cast<std::uint64_t>(std::llround((10.0 + second) * 1e6));
        record.latitudeDeg = place.latitudeDeg;
        record.longitudeDeg = place.longitudeDeg;
        record.speedMps = 0.0;
        record.headingDeg = headingDeg;
        record.headingTrusted = trusted;
        record.clockTimeMs = static_cast<std::int64_t>(std::llround((clockStart + second) * 1e3));
        return encodeUsbRecord(record);
    };
    CaptureBuilder capture;
    capture.block(10.05, standing(0.0, 45.0, true));
    capture.block(11.05, standing(1.0, 200.0, false));

    std::istringstream stream(capture.content());
    const UsbCaptureContent content = readUsbCapture(stream);
    ASSERT_EQ(content.fixes.size(), 2u);
    EXPECT_TRUE(content.fixes[0].headingTrusted);

    ReplayEgo ego(content.fixes, 0.0, content.motionSamples);
    const TimePoint now = SteadyClock::now();
    EXPECT_NEAR(*ego.at(clockStart + 0.5, now).headingDeg, 45.0, 0.01);
    // Ungesicherter Kurs im Stand: der verlässliche bleibt stehen
    EXPECT_NEAR(*ego.at(clockStart + 1.5, now).headingDeg, 45.0, 0.01);
}

/**
 * Ein USB-Mitschnitt für sich: Rahmen und eigene Position in einer Datei, Ampelanzeige wie bei einer
 * Sitzung des Pi. Die Uhr des Schreibers läuft unabhängig von der Uhrzeit – die Spur holt sie aus den
 * Positionsdatensätzen.
 */
TEST_F(RecordReplayTest, ReplaysUsbCaptureWithItsOwnPositions)
{
    const auto mapBytes = fromHex(fixtures::mapemHex);
    const auto spatBytes = fromHex(fixtures::spatemStraightGreenHex);
    const MapObservation map = decodeMapem(mapBytes.data(), mapBytes.size()).value();
    const SpatObservation spat = decodeSpatem(spatBytes.data(), spatBytes.size()).value();
    const auto egoPlace = positionWithLight(map, spat);
    ASSERT_TRUE(egoPlace.has_value());
    const GeoPosition reference = map.intersections.front().referencePoint;

    const double clockStart = *parseIsoUtc("2026-10-24T18:07:50Z");
    // Die Uhr des Schreibers zählt seit dem Einschalten des Smartphones, nicht seit 1970
    const double writerStart = 1234.0;

    FrameFactory factory(clockStart);
    CaptureBuilder capture;
    const auto addFrame = [&](double offset, const std::vector<std::uint8_t>& message, vanetza::btp::port_type port,
                              vanetza::ItsAid aid, std::int8_t rssiDbm) {
        const std::string ethernet = factory.frame(clockStart + offset, reference, message, port, aid);
        // Die ESP-Uhr hat ihren eigenen Nullpunkt: 500 s vor dem Mitschnittbeginn gestartet
        capture.block(writerStart + offset, frameRecordBytes(ethernet, 500.0 + offset, rssiDbm));
    };

    capture.block(writerStart, statusRecordBytes(500.0));
    addFrame(2.0, mapBytes, vanetza::btp::ports::TOPO, vanetza::aid::RLT, -70);
    for (int iFor1 = 0; iFor1 < 30; ++iFor1) {
        addFrame(2.05 + iFor1 * 0.1, spatBytes, vanetza::btp::ports::SPAT, vanetza::aid::TLM, -72);
    }
    addFrame(3.0, mapBytes, vanetza::btp::ports::TOPO, vanetza::aid::RLT, -68);
    for (int second = 0; second <= 9; ++second) {
        capture.block(writerStart + second + 0.02,
                      positionRecordBytes(writerStart + second, egoPlace->first, egoPlace->second, clockStart + second));
    }
    capture.block(writerStart + 9.5, statusRecordBytes(509.5));

    std::istringstream stream(capture.content());
    const UsbCaptureContent content = readUsbCapture(stream);

    EXPECT_EQ(content.frames.size(), 32u);
    EXPECT_EQ(content.positions, 10u);
    EXPECT_EQ(content.fixes.size(), 10u);
    EXPECT_EQ(content.stations.size(), 32u);
    EXPECT_EQ(content.fcsErrors, 0u);
    EXPECT_EQ(content.rejectedFrames, 0u);
    EXPECT_EQ(content.stream.crcErrors, 0u);
    ASSERT_TRUE(content.lastStatus.has_value());
    EXPECT_EQ(content.lastStatus->channelMhz, 5900);
    ASSERT_TRUE(content.lastStatus->diagnostics.has_value());
    EXPECT_EQ(content.lastStatus->diagnostics->framesSeen, 42u);
    // Die Uhr kommt aus den Positionen, nicht aus der Uhr des Schreibers
    EXPECT_TRUE(content.hasWallClock);
    EXPECT_NEAR(content.frames.front().timeSeconds, clockStart + 2.0, 0.05);
    EXPECT_NEAR(content.fixes.front().systemTimeSeconds, clockStart, 0.05);
    EXPECT_EQ(content.frames.front().sourceMac, "02:00:5e:10:00:01");
    EXPECT_EQ(content.frames.front().rssiDbm, -70);

    ReplayInput input;
    input.captureFrames = content.frames;
    input.fixes = content.fixes;

    ReportSettings settings;
    settings.sessionName = "esp-20261024-180750.pfusb";
    settings.capture = content;
    Report report(settings);
    const ReplayResult result = replay(input, report);
    report.addStationSamples(content.stations);

    EXPECT_EQ(result.statistics.receivedFrames, 32u);
    EXPECT_EQ(result.statistics.mapemCount, 2u);
    EXPECT_EQ(result.statistics.spatemCount, 30u);
    EXPECT_EQ(result.statistics.routerDrops, 0u);
    EXPECT_EQ(result.statistics.undecodableCount, 0u);
    EXPECT_EQ(result.statistics.suppressedTransmissions, 0u);

    std::ostringstream text;
    report.writeText(text, result);
    const std::string reportText = text.str();
    EXPECT_NE(reportText.find("USB-Mitschnitt des ESP32"), std::string::npos) << reportText;
    EXPECT_NE(reportText.find("Firmware 0.2.0, 5900 MHz, Funk bereit"), std::string::npos) << reportText;
    EXPECT_NE(reportText.find("aus dem Mitschnitt selbst"), std::string::npos) << reportText;
    EXPECT_NE(reportText.find("02:00:5e:10:00:01 · GN-Typ roadSideUnit"), std::string::npos) << reportText;
    // Das Signal kommt aus dem RSSI der Rahmen, nicht aus stations.txt
    EXPECT_NE(reportText.find("Signal -72 … -68 dBm"), std::string::npos) << reportText;
    // Der Kern: Mit der Position aus dem Mitschnitt ordnet der Tracker die Ampel zu
    EXPECT_EQ(reportText.find("Anzeige: nie"), std::string::npos) << reportText;
    EXPECT_NE(reportText.find("Kreuzungen (1)"), std::string::npos) << reportText;
}

/**
 * Ohne Positionsdatensätze bleibt der Mitschnitt auswertbar, nur ohne Uhrzeit und ohne Ampelzuordnung
 */
TEST_F(RecordReplayTest, UsbCaptureWithoutPositionsHasNoWallClock)
{
    const auto mapBytes = fromHex(fixtures::mapemHex);
    const MapObservation map = decodeMapem(mapBytes.data(), mapBytes.size()).value();
    const GeoPosition reference = map.intersections.front().referencePoint;
    const double clockStart = *parseIsoUtc("2026-10-24T18:07:50Z");

    FrameFactory factory(clockStart);
    CaptureBuilder capture;
    const std::string ethernet = factory.frame(clockStart + 1.0, reference, mapBytes, vanetza::btp::ports::TOPO,
                                               vanetza::aid::RLT);
    capture.block(10.0, frameRecordBytes(ethernet, 1000.0, -75));

    std::istringstream stream(capture.content());
    const UsbCaptureContent content = readUsbCapture(stream);
    EXPECT_FALSE(content.hasWallClock);
    EXPECT_EQ(content.positions, 0u);
    ASSERT_EQ(content.frames.size(), 1u);
    // Ohne Status gilt die Blockzeit, ohne Positionen bleibt sie unverschoben
    EXPECT_NEAR(content.frames.front().timeSeconds, 10.0, 0.01);
}

TEST(UsbCaptureReader, RejectsForeignAndBrokenFiles)
{
    std::istringstream foreign("NOTPFUSB");
    EXPECT_THROW(readUsbCapture(foreign), UsbCaptureError);

    std::istringstream empty("");
    EXPECT_THROW(readUsbCapture(empty), UsbCaptureError);

    // Blockkopf angeschnitten
    std::istringstream truncated(std::string("PFUSB001") + std::string(5, '\0'));
    EXPECT_THROW(readUsbCapture(truncated), UsbCaptureError);

    // Unplausible Länge
    std::string oversized = "PFUSB001";
    oversized += std::string(8, '\0');
    oversized += std::string { '\x00', '\x00', '\x00', '\x10' };
    std::istringstream oversizedStream(oversized);
    EXPECT_THROW(readUsbCapture(oversizedStream), UsbCaptureError);
}

/**
 * Der Bericht weist Warnungen vor Fahrzeugen aus – dieselbe Bewertung wie im Betrieb.
 * Aufbau: ein Pkw fährt mit 8,3 m/s aus 40 m Entfernung auf den Standort zu (echte, anonymisierte CAM).
 */
TEST_F(RecordReplayTest, ReportsVehicleWarningsFromTheSituationTracker)
{
    const auto camBytes = fromHex(fixtures::realCarCamHex);
    const CamObservation cam = decodeCam(camBytes.data(), camBytes.size()).value();
    // Standort auf der Fahrtlinie des Fahrzeugs, 40 m vor ihm
    const GeoPosition ego { 52.5160264, 13.3780827 };
    const double clockStart = *parseIsoUtc("2026-10-25T18:00:00Z");
    const double writerStart = 500.0;

    FrameFactory factory(clockStart);
    CaptureBuilder capture;
    capture.block(writerStart, statusRecordBytes(100.0));
    for (int iFor1 = 0; iFor1 < 12; ++iFor1) {
        const double offset = iFor1 * 0.5;
        const std::string ethernet = factory.frame(clockStart + offset, cam.position, camBytes,
                                                   vanetza::btp::ports::CAM, vanetza::aid::CA);
        capture.block(writerStart + offset, frameRecordBytes(ethernet, 100.0 + offset, -65));
    }
    // Zu Fuß quer zur Anfahrtslinie: Wer ihr davonläuft, bekommt keine Warnung
    for (int second = 0; second <= 6; ++second) {
        capture.block(writerStart + second + 0.05,
                      positionRecordBytes(writerStart + second, ego, 49.6, clockStart + second, 1.3));
    }

    std::istringstream stream(capture.content());
    const UsbCaptureContent content = readUsbCapture(stream);
    ASSERT_EQ(content.frames.size(), 12u);
    ASSERT_EQ(content.fixes.size(), 7u);

    ReplayInput input;
    input.captureFrames = content.frames;
    input.fixes = content.fixes;

    ReportSettings settings;
    settings.sessionName = "warnung.pfusb";
    settings.capture = content;
    Report report(settings);
    const ReplayResult result = replay(input, report);
    EXPECT_EQ(result.statistics.camCount, 12u);

    std::ostringstream text;
    report.writeText(text, result);
    const std::string reportText = text.str();
    // Der Kern: Die Warnung steht im Bericht, mit Station, Stufe und dem knappsten Moment
    EXPECT_EQ(reportText.find("Warnungen (0)"), std::string::npos) << reportText;
    EXPECT_NE(reportText.find("Station 1002002 (passengerCar)"), std::string::npos) << reportText;
    EXPECT_NE(reportText.find("vorausberechnet"), std::string::npos) << reportText;
    EXPECT_NE(reportText.find("Konflikt in"), std::string::npos) << reportText;
    // Ohne Karte muss der Bericht sagen, dass Brücken- und Radweg-Regel fehlten
    EXPECT_NE(reportText.find("ohne Straßenkarte gewertet"), std::string::npos) << reportText;
}

/**
 * Ohne Fahrzeug in der Nähe bleibt der Abschnitt leer – und sagt das auch
 */
TEST_F(RecordReplayTest, ReportsNoWarningsWhenNothingComesClose)
{
    const auto camBytes = fromHex(fixtures::realCarCamHex);
    const CamObservation cam = decodeCam(camBytes.data(), camBytes.size()).value();
    // Weit weg und nicht auf der Fahrtlinie
    const GeoPosition ego { 52.5300000, 13.4000000 };
    const double clockStart = *parseIsoUtc("2026-10-25T18:00:00Z");

    FrameFactory factory(clockStart);
    CaptureBuilder capture;
    capture.block(0.0, statusRecordBytes(0.0));
    for (int iFor1 = 0; iFor1 < 4; ++iFor1) {
        const std::string ethernet = factory.frame(clockStart + iFor1, cam.position, camBytes,
                                                   vanetza::btp::ports::CAM, vanetza::aid::CA);
        capture.block(iFor1, frameRecordBytes(ethernet, iFor1, -80));
    }
    for (int second = 0; second <= 4; ++second) {
        capture.block(second + 0.05, positionRecordBytes(second, ego, 90.0, clockStart + second));
    }

    std::istringstream stream(capture.content());
    const UsbCaptureContent content = readUsbCapture(stream);
    ReplayInput input;
    input.captureFrames = content.frames;
    input.fixes = content.fixes;
    ReportSettings settings;
    settings.sessionName = "ruhig.pfusb";
    Report report(settings);
    const ReplayResult result = replay(input, report);

    std::ostringstream text;
    report.writeText(text, result);
    EXPECT_NE(text.str().find("Warnungen (0)"), std::string::npos) << text.str();
    EXPECT_NE(text.str().find("kein Fahrzeug kam dem eigenen Weg"), std::string::npos) << text.str();
}

namespace
{

/**
 * Setzt die stationID im ItsPduHeader. Dessen erste Bytes sind byte-aligned (protocolVersion,
 * messageID, dann vier Byte stationID), lassen sich also ohne Neukodierung ersetzen.
 */
std::vector<std::uint8_t> withStationId(const std::vector<std::uint8_t>& message, std::uint32_t stationId)
{
    std::vector<std::uint8_t> patched = message;
    patched.at(2) = static_cast<std::uint8_t>(stationId >> 24);
    patched.at(3) = static_cast<std::uint8_t>(stationId >> 16);
    patched.at(4) = static_cast<std::uint8_t>(stationId >> 8);
    patched.at(5) = static_cast<std::uint8_t>(stationId);
    return patched;
}

} // namespace

/**
 * Eine RSU unter einer MAC kann mehrere Anlagen bedienen und je Station deren Position melden
 * (beobachtet an einer Siemens-RSU mit zwei Kreuzungen, 216 m auseinander). Der Bericht muss das
 * je Station ausweisen und nicht als Bewegung eines Senders.
 */
TEST_F(RecordReplayTest, SeveralStationsUnderOneMacKeepTheirOwnPosition)
{
    const auto spatBytes = fromHex(fixtures::spatemStraightGreenHex);
    const auto otherStation = withStationId(spatBytes, 2002002);
    const double clockStart = *parseIsoUtc("2026-10-26T18:55:00Z");
    // Zwei Anlagen, 300 m auseinander – wie die beiden Kreuzungen an einem Straßenzug
    const GeoPosition first { 51.2609922, 7.1473663 };
    const GeoPosition second { 51.2636874, 7.1473663 };
    const GeoPosition ego { 51.2620000, 7.1500000 };

    FrameFactory factory(clockStart);
    CaptureBuilder capture;
    capture.block(0.0, statusRecordBytes(0.0));
    for (int iFor1 = 0; iFor1 < 6; ++iFor1) {
        const bool useSecond = iFor1 % 2 == 1;
        const std::string ethernet = factory.frame(clockStart + iFor1 * 0.5, useSecond ? second : first,
                                                   useSecond ? otherStation : spatBytes,
                                                   vanetza::btp::ports::SPAT, vanetza::aid::TLM);
        capture.block(iFor1 * 0.5, frameRecordBytes(ethernet, iFor1 * 0.5, -75));
    }
    for (int second_ = 0; second_ <= 3; ++second_) {
        capture.block(second_ + 0.05, positionRecordBytes(second_, ego, 0.0, clockStart + second_, 1.0));
    }

    std::istringstream stream(capture.content());
    const UsbCaptureContent content = readUsbCapture(stream);
    ReplayInput input;
    input.captureFrames = content.frames;
    input.fixes = content.fixes;
    ReportSettings settings;
    settings.sessionName = "zwei-stationen.pfusb";
    Report report(settings);
    const ReplayResult result = replay(input, report);
    EXPECT_EQ(result.statistics.spatemCount, 6u);

    std::ostringstream text;
    report.writeText(text, result);
    const std::string reportText = text.str();
    // Beide Stationen in der Kopfzeile des Senders
    EXPECT_NE(reportText.find("Station 1001001 · Station 2002002"), std::string::npos) << reportText;
    // Je Station eine eigene Lage – und kein "bewegt", denn keine der beiden hat sich bewegt
    EXPECT_NE(reportText.find("Station 1001001: Position laut GN-Kopf"), std::string::npos) << reportText;
    EXPECT_NE(reportText.find("Station 2002002: Position laut GN-Kopf"), std::string::npos) << reportText;
    EXPECT_EQ(reportText.find("m bewegt"), std::string::npos) << reportText;
    // Die Abstände unterscheiden sich, weil die Anlagen verschieden weit weg stehen
    EXPECT_NE(reportText.find("51.260992"), std::string::npos) << reportText;
    EXPECT_NE(reportText.find("51.263687"), std::string::npos) << reportText;
}
