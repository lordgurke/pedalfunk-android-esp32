// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "replay.hpp"
#include "injected_link.hpp"
#include "junction_advisor.hpp"
#include "pcap_reader.hpp"
#include "receiver_wiring.hpp"
#include "road_map_set.hpp"
#include <vanetza/common/manual_runtime.hpp>
#include <vanetza/common/position_provider.hpp>
#include <vanetza/units/angle.hpp>
#include <boost/date_time/posix_time/posix_time.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>

namespace citsbike
{

namespace
{

// Takt der Ampel-Auswertung (its-rx wertet ähnlich oft aus)
constexpr double tickSeconds = 0.2;
// Wie GpsdEgoSource in its-rx
constexpr double fixTimeoutSeconds = 2.0;
constexpr double minimumSpeedForCourseMps = 0.8;

vanetza::Clock::time_point toClock(double utcSeconds)
{
    const auto wholeSeconds = static_cast<std::time_t>(std::floor(utcSeconds));
    const auto microseconds = static_cast<long>(std::llround((utcSeconds - static_cast<double>(wholeSeconds)) * 1e6));
    return vanetza::Clock::at(boost::posix_time::from_time_t(wholeSeconds) + boost::posix_time::microseconds(microseconds));
}

std::string macText(const std::uint8_t* bytes)
{
    std::ostringstream text;
    text << std::hex << std::setfill('0');
    for (int index = 0; index < 6; ++index) {
        text << (index ? ":" : "") << std::setw(2) << static_cast<int>(bytes[index]);
    }
    return text.str();
}

/**
 * Treibt Vanetzas Runtime mit der Zeit der Rahmen statt mit der Systemuhr
 */
class ReplayClock : public RuntimeDriver
{
public:
    explicit ReplayClock(double startTime) : runtime_(toClock(startTime)), now_(startTime) {}

    vanetza::Runtime& runtime() override { return runtime_; }
    void schedule() override { runtime_.trigger(toClock(now_)); }

    void advanceTo(double time)
    {
        now_ = std::max(now_, time);
        schedule();
    }

private:
    vanetza::ManualRuntime runtime_;
    double now_;
};

class ReplayPositionProvider : public vanetza::PositionProvider
{
public:
    explicit ReplayPositionProvider(const vanetza::Runtime& runtime) : runtime_(runtime) {}

    const vanetza::PositionFix& position_fix() override { return fix_; }

    void update(const EgoState& ego)
    {
        using namespace vanetza::units;
        fix_.timestamp = runtime_.now();
        const double infinity = std::numeric_limits<double>::infinity();
        fix_.latitude = ego.hasFix ? ego.position.latitudeDeg * degree : GeoAngle::from_value(infinity);
        fix_.longitude = ego.hasFix ? ego.position.longitudeDeg * degree : GeoAngle::from_value(infinity);
    }

private:
    const vanetza::Runtime& runtime_;
    vanetza::PositionFix fix_;
};

std::optional<double> firstFrameTime(const std::filesystem::path& file)
{
    std::ifstream input(file, std::ios::binary);
    if (!input) {
        return std::nullopt;
    }
    try {
        PcapReader reader(input);
        if (const auto frame = reader.next()) {
            return frame->timeSeconds;
        }
    } catch (const PcapError&) {
    }
    return std::nullopt;
}

} // namespace

std::vector<std::filesystem::path> sortedPcapFiles(const std::filesystem::path& sessionDirectory)
{
    std::vector<std::pair<double, std::filesystem::path>> files;
    for (const auto& entry : std::filesystem::directory_iterator(sessionDirectory)) {
        const std::string name = entry.path().filename().string();
        if (!entry.is_regular_file() || !name.starts_with("rx.pcap")) {
            continue;
        }
        // Leere Dateien (noch nichts empfangen) zählen nicht
        if (const auto first = firstFrameTime(entry.path())) {
            files.emplace_back(*first, entry.path());
        }
    }
    std::sort(files.begin(), files.end());
    std::vector<std::filesystem::path> sorted;
    for (auto& [time, path] : files) {
        sorted.push_back(std::move(path));
    }
    return sorted;
}

ReplayEgo::ReplayEgo(const std::vector<GnssFix>& fixes, double clockOffsetSeconds,
                     const std::vector<EgoMotionSample>& motionSamples) :
    fixes_(fixes),
    clockOffsetSeconds_(clockOffsetSeconds),
    motionSamples_(motionSamples)
{
}

double ReplayEgo::fixTime(const GnssFix& fix, double clockOffsetSeconds)
{
    return fix.gnssTimeSeconds.value_or(fix.systemTimeSeconds + clockOffsetSeconds);
}

EgoState ReplayEgo::at(double time, TimePoint timePoint)
{
    while (next_ < fixes_.size() && fixTime(fixes_[next_], clockOffsetSeconds_) <= time) {
        const GnssFix& fix = fixes_[next_];
        if (fix.hasFix()) {
            current_ = next_;
            /*
             * Kurs nur bei ausreichender Geschwindigkeit übernehmen, sonst den letzten gültigen halten.
             * Wie in der Engine: Ein als verlässlich gemeldeter Kurs (Sensorfusion) gilt auch im Stand.
             */
            if (fix.trackDeg && (fix.headingTrusted || fix.speedMps.value_or(0.0) >= minimumSpeedForCourseMps)) {
                heldHeadingDeg_ = fix.trackDeg;
            }
        }
        ++next_;
    }
    // Wie in der Engine: Die Werte der letzten Meldung gelten, bis die nächste kommt
    while (nextMotionSample_ < motionSamples_.size() && motionSamples_[nextMotionSample_].timeSeconds <= time) {
        yawRateDegPerSec_ = motionSamples_[nextMotionSample_].yawRateDegPerSec;
        accelerationMps2_ = motionSamples_[nextMotionSample_].accelerationMps2;
        ++nextMotionSample_;
    }

    EgoState ego;
    ego.source = EgoSourceKind::gpsd;
    if (!current_) {
        return ego;
    }
    const GnssFix& fix = fixes_[*current_];
    const double age = time - fixTime(fix, clockOffsetSeconds_);
    ego.hasFix = age <= fixTimeoutSeconds;
    ego.position = fix.position;
    ego.speedMps = fix.speedMps.value_or(0.0);
    ego.headingDeg = heldHeadingDeg_;
    ego.yawRateDegPerSec = yawRateDegPerSec_;
    ego.accelerationMps2 = accelerationMps2_;
    ego.fixTime = timePoint - std::chrono::duration_cast<SteadyClock::duration>(std::chrono::duration<double>(age));
    return ego;
}

ReplayResult replay(const ReplayInput& input, ReplayObserver& observer)
{
    ReplayResult result;

    // Zeitraum: erster Rahmen bzw. erster Fix bis letzter
    for (const auto& file : input.pcapFiles) {
        if (const auto first = firstFrameTime(file)) {
            result.startTime = std::min(result.startTime.value_or(*first + input.clockOffsetSeconds), *first + input.clockOffsetSeconds);
            break;
        }
    }
    if (!input.captureFrames.empty()) {
        const double first = input.captureFrames.front().timeSeconds;
        result.startTime = std::min(result.startTime.value_or(first), first);
    }
    if (!input.fixes.empty()) {
        const double firstFix = ReplayEgo::fixTime(input.fixes.front(), input.clockOffsetSeconds);
        const double lastFix = ReplayEgo::fixTime(input.fixes.back(), input.clockOffsetSeconds);
        result.startTime = std::min(result.startTime.value_or(firstFix), firstFix);
        result.endTime = lastFix;
    }
    if (!result.startTime) {
        return result;
    }
    const double startTime = *result.startTime;
    const auto toTimePoint = [startTime](double time) {
        return TimePoint {} + std::chrono::duration_cast<SteadyClock::duration>(std::chrono::duration<double>(time - startTime));
    };

    ReplayClock clock(startTime);
    InjectedLink link;
    link.setUp(true);
    ReplayPositionProvider positioning(clock.runtime());
    ItsReceiver receiver(clock, link, positioning, false);
    TrafficLightTracker trafficLights;
    trafficLights.setRole(input.role);
    SituationTracker situationTracker(TrackerParameters {}, CollisionParameters {});
    ReplayEgo egoTrack(input.fixes, input.clockOffsetSeconds, input.motionSamples);

    /*
     * Karte wie im Betrieb: Ohne sie fehlen Brückenprüfung, Kreisverkehr-Vorhersage und die Radweg-Regel,
     * dann können die Warnungen von denen der Fahrt abweichen.
     */
    std::unique_ptr<RoadMapSet> roadMaps;
    std::unique_ptr<JunctionAdvisor> junctionAdvisor;
    if (!input.mapFile.empty() || !input.mapDirectory.empty()) {
        roadMaps = std::make_unique<RoadMapSet>(input.mapFile, input.mapDirectory);
        roadMaps->rescan();
        junctionAdvisor = std::make_unique<JunctionAdvisor>(*roadMaps);
        useRoadMap(situationTracker, trafficLights, *junctionAdvisor, input.role);
    }

    // Rahmen, der gerade durch den Empfangsweg läuft – die Handler kommen synchron
    double frameTime = startTime;
    std::string frameMac;
    EgoState ego;

    receiver.onBtp([&](const BtpIndication& indication) { observer.btp(frameTime, frameMac, indication, ego); });
    receiver.onCam([&](const CamObservation& cam, double latencySeconds) {
        situationTracker.updateCam(cam, toTimePoint(frameTime), latencySeconds);
        observer.cam(frameTime, frameMac, cam);
    });
    receiver.onDenm([&](const DenmObservation& denm) {
        situationTracker.updateDenm(denm, toTimePoint(frameTime));
        observer.denm(frameTime, frameMac, denm);
    });
    receiver.onSpat([&](const SpatObservation& spat) {
        trafficLights.updateSpat(spat, toTimePoint(frameTime));
        observer.spat(frameTime, frameMac, spat);
    });
    receiver.onMap([&](const MapObservation& map) {
        trafficLights.updateMap(map, toTimePoint(frameTime));
        observer.map(frameTime, frameMac, map);
    });

    double nextTick = startTime;
    const auto runTicksUntil = [&](double time) {
        for (; nextTick <= time; nextTick += tickSeconds) {
            const TimePoint now = toTimePoint(nextTick);
            ego = egoTrack.at(nextTick, now);
            positioning.update(ego);
            clock.advanceTo(nextTick);
            const auto light = trafficLights.evaluate(ego, now);
            const auto junction = trafficLights.evaluateJunction(ego, now, light);
            observer.tick(nextTick, ego, light, junction, trafficLights.diagnose(ego, now));
            // Fahrzeuge und Ereignisse wie im Betrieb bewerten
            SituationSnapshot snapshot = situationTracker.evaluate(ego, now);
            snapshot.trafficLight = light;
            snapshot.junction = junction;
            observer.situation(nextTick, snapshot);
        }
    };

    double lastTime = startTime;
    const auto feedFrame = [&](double time, const std::string& mac, const std::vector<std::uint8_t>& ethernet) {
        // Ringpuffer: jede Datei ist in sich zeitlich geordnet, die Dateien nach ihrem ersten Rahmen sortiert
        runTicksUntil(time);
        frameTime = time;
        lastTime = std::max(lastTime, time);
        ego = egoTrack.at(time, toTimePoint(time));
        positioning.update(ego);
        clock.advanceTo(time);
        frameMac = mac;
        observer.frame(time, frameMac, ego);
        link.inject(ethernet);
    };

    for (const auto& file : input.pcapFiles) {
        std::ifstream stream(file, std::ios::binary);
        PcapReader reader(stream);
        if (reader.linkType() != PcapReader::linkTypeEthernet) {
            throw PcapError(file.string() + ": Link-Typ " + std::to_string(reader.linkType()) + " statt Ethernet");
        }
        while (const auto frame = reader.next()) {
            const std::string mac = frame->data.size() >= 12 ? macText(frame->data.data() + 6) : std::string();
            feedFrame(frame->timeSeconds + input.clockOffsetSeconds, mac, frame->data);
        }
    }
    // Rahmen aus einem USB-Mitschnitt: schon in Ethernet umgewandelt und zeitlich sortiert
    for (const CaptureFrame& frame : input.captureFrames) {
        feedFrame(frame.timeSeconds, frame.sourceMac, frame.ethernet);
    }
    result.endTime = std::max(result.endTime.value_or(lastTime), lastTime);
    runTicksUntil(*result.endTime);
    result.statistics = receiver.statistics();
    return result;
}

} // namespace citsbike
