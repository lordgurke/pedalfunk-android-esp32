// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "report.hpp"
#include "btp_port_counter.hpp"
#include <algorithm>
#include <cmath>
#include <format>

namespace citsbike
{

namespace
{

// Takt der Auswertung in replay() – für die Dauer einer Warnung, die nur einen Takt lang stand
constexpr double replayTickSeconds = 0.2;

const TrafficLightParameters trafficLightDefaults;

double distanceBetween(const GeoPosition& a, const GeoPosition& b)
{
    return distance(LocalPoint {}, LocalProjection(a).project(b));
}

bool plausible(const GeoPosition& position)
{
    // GN-Köpfe ohne gültige Position tragen 0/0
    return std::abs(position.latitudeDeg) <= 90.0 && std::abs(position.longitudeDeg) <= 180.0
        && (position.latitudeDeg != 0.0 || position.longitudeDeg != 0.0);
}

int median(std::vector<int> values)
{
    const auto middle = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
    std::nth_element(values.begin(), middle, values.end());
    return *middle;
}

// Rangfolge: je weiter eine Kreuzung durch die Prüfungen kam, desto näher war sie an der Anzeige
int rank(ApproachCheck check)
{
    switch (check) {
        case ApproachCheck::noFix: return 0;
        case ApproachCheck::noGeometry: return 1;
        case ApproachCheck::staleSignals: return 2;
        case ApproachCheck::noHeading: return 3;
        case ApproachCheck::noApproaches: return 4;
        case ApproachCheck::heading: return 5;
        case ApproachCheck::distance: return 6;
        case ApproachCheck::lateral: return 7;
        case ApproachCheck::passed: return 8;
    }
    return 0;
}

struct CivilTime
{
    long year;
    unsigned month;
    unsigned day;
    long secondsOfDay;
    double fraction;
};

// Umkehrung von daysFromCivil (H. Hinnant, civil_from_days)
CivilTime civilTime(double seconds)
{
    const double whole = std::floor(seconds);
    long days = static_cast<long>(std::floor(whole / 86400.0));
    const long secondsOfDay = static_cast<long>(whole) - days * 86400;
    days += 719468;
    const long era = (days >= 0 ? days : days - 146096) / 146097;
    const long dayOfEra = days - era * 146097;
    const long yearOfEra = (dayOfEra - dayOfEra / 1460 + dayOfEra / 36524 - dayOfEra / 146096) / 365;
    const long dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
    const long monthIndex = (5 * dayOfYear + 2) / 153;
    const unsigned day = static_cast<unsigned>(dayOfYear - (153 * monthIndex + 2) / 5 + 1);
    const unsigned month = static_cast<unsigned>(monthIndex < 10 ? monthIndex + 3 : monthIndex - 9);
    return CivilTime { yearOfEra + era * 400 + (month <= 2 ? 1 : 0), month, day, secondsOfDay, seconds - whole };
}

std::string isoUtc(double seconds)
{
    const CivilTime time = civilTime(seconds);
    return std::format("{:04}-{:02}-{:02}T{:02}:{:02}:{:02}.{:03}Z", time.year, time.month, time.day, time.secondsOfDay / 3600,
                       time.secondsOfDay / 60 % 60, time.secondsOfDay % 60, static_cast<int>(time.fraction * 1000.0));
}

std::string duration(double seconds)
{
    const long whole = std::lround(std::max(seconds, 0.0));
    if (whole < 60) {
        return std::format("{} s", whole);
    }
    if (whole < 3600) {
        return std::format("{} min {} s", whole / 60, whole % 60);
    }
    return std::format("{} h {} min", whole / 3600, whole / 60 % 60);
}

std::string coordinates(const GeoPosition& position)
{
    return std::format("{:.6f}, {:.6f}", position.latitudeDeg, position.longitudeDeg);
}

std::string portName(std::uint16_t port)
{
    const std::string_view name = btpPortName(port);
    return name.empty() ? std::format("Port {}", port) : std::string(name);
}

std::string signals(const TrafficLightReport& light)
{
    std::string text;
    for (const SignalReport& report : light.signalReports) {
        text += std::format("{}{}:{}", text.empty() ? "" : " ", maneuverKey(report.maneuver), signalPhaseKey(report.phase));
    }
    return text;
}

std::string xmlEscaped(std::string_view text)
{
    std::string escaped;
    for (const char character : text) {
        switch (character) {
            case '&': escaped += "&amp;"; break;
            case '<': escaped += "&lt;"; break;
            case '>': escaped += "&gt;"; break;
            case '"': escaped += "&quot;"; break;
            default: escaped += character;
        }
    }
    return escaped;
}

std::string_view roleName(RoadUserRole role)
{
    switch (role) {
        case RoadUserRole::cyclist: return "Rad";
        case RoadUserRole::car: return "Auto";
        case RoadUserRole::pedestrian: return "Fußgänger";
    }
    return "Rad";
}

std::string optionalNumber(const std::optional<double>& value, int decimals)
{
    return value ? std::format("{:.{}f}", *value, decimals) : std::string();
}

} // namespace

std::string describeDiagnosis(const IntersectionDiagnosis& diagnosis)
{
    std::string text;
    switch (diagnosis.failed) {
        case ApproachCheck::passed:
            text = "alle Bedingungen erfüllt";
            break;
        case ApproachCheck::noFix:
            text = "kein GNSS-Fix";
            break;
        case ApproachCheck::noGeometry:
            text = "keine MAPEM, also keine Geometrie";
            break;
        case ApproachCheck::staleSignals:
            text = diagnosis.signalAgeSeconds
                ? std::format("SPATEM {:.1f} s alt (höchstens {:.0f} s)", *diagnosis.signalAgeSeconds, trafficLightDefaults.maxSpatAgeSeconds)
                : std::string("noch keine SPATEM");
            break;
        case ApproachCheck::noHeading:
            text = "kein Kurs (unter 0,8 m/s bisher keiner gemessen)";
            break;
        case ApproachCheck::noApproaches:
            text = "MAPEM ohne Zufahrt für diese Rolle";
            break;
        case ApproachCheck::heading:
            text = std::format("Kurs weicht {:.0f}° von der Zufahrt ab (höchstens {:.0f}°)", diagnosis.headingDifferenceDeg.value_or(0.0),
                               trafficLightDefaults.headingToleranceDeg);
            break;
        case ApproachCheck::distance:
            text = diagnosis.alongMeters.value_or(0.0) > 0.0
                ? std::format("{:.0f} m vor der Haltlinie (höchstens {:.0f} m)", *diagnosis.alongMeters, trafficLightDefaults.maxDistanceMeters)
                : std::format("{:.0f} m hinter der Haltlinie (höchstens {:.0f} m)", -diagnosis.alongMeters.value_or(0.0),
                              trafficLightDefaults.passedToleranceMeters);
            break;
        case ApproachCheck::lateral:
            text = std::format("{:.0f} m neben der Zufahrtsachse (hier höchstens {:.0f} m)", std::abs(diagnosis.acrossMeters.value_or(0.0)),
                               diagnosis.allowedAcrossMeters.value_or(0.0));
            break;
    }
    // Scheitert es schon vorher, zeigt die Lage zur besten Zufahrt, wie nah es sonst gewesen wäre
    const bool earlyFailure = rank(diagnosis.failed) < rank(ApproachCheck::heading);
    if (earlyFailure && diagnosis.alongMeters && diagnosis.acrossMeters) {
        text += std::format("; Lage zur besten Zufahrt: {:.0f} m vor der Haltlinie, {:.0f} m seitlich", *diagnosis.alongMeters,
                            std::abs(*diagnosis.acrossMeters));
        if (diagnosis.headingDifferenceDeg) {
            text += std::format(", Kurs {:.0f}° daneben", *diagnosis.headingDifferenceDeg);
        }
    }
    return text;
}

Report::Report(ReportSettings settings) :
    settings_(std::move(settings))
{
}

Report::Intersection& Report::intersection(std::uint32_t stationId, std::uint32_t intersectionId)
{
    return intersections_[IntersectionKey { stationId, intersectionId }];
}

void Report::heard(Intersection& entry, double time, const std::string& sourceMac)
{
    entry.firstHeard = std::min(entry.firstHeard.value_or(time), time);
    entry.lastHeard = std::max(entry.lastHeard.value_or(time), time);
    entry.senders.insert(sourceMac);
}

void Report::frame(double time, const std::string& sourceMac, const EgoState&)
{
    ++framesSinceRow_;
    auto [found, inserted] = senders_.try_emplace(sourceMac);
    Sender& sender = found->second;
    if (inserted) {
        sender.firstTime = time;
    }
    ++sender.frames;
    sender.firstTime = std::min(sender.firstTime, time);
    sender.lastTime = std::max(sender.lastTime, time);
}

void Report::btp(double time, const std::string& sourceMac, const BtpIndication& indication, const EgoState& ego)
{
    Sender& sender = senders_[sourceMac];
    ++sender.ports[indication.destinationPort];
    sender.gnStationType = indication.sourceStationType;
    framePosition_.reset();
    frameEgoPosition_.reset();
    frameMac_ = sourceMac;
    frameTime_ = time;
    if (!plausible(indication.sourcePosition)) {
        return;
    }
    framePosition_ = indication.sourcePosition;
    if (ego.hasFix) {
        frameEgoPosition_ = ego.position;
    }
    /*
     * Noch ist unbekannt, welche Station die Nachricht nennt – das sagt erst cam()/denm()/spat()/map().
     * Bis dahin zählt die Lage zum Schlüssel 0; nennt die Nachricht eine Station, wandert sie dorthin.
     */
    assignFrameToStation(sourceMac, 0);
}

void Report::assignFrameToStation(const std::string& sourceMac, std::uint32_t stationId)
{
    if (!framePosition_) {
        return;
    }
    Sender& sender = senders_[sourceMac];
    // Die Lage war vorläufig bei 0 gebucht: dort wieder abziehen
    if (stationId != 0) {
        if (const auto pending = sender.stations.find(0); pending != sender.stations.end()) {
            if (pending->second.frames <= 1) {
                sender.stations.erase(pending);
            } else {
                --pending->second.frames;
            }
        }
    }
    StationTrack& track = sender.stations[stationId];
    ++track.frames;
    if (!track.firstPosition) {
        track.firstPosition = *framePosition_;
        track.ownPositionFirstHeard = frameEgoPosition_;
    }
    track.lastPosition = *framePosition_;
    if (frameEgoPosition_) {
        const double distanceMeters = distanceBetween(*frameEgoPosition_, *framePosition_);
        if (!track.minDistance || distanceMeters < *track.minDistance) {
            track.minDistance = distanceMeters;
            track.minDistanceTime = frameTime_;
        }
        track.maxDistance = std::max(track.maxDistance.value_or(distanceMeters), distanceMeters);
    }
}

void Report::cam(double, const std::string& sourceMac, const CamObservation& cam)
{
    ++cams_;
    assignFrameToStation(sourceMac, cam.stationId);
}

void Report::denm(double, const std::string& sourceMac, const DenmObservation& denm)
{
    ++denms_;
    assignFrameToStation(sourceMac, denm.originatingStationId);
}

void Report::spat(double time, const std::string& sourceMac, const SpatObservation& spat)
{
    ++spatems_;
    assignFrameToStation(sourceMac, spat.stationId);
    for (const IntersectionSignalState& state : spat.intersections) {
        Intersection& entry = intersection(spat.stationId, state.intersectionId);
        ++entry.spatem;
        heard(entry, time, sourceMac);
    }
}

void Report::map(double time, const std::string& sourceMac, const MapObservation& map)
{
    ++mapems_;
    assignFrameToStation(sourceMac, map.stationId);
    for (const IntersectionGeometry& geometry : map.intersections) {
        Intersection& entry = intersection(map.stationId, geometry.intersectionId);
        ++entry.mapem;
        heard(entry, time, sourceMac);
        if (!entry.referencePoint) {
            entry.referencePoint = geometry.referencePoint;
        }
        entry.revisions.insert(geometry.revision);
        entry.layerLanes[geometry.layerId] = { geometry.ingressLanes.size(), geometry.crosswalkLanes.size() };
    }
}

void Report::tick(double time, const EgoState& ego, const std::optional<TrafficLightReport>& light,
                  const std::optional<JunctionReport>& junction, const std::vector<IntersectionDiagnosis>& diagnoses)
{
    const double step = lastTick_ ? time - *lastTick_ : 0.0;
    lastTick_ = time;
    tickSeconds_ += step;
    if (ego.hasFix) {
        fixSeconds_ += step;
    }

    if (light) {
        Intersection& entry = intersection(light->stationId, light->intersectionId);
        entry.shownSeconds += step;
        if (!entry.firstShown) {
            entry.firstShown = time;
            entry.firstShownPosition = ego.position;
        }
        entry.lastShown = time;
        entry.minShownDistance = std::min(entry.minShownDistance.value_or(light->distanceMeters), light->distanceMeters);
    }
    if (junction) {
        intersection(junction->stationId, junction->intersectionId).junctionSeconds += step;
    }

    const IntersectionDiagnosis* nearest = nullptr;
    for (const IntersectionDiagnosis& diagnosis : diagnoses) {
        Intersection& entry = intersection(diagnosis.stationId, diagnosis.intersectionId);
        if (diagnosis.referenceDistanceMeters) {
            if (!entry.closestDiagnosis || *diagnosis.referenceDistanceMeters < *entry.closestDiagnosis->referenceDistanceMeters) {
                entry.closestDiagnosis = diagnosis;
                entry.closestTime = time;
            }
            if (!nearest || *diagnosis.referenceDistanceMeters < *nearest->referenceDistanceMeters) {
                nearest = &diagnosis;
            }
        }
        const bool better = !entry.bestDiagnosis || rank(diagnosis.failed) > rank(entry.bestDiagnosis->failed)
            || (rank(diagnosis.failed) == rank(entry.bestDiagnosis->failed) && diagnosis.referenceDistanceMeters
                && (!entry.bestDiagnosis->referenceDistanceMeters
                    || *diagnosis.referenceDistanceMeters < *entry.bestDiagnosis->referenceDistanceMeters));
        if (better) {
            entry.bestDiagnosis = diagnosis;
            entry.bestDiagnosisTime = time;
            entry.bestDiagnosisEgo = ego;
        }
    }

    // Zeitleiste: eine Zeile je Sekunde
    const long second = static_cast<long>(std::floor(time));
    if (lastRowSecond_ != second) {
        lastRowSecond_ = second;
        TimelineRow row;
        row.time = time;
        row.ego = ego;
        row.frames = framesSinceRow_;
        row.light = light;
        if (nearest) {
            row.nearest = *nearest;
        }
        framesSinceRow_ = 0;
        timeline_.push_back(std::move(row));
    }
}

void Report::situation(double time, const SituationSnapshot& snapshot)
{
    std::set<std::uint32_t> warned;
    for (const ObjectReport& object : snapshot.objects) {
        if (object.level == ThreatLevel::none) {
            continue;
        }
        warned.insert(object.stationId);
        noteWarning(time, snapshot, object);
    }
    // Warnungen beenden, die in diesem Takt nicht mehr dabei sind
    for (auto iterator = openWarnings_.begin(); iterator != openWarnings_.end();) {
        if (warned.contains(iterator->first)) {
            ++iterator;
        } else {
            iterator = openWarnings_.erase(iterator);
        }
    }
}

void Report::noteWarning(double time, const SituationSnapshot& snapshot, const ObjectReport& object)
{
    const auto existing = openWarnings_.find(object.stationId);
    if (existing == openWarnings_.end()) {
        Warning warning;
        warning.stationId = object.stationId;
        warning.stationType = object.stationType;
        warning.startTime = time;
        openWarnings_[object.stationId] = warnings_.size();
        warnings_.push_back(warning);
    }
    Warning& warning = warnings_[openWarnings_[object.stationId]];
    warning.endTime = time;
    warning.yielding = warning.yielding || object.yielding;
    warning.indicator = warning.indicator || object.leftIndicator || object.rightIndicator;
    warning.brakePedal = warning.brakePedal || object.brakePedal;
    warning.onCycleTrack = warning.onCycleTrack || snapshot.egoOnCycleTrack;

    // Knappster Moment: höhere Stufe gewinnt, bei Gleichstand der kleinere vorausberechnete Abstand
    const bool higher = object.level > warning.highestLevel;
    const bool closer = object.level == warning.highestLevel
        && object.closestDistance.value_or(1e9) < warning.closestAtWorst.value_or(1e9);
    if (!higher && !closer && warning.highestLevel != ThreatLevel::none) {
        return;
    }
    warning.highestLevel = std::max(warning.highestLevel, object.level);
    warning.worstTime = time;
    warning.distanceAtWorst = object.distanceMeters.value_or(0.0);
    warning.closestAtWorst = object.closestDistance;
    warning.timeToConflictAtWorst = object.timeToConflict;
    warning.relativeBearingAtWorst = object.relativeBearingDeg;
    warning.objectSpeedAtWorst = object.speedMps;
    warning.egoSpeedAtWorst = snapshot.ego.speedMps;
    warning.egoYawRateAtWorst = snapshot.ego.yawRateDegPerSec;
    warning.egoAccelerationAtWorst = snapshot.ego.accelerationMps2;
    if (snapshot.ego.headingDeg && object.headingDeg) {
        warning.headingDifferenceAtWorst = std::abs(normalizeAngleDeg(*object.headingDeg - *snapshot.ego.headingDeg));
    }
}


void Report::addStationSamples(const std::vector<StationSample>& samples)
{
    // Ein Wert zählt nur, wenn seit dem letzten Abruf neue Rahmen kamen – sonst stünde derselbe Rahmen mehrfach drin
    std::map<std::string, std::uint64_t> lastPackets;
    for (const StationSample& sample : samples) {
        if (!sample.signalDbm) {
            continue;
        }
        if (sample.rxPackets) {
            const auto previous = lastPackets.find(sample.mac);
            const bool fresh = previous == lastPackets.end() || *sample.rxPackets != previous->second;
            lastPackets[sample.mac] = *sample.rxPackets;
            if (!fresh) {
                continue;
            }
        }
        Sender& sender = senders_[sample.mac];
        sender.signals.push_back(*sample.signalDbm);
        if (!sample.chainSignalsDbm.empty()) {
            sender.chainSignals.push_back(sample.chainSignalsDbm);
        }
    }
}

std::string Report::clock(double time) const
{
    const CivilTime civil = civilTime(time + settings_.utcOffsetSeconds);
    return std::format("{:02}:{:02}:{:02}", civil.secondsOfDay / 3600, civil.secondsOfDay / 60 % 60, civil.secondsOfDay % 60);
}

std::string Report::dateTime(double time) const
{
    const CivilTime civil = civilTime(time + settings_.utcOffsetSeconds);
    return std::format("{:04}-{:02}-{:02} {}", civil.year, civil.month, civil.day, clock(time));
}

void Report::writeText(std::ostream& output, const ReplayResult& result) const
{
    output << "Mitschnitt " << settings_.sessionName << "\n\n";
    if (result.startTime && result.endTime) {
        output << std::format("Zeitraum:  {} – {} ({}), Uhrzeiten mit UTC{:+03}:{:02}\n", dateTime(*result.startTime), clock(*result.endTime),
                              duration(*result.endTime - *result.startTime), settings_.utcOffsetSeconds / 3600,
                              std::abs(settings_.utcOffsetSeconds) / 60 % 60);
    }
    if (settings_.capture) {
        const UsbCaptureContent& capture = *settings_.capture;
        output << (capture.hasWallClock
                       ? "Uhr:       aus den Positionen des Mitschnitts (Median)\n"
                       : "Uhr:       keine – alle Zeiten sind Sekunden ab Mitschnittbeginn\n");
    } else if (settings_.clockOffsetSeconds) {
        // Kein "-0.0" bei einer Uhr, die stimmt
        const double shown = std::abs(*settings_.clockOffsetSeconds) < 0.05 ? 0.0 : *settings_.clockOffsetSeconds;
        output << std::format("Uhr:       Systemzeit um {:+.1f} s korrigiert (Median aus {} GNSS-Positionen)\n", shown, settings_.gnssFixCount);
    } else {
        output << "Uhr:       nicht korrigiert – keine GNSS-Zeit im Mitschnitt\n";
    }
    output << std::format("GNSS:      Fix während {} von {}\n", duration(fixSeconds_), duration(tickSeconds_));
    output << std::format("Rolle:     {} (Ampelauswahl wie im Betrieb mit dieser Rolle)\n", roleName(settings_.role));
    output << (settings_.capture
                   ? "Position:  aus dem Mitschnitt selbst (Datensätze 0x11 des Geräts, das mitgeschnitten hat).\n"
                   : "Position:  aus der GNSS-Spur des Pi. Im Betrieb kann sie vom Smartphone gekommen sein (positioning = auto).\n");
    if (settings_.capture) {
        const UsbCaptureContent& capture = *settings_.capture;
        output << std::format("Quelle:    USB-Mitschnitt des ESP32 – {} Blöcke, {} Positionen, {} Rahmen verwertet\n",
                              capture.blocks, capture.positions, capture.frames.size());
        if (capture.lastStatus) {
            const UsbStatusRecord& status = *capture.lastStatus;
            output << std::format("ESP:       Firmware {}.{}.{}, {} MHz, Funk {}, {} Rahmen empfangen\n", status.firmwareMajor,
                                  status.firmwareMinor, status.firmwarePatch, status.channelMhz,
                                  status.radioReady ? "bereit" : "nicht bereit", status.receivedFrames);
            if (const auto& diagnostics = status.diagnostics) {
                output << std::format("           gesehen {} · gestört {} · nicht Broadcast {} · falsche Länge {} · 11p erneuert {}\n",
                                      diagnostics->framesSeen, diagnostics->rxErrors, diagnostics->notBroadcast,
                                      diagnostics->badLength, diagnostics->phyReapplied);
            }
            if (status.queueFull != 0 || status.usbFull != 0) {
                output << std::format("           verworfen: Warteschlange {} · USB {}\n", status.queueFull, status.usbFull);
            }
        }
        if (capture.fcsErrors != 0 || capture.rejectedFrames != 0 || capture.stream.crcErrors != 0
            || capture.stream.cobsErrors != 0) {
            output << std::format("Verworfen: FCS {} · kein ITS-G5 {} · CRC {} · COBS {}\n", capture.fcsErrors,
                                  capture.rejectedFrames, capture.stream.crcErrors, capture.stream.cobsErrors);
        }
    }
    if (settings_.role == RoadUserRole::pedestrian) {
        output << "Hinweis:   Die Gründe unten gelten für Zufahrten; Furten (Fußgänger) werden nicht diagnostiziert.\n";
    }

    const ReceiverStatistics& statistics = result.statistics;
    output << std::format("\nEmpfang\n  Rahmen {} · CAM {} · DENM {} · SPATEM {} · MAPEM {} · nicht dekodierbar {} · vom Router verworfen {}\n",
                          statistics.receivedFrames, cams_, denms_, spatems_, mapems_, statistics.undecodableCount,
                          statistics.routerDrops);

    output << std::format("\nWarnungen ({})\n", warnings_.size());
    if (warnings_.empty()) {
        output << "  keine – kein Fahrzeug kam dem eigenen Weg vorausberechnet nahe genug\n";
    }
    for (const Warning& warning : warnings_) {
        const double duration = warning.endTime - warning.startTime + replayTickSeconds;
        output << std::format("  {} · {} · Station {} ({})\n", clock(warning.startTime),
                              threatLevelKey(warning.highestLevel), warning.stationId,
                              stationTypeKey(warning.stationType));
        output << std::format("    {} bis {} ({:.1f} s), am knappsten {}\n", clock(warning.startTime),
                              clock(warning.endTime), duration, clock(warning.worstTime));
        output << std::format("    dort: Abstand {:.0f} m, vorausberechnet {} m", warning.distanceAtWorst,
                              warning.closestAtWorst ? std::format("{:.1f}", *warning.closestAtWorst) : "-");
        if (warning.timeToConflictAtWorst) {
            output << std::format(", Konflikt in {:.1f} s", *warning.timeToConflictAtWorst);
        }
        output << "\n";
        output << std::format("    Tempo: eigenes {} m/s, fremdes {} m/s",
                              warning.egoSpeedAtWorst ? std::format("{:.1f}", *warning.egoSpeedAtWorst) : "-",
                              warning.objectSpeedAtWorst ? std::format("{:.1f}", *warning.objectSpeedAtWorst) : "-");
        if (warning.headingDifferenceAtWorst) {
            output << std::format(", Kurse {:.0f}° auseinander", *warning.headingDifferenceAtWorst);
        }
        if (warning.relativeBearingAtWorst) {
            output << std::format(", Peilung {:+.0f}°", *warning.relativeBearingAtWorst);
        }
        if (warning.egoYawRateAtWorst) {
            output << std::format(", eigene Drehrate {:+.1f}°/s", *warning.egoYawRateAtWorst);
        }
        if (warning.egoAccelerationAtWorst) {
            output << std::format(", eigene Beschleunigung {:+.1f} m/s²", *warning.egoAccelerationAtWorst);
        }
        output << "\n";
        std::vector<std::string> notes;
        if (warning.yielding) {
            notes.emplace_back("bremst für einen (Hinweis statt Alarm)");
        }
        if (warning.indicator) {
            notes.emplace_back("Blinker gesetzt");
        }
        if (warning.brakePedal) {
            notes.emplace_back("Bremse getreten");
        }
        if (warning.onCycleTrack) {
            notes.emplace_back("eigene Lage laut Karte: Radweg neben der Fahrbahn");
        }
        if (!notes.empty()) {
            output << "    ";
            for (std::size_t iFor1 = 0; iFor1 < notes.size(); ++iFor1) {
                output << (iFor1 ? " · " : "") << notes[iFor1];
            }
            output << "\n";
        }
    }
    if (!settings_.mapUsed) {
        output << "  Hinweis: ohne Straßenkarte gewertet – Brücken, Kreisverkehre und die Radweg-Regel\n"
                  "           fehlen, die Warnungen können von denen der Fahrt abweichen.\n";
    }

    output << std::format("\nSender ({})\n", senders_.size());
    for (const auto& [mac, sender] : senders_) {
        output << "  " << mac;
        if (sender.gnStationType) {
            output << " · GN-Typ " << stationTypeKey(toStationType(*sender.gnStationType));
        }
        for (const auto& [stationId, track] : sender.stations) {
            if (stationId != 0) {
                output << " · Station " << stationId;
            }
        }
        output << "\n";
        if (sender.frames > 0) {
            output << std::format("    gehört {}–{} ({}), {} Rahmen", clock(sender.firstTime), clock(sender.lastTime),
                                  duration(sender.lastTime - sender.firstTime), sender.frames);
            std::string separator = ": ";
            for (const auto& [port, count] : sender.ports) {
                output << separator << portName(port) << " " << count;
                separator = ", ";
            }
            output << "\n";
        } else {
            output << "    nur in stations.txt, kein Rahmen im pcap\n";
        }
        /*
         * Lage und Abstand je Station: Eine RSU unter einer MAC kann mehrere Anlagen bedienen und je
         * Station deren Position melden. Über die MAC gemittelt sähe das wie eine Bewegung aus.
         */
        const bool severalStations = sender.stations.size() > 1;
        for (const auto& [stationId, track] : sender.stations) {
            const std::string prefix = severalStations
                ? std::format("    Station {}: ", stationId == 0 ? std::string("ohne") : std::to_string(stationId))
                : std::string("    ");
            if (track.firstPosition) {
                output << prefix << "Position laut GN-Kopf " << coordinates(*track.firstPosition);
                if (track.lastPosition && distanceBetween(*track.firstPosition, *track.lastPosition) >= 5.0) {
                    output << std::format(" bis {} ({:.0f} m bewegt)", coordinates(*track.lastPosition),
                                          distanceBetween(*track.firstPosition, *track.lastPosition));
                }
                output << "\n";
            }
            if (track.minDistance && track.maxDistance) {
                output << (severalStations ? std::string("      ") : prefix)
                       << std::format("Abstand zu dir {:.0f}–{:.0f} m, am nächsten um {}\n", *track.minDistance,
                                      *track.maxDistance, clock(track.minDistanceTime));
            }
        }
        if (!sender.signals.empty()) {
            const auto [minimum, maximum] = std::minmax_element(sender.signals.begin(), sender.signals.end());
            output << std::format("    Signal {} … {} dBm, Median {} dBm aus {} Messung{}", *minimum, *maximum, median(sender.signals),
                                  sender.signals.size(), sender.signals.size() == 1 ? "" : "en");
            const std::size_t chains = sender.chainSignals.empty() ? 0 : sender.chainSignals.front().size();
            if (chains > 1) {
                output << "; je Antenne (Median):";
                for (std::size_t chain = 0; chain < chains; ++chain) {
                    std::vector<int> values;
                    for (const auto& sample : sender.chainSignals) {
                        if (chain < sample.size()) {
                            values.push_back(sample[chain]);
                        }
                    }
                    output << (chain ? ", " : " ") << median(values);
                }
                output << " dBm";
            }
            output << "\n";
        }
    }

    output << std::format("\nKreuzungen ({})\n", intersections_.size());
    for (const auto& [key, entry] : intersections_) {
        output << std::format("  Station {} · Kreuzung {}\n", key.first, key.second);
        if (entry.referencePoint) {
            std::size_t ingress = 0;
            std::size_t crosswalk = 0;
            for (const auto& [layer, lanes] : entry.layerLanes) {
                ingress += lanes.first;
                crosswalk += lanes.second;
            }
            output << std::format("    Referenzpunkt {} · {} Zufahrts-, {} Furt-Fahrstreifen", coordinates(*entry.referencePoint), ingress,
                                  crosswalk);
            if (entry.layerLanes.size() > 1) {
                output << std::format(" in {} MAPEM-Teilen", entry.layerLanes.size());
            }
            output << "\n";
        }
        if (entry.firstHeard && entry.lastHeard) {
            output << std::format("    gehört {}–{} ({}): MAPEM {}, SPATEM {}\n", clock(*entry.firstHeard), clock(*entry.lastHeard),
                                  duration(*entry.lastHeard - *entry.firstHeard), entry.mapem, entry.spatem);
        }
        if (entry.firstShown && entry.lastShown) {
            output << std::format("    Anzeige: {:.1f} s zwischen {} und {}, bis {:.0f} m an die Haltlinie\n", entry.shownSeconds,
                                  clock(*entry.firstShown), clock(*entry.lastShown), entry.minShownDistance.value_or(0.0));
        } else {
            output << "    Anzeige: nie\n";
        }
        if (entry.junctionSeconds > 0.0) {
            output << std::format("    Kreuzungssicht: {:.1f} s\n", entry.junctionSeconds);
        }
        if (entry.closestDiagnosis) {
            output << std::format("    am nächsten am Referenzpunkt: {}, {:.0f} m – {}\n", clock(entry.closestTime),
                                  *entry.closestDiagnosis->referenceDistanceMeters, describeDiagnosis(*entry.closestDiagnosis));
        }
        if (!entry.firstShown && entry.bestDiagnosis) {
            output << std::format("    am nächsten an der Anzeige: {}", clock(entry.bestDiagnosisTime));
            if (entry.bestDiagnosis->referenceDistanceMeters) {
                output << std::format(", {:.0f} m vom Referenzpunkt", *entry.bestDiagnosis->referenceDistanceMeters);
            }
            output << std::format(", Tempo {:.1f} m/s – {}\n", entry.bestDiagnosisEgo.speedMps, describeDiagnosis(*entry.bestDiagnosis));
        }
    }
}

void Report::writeGpx(std::ostream& output, const std::vector<GnssFix>& fixes) const
{
    const double clockOffset = settings_.clockOffsetSeconds.value_or(0.0);
    output << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
              "<gpx version=\"1.1\" creator=\"its-record-report\" xmlns=\"http://www.topografix.com/GPX/1/1\">\n";
    const auto waypoint = [&output](const GeoPosition& position, std::optional<double> time, std::string_view name,
                                    std::string_view description) {
        output << std::format("  <wpt lat=\"{:.7f}\" lon=\"{:.7f}\">", position.latitudeDeg, position.longitudeDeg);
        if (time) {
            output << "<time>" << isoUtc(*time) << "</time>";
        }
        output << "<name>" << xmlEscaped(name) << "</name><desc>" << xmlEscaped(description) << "</desc></wpt>\n";
    };
    for (const auto& [key, entry] : intersections_) {
        if (entry.referencePoint) {
            waypoint(*entry.referencePoint, entry.firstHeard, std::format("Kreuzung {}/{}", key.first, key.second),
                     std::format("MAPEM {}, SPATEM {}, angezeigt {:.0f} s", entry.mapem, entry.spatem, entry.shownSeconds));
        }
        if (entry.firstShownPosition && entry.firstShown) {
            waypoint(*entry.firstShownPosition, entry.firstShown, std::format("Ampel {}/{} angezeigt", key.first, key.second),
                     std::format("bis {:.0f} m an die Haltlinie", entry.minShownDistance.value_or(0.0)));
        }
    }
    for (const auto& [mac, sender] : senders_) {
        const std::string type = sender.gnStationType ? std::string(stationTypeKey(toStationType(*sender.gnStationType))) : "?";
        // Je Station ein Wegpunkt: Eine RSU kann mehrere Anlagen an verschiedenen Orten bedienen
        for (const auto& [stationId, track] : sender.stations) {
            const std::string label = stationId == 0 ? std::format("Sender {}", mac)
                                                     : std::format("Sender {} Station {}", mac, stationId);
            if (track.firstPosition) {
                waypoint(*track.firstPosition, sender.firstTime, label,
                         std::format("{}, {} Rahmen", type, track.frames));
            }
            if (track.ownPositionFirstHeard) {
                waypoint(*track.ownPositionFirstHeard, sender.firstTime, std::format("{} zuerst gehört", label),
                         track.minDistance ? std::format("am nächsten {:.0f} m", *track.minDistance) : std::string());
            }
        }
    }
    output << "  <trk><name>" << xmlEscaped(settings_.sessionName) << "</name><trkseg>\n";
    for (const GnssFix& fix : fixes) {
        if (fix.hasFix()) {
            output << std::format("    <trkpt lat=\"{:.7f}\" lon=\"{:.7f}\"><time>{}</time></trkpt>\n", fix.position.latitudeDeg,
                                  fix.position.longitudeDeg, isoUtc(ReplayEgo::fixTime(fix, clockOffset)));
        }
    }
    output << "  </trkseg></trk>\n</gpx>\n";
}

void Report::writeTimeline(std::ostream& output) const
{
    output << "time_utc,local,lat,lon,fix,speed_mps,heading_deg,frames,light_station,light_intersection,light_distance_m,light_signals,"
              "nearest_station,nearest_intersection,nearest_reference_m,nearest_spat_age_s,nearest_check,nearest_heading_diff_deg,"
              "nearest_along_m,nearest_across_m\n";
    for (const TimelineRow& row : timeline_) {
        output << std::format("{},{},", isoUtc(row.time), clock(row.time));
        if (row.ego.hasFix) {
            output << std::format("{:.7f},{:.7f},1,{:.1f},{},", row.ego.position.latitudeDeg, row.ego.position.longitudeDeg, row.ego.speedMps,
                                  optionalNumber(row.ego.headingDeg, 0));
        } else {
            output << ",,0,,,";
        }
        output << row.frames << ",";
        if (row.light) {
            output << std::format("{},{},{:.0f},{},", row.light->stationId, row.light->intersectionId, row.light->distanceMeters,
                                  signals(*row.light));
        } else {
            output << ",,,,";
        }
        if (row.nearest) {
            const IntersectionDiagnosis& nearest = *row.nearest;
            output << std::format("{},{},{},{},{},{},{},{}", nearest.stationId, nearest.intersectionId,
                                  optionalNumber(nearest.referenceDistanceMeters, 0), optionalNumber(nearest.signalAgeSeconds, 1),
                                  approachCheckKey(nearest.failed), optionalNumber(nearest.headingDifferenceDeg, 0),
                                  optionalNumber(nearest.alongMeters, 0), optionalNumber(nearest.acrossMeters, 0));
        } else {
            output << ",,,,,,,";
        }
        output << "\n";
    }
}

} // namespace citsbike
