// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "gnss_track.hpp"
#include "its_receiver.hpp"
#include "usb_capture.hpp"
#include "situation_tracker.hpp"
#include "traffic_light_tracker.hpp"
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace citsbike
{

/**
 * Was die Wiedergabe sieht – die Auswertung (Report) sammelt es ein. Zeiten sind korrigierte UTC-Sekunden.
 */
class ReplayObserver
{
public:
    virtual ~ReplayObserver() = default;

    virtual void frame(double time, const std::string& sourceMac, const EgoState& ego) = 0;
    virtual void btp(double time, const std::string& sourceMac, const BtpIndication& indication, const EgoState& ego) = 0;
    virtual void cam(double time, const std::string& sourceMac, const CamObservation& cam) = 0;
    virtual void denm(double time, const std::string& sourceMac, const DenmObservation& denm) = 0;
    virtual void spat(double time, const std::string& sourceMac, const SpatObservation& spat) = 0;
    virtual void map(double time, const std::string& sourceMac, const MapObservation& map) = 0;

    /**
     * Auswertung des Ampel-Trackers wie im Betrieb, im festen Takt
     */
    virtual void tick(double time, const EgoState& ego, const std::optional<TrafficLightReport>& light,
                      const std::optional<JunctionReport>& junction, const std::vector<IntersectionDiagnosis>& diagnoses) = 0;

    /**
     * Lagebild des SituationTrackers im selben Takt: Warnstufe je Fahrzeug, Ereignisse, Radweg-Lage.
     * Nur mit Karte ist es dasselbe wie im Betrieb (Brücken, Kreisverkehr, Radweg hängen daran).
     */
    virtual void situation(double time, const SituationSnapshot& snapshot) = 0;
};

struct ReplayInput
{
    // pcap-Dateien des Ringpuffers, zeitlich sortiert
    std::vector<std::filesystem::path> pcapFiles;
    /*
     * Rahmen aus einem USB-Mitschnitt des ESP32 statt aus pcap (docs/esp32.md). Ihre Zeiten sind schon
     * umgerechnet, clockOffsetSeconds gilt für sie nicht. Beides zugleich ist nicht vorgesehen.
     */
    std::vector<CaptureFrame> captureFrames;
    std::vector<GnssFix> fixes;
    // Drehrate und Längsbeschleunigung aus einem USB-Mitschnitt, zeitlich sortiert; pcap-Sitzungen haben keine
    std::vector<EgoMotionSample> motionSamples;
    // Wird auf die Systemzeit (pcap) addiert, um auf GNSS-Zeit zu kommen
    double clockOffsetSeconds = 0.0;
    RoadUserRole role = RoadUserRole::cyclist;
    /*
     * Straßenkarte für die Bewertung. Ohne sie laufen Brückenprüfung, Kreisverkehr-Vorhersage und die
     * Radweg-Regel nicht mit – die Warnungen können dann von denen im Betrieb abweichen.
     */
    std::filesystem::path mapFile;
    std::filesystem::path mapDirectory;
};

struct ReplayResult
{
    ReceiverStatistics statistics;
    std::optional<double> startTime;
    std::optional<double> endTime;
};

/**
 * pcap-Dateien eines Mitschnitts nach dem Zeitstempel des ersten Rahmens sortieren (Ringpuffer rx.pcap0 … rx.pcapN)
 */
std::vector<std::filesystem::path> sortedPcapFiles(const std::filesystem::path& sessionDirectory);

/**
 * Spielt den Mitschnitt durch denselben Empfangsweg wie its-rx (GN-Router, BTP, Dekoder) und den Ampel-Tracker
 */
ReplayResult replay(const ReplayInput& input, ReplayObserver& observer);

/**
 * Ego-Zustand aus der GNSS-Spur – mit denselben Regeln wie GpsdEgoSource in its-rx
 */
class ReplayEgo
{
public:
    /**
     * @param motionSamples zeitlich sortiert, Zeiten wie die der Fixes; gilt jeweils bis zum nächsten
     */
    ReplayEgo(const std::vector<GnssFix>& fixes, double clockOffsetSeconds,
              const std::vector<EgoMotionSample>& motionSamples = {});

    /**
     * @param time muss monoton steigen
     */
    EgoState at(double time, TimePoint timePoint);

    static double fixTime(const GnssFix& fix, double clockOffsetSeconds);

private:
    const std::vector<GnssFix>& fixes_;
    double clockOffsetSeconds_;
    std::size_t next_ = 0;
    std::optional<std::size_t> current_;
    std::optional<double> heldHeadingDeg_;
    std::vector<EgoMotionSample> motionSamples_;
    std::size_t nextMotionSample_ = 0;
    std::optional<double> yawRateDegPerSec_;
    std::optional<double> accelerationMps2_;
};

} // namespace citsbike
