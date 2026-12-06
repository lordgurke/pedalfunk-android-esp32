// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "replay.hpp"
#include "station_log.hpp"
#include <cstdint>
#include <map>
#include <optional>
#include <ostream>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace citsbike
{

struct ReportSettings
{
    std::string sessionName;
    // Für die Uhrzeiten im Bericht (UTC + Versatz)
    int utcOffsetSeconds = 0;
    RoadUserRole role = RoadUserRole::cyclist;
    std::optional<double> clockOffsetSeconds;
    std::size_t gnssFixCount = 0;
    // Gesetzt, wenn die Quelle ein USB-Mitschnitt des ESP32 war – dann nennt der Bericht seine Zähler
    std::optional<UsbCaptureContent> capture;
    // Wurde mit Straßenkarte gewertet? Ohne sie fehlen Brücken-, Kreisverkehr- und Radweg-Regel.
    bool mapUsed = false;
};

/**
 * Sammelt, was die Wiedergabe sieht, und schreibt Bericht (Text), Spur mit Wegpunkten (GPX) und Zeitleiste (CSV)
 */
class Report : public ReplayObserver
{
public:
    explicit Report(ReportSettings settings);

    void frame(double time, const std::string& sourceMac, const EgoState& ego) override;
    void btp(double time, const std::string& sourceMac, const BtpIndication& indication, const EgoState& ego) override;
    void cam(double time, const std::string& sourceMac, const CamObservation& cam) override;
    void denm(double time, const std::string& sourceMac, const DenmObservation& denm) override;
    void spat(double time, const std::string& sourceMac, const SpatObservation& spat) override;
    void map(double time, const std::string& sourceMac, const MapObservation& map) override;
    void tick(double time, const EgoState& ego, const std::optional<TrafficLightReport>& light,
              const std::optional<JunctionReport>& junction, const std::vector<IntersectionDiagnosis>& diagnoses) override;
    void situation(double time, const SituationSnapshot& snapshot) override;

    /**
     * Signalstärken aus stations.txt dazunehmen (Systemzeit, wird mit dem Uhrversatz korrigiert)
     */
    void addStationSamples(const std::vector<StationSample>& samples);

    void writeText(std::ostream& output, const ReplayResult& result) const;
    void writeGpx(std::ostream& output, const std::vector<GnssFix>& fixes) const;
    void writeTimeline(std::ostream& output) const;

private:
    /**
     * Eine zusammenhängende Warnung vor einem Fahrzeug, mit dem knappsten Moment darin
     */
    struct Warning
    {
        std::uint32_t stationId = 0;
        StationType stationType = StationType::unknown;
        double startTime = 0.0;
        double endTime = 0.0;
        ThreatLevel highestLevel = ThreatLevel::none;
        // Lage im knappsten Moment (höchste Stufe, bei Gleichstand der kleinste vorausberechnete Abstand)
        double worstTime = 0.0;
        double distanceAtWorst = 0.0;
        std::optional<double> closestAtWorst;
        std::optional<double> timeToConflictAtWorst;
        std::optional<double> relativeBearingAtWorst;
        std::optional<double> objectSpeedAtWorst;
        std::optional<double> egoSpeedAtWorst;
        std::optional<double> egoYawRateAtWorst;
        std::optional<double> egoAccelerationAtWorst;
        std::optional<double> headingDifferenceAtWorst;
        bool yielding = false;
        bool indicator = false;
        bool brakePedal = false;
        bool onCycleTrack = false;
    };

    void noteWarning(double time, const SituationSnapshot& snapshot, const ObjectReport& object);

    /**
     * Ordnet die Lage des gerade gelesenen Rahmens der Station zu, die seine Nachricht nennt.
     * Ohne Aufruf bleibt sie bei Schlüssel 0 (Beacon ohne Station).
     */
    void assignFrameToStation(const std::string& sourceMac, std::uint32_t stationId);

    /*
     * Lage einer Station. Eine RSU kann unter einer MAC mehrere Stationen bedienen und je Station die
     * Position der jeweiligen Anlage melden – dann sind es verschiedene Orte, keine Bewegung.
     */
    struct StationTrack
    {
        std::optional<GeoPosition> firstPosition;
        std::optional<GeoPosition> lastPosition;
        std::optional<GeoPosition> ownPositionFirstHeard;
        std::optional<double> minDistance;
        std::optional<double> maxDistance;
        double minDistanceTime = 0.0;
        std::uint64_t frames = 0;
    };

    struct Sender
    {
        std::uint64_t frames = 0;
        double firstTime = 0.0;
        double lastTime = 0.0;
        std::map<std::uint16_t, std::uint64_t> ports;
        std::optional<int> gnStationType;
        // Je Station; Schlüssel 0 = Rahmen ohne Station (GN-Beacons)
        std::map<std::uint32_t, StationTrack> stations;
        std::vector<int> signals;
        std::vector<std::vector<int>> chainSignals;
    };

    struct Intersection
    {
        std::optional<GeoPosition> referencePoint;
        std::set<int> revisions;
        // Fahrstreifen je MAPEM-Teil (layerID): Zufahrten und Furten
        std::map<int, std::pair<std::size_t, std::size_t>> layerLanes;
        std::uint64_t mapem = 0;
        std::uint64_t spatem = 0;
        std::optional<double> firstHeard;
        std::optional<double> lastHeard;
        std::set<std::string> senders;
        double shownSeconds = 0.0;
        std::optional<double> firstShown;
        std::optional<double> lastShown;
        std::optional<double> minShownDistance;
        std::optional<GeoPosition> firstShownPosition;
        double junctionSeconds = 0.0;
        std::optional<IntersectionDiagnosis> bestDiagnosis;
        double bestDiagnosisTime = 0.0;
        EgoState bestDiagnosisEgo;
        std::optional<IntersectionDiagnosis> closestDiagnosis;
        double closestTime = 0.0;
    };

    struct TimelineRow
    {
        double time = 0.0;
        EgoState ego;
        std::uint64_t frames = 0;
        std::optional<TrafficLightReport> light;
        std::optional<IntersectionDiagnosis> nearest;
    };

    using IntersectionKey = std::pair<std::uint32_t, std::uint32_t>;

    Intersection& intersection(std::uint32_t stationId, std::uint32_t intersectionId);
    void heard(Intersection& entry, double time, const std::string& sourceMac);
    std::string clock(double time) const;
    std::string dateTime(double time) const;

    ReportSettings settings_;
    std::vector<Warning> warnings_;
    // Lage des Rahmens, der gerade durch die Handler läuft (btp() sieht sie vor der Nachricht)
    std::optional<GeoPosition> framePosition_;
    std::optional<GeoPosition> frameEgoPosition_;
    double frameTime_ = 0.0;
    std::string frameMac_;
    // Läuft gerade eine Warnung vor dieser Station? Index in warnings_
    std::map<std::uint32_t, std::size_t> openWarnings_;
    std::map<std::string, Sender> senders_;
    std::map<IntersectionKey, Intersection> intersections_;
    std::uint64_t cams_ = 0;
    std::uint64_t denms_ = 0;
    std::uint64_t spatems_ = 0;
    std::uint64_t mapems_ = 0;
    std::uint64_t framesSinceRow_ = 0;
    std::optional<long> lastRowSecond_;
    std::vector<TimelineRow> timeline_;
    double fixSeconds_ = 0.0;
    double tickSeconds_ = 0.0;
    std::optional<double> lastTick_;
};

std::string describeDiagnosis(const IntersectionDiagnosis& diagnosis);

} // namespace citsbike
