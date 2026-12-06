// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "timeline.hpp"
#include <boost/json.hpp>
#include <cmath>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace citsbike
{

namespace
{

constexpr std::size_t maximumFileBytes = 32u * 1024u * 1024u;
constexpr std::size_t maximumEgoSamples = 500'000;
constexpr std::size_t maximumVehicles = 32;
constexpr std::size_t maximumVehicleSamples = 100'000;
constexpr double maximumSpeedMps = 90.0;
constexpr double maximumDurationSeconds = 86'400.0;
constexpr std::size_t maximumTrafficLights = 16;
constexpr std::size_t maximumPhases = 8;

[[noreturn]] void fail(const std::string& reason)
{
    throw std::runtime_error("Zeitleiste: " + reason);
}

double number(const boost::json::value& value, double minimum, double maximum, const char* what)
{
    if (!value.is_number()) {
        fail(std::string(what) + " ist keine Zahl");
    }
    const double result = value.to_number<double>();
    if (!std::isfinite(result) || result < minimum || result > maximum) {
        fail(std::string(what) + " außerhalb des gültigen Bereichs");
    }
    return result;
}

const boost::json::value& field(const boost::json::object& object, const char* key)
{
    const boost::json::value* value = object.if_contains(key);
    if (!value) {
        fail(std::string("Feld ") + key + " fehlt");
    }
    return *value;
}

const boost::json::array& row(const boost::json::value& value, std::size_t columns, const char* what)
{
    if (!value.is_array() || value.get_array().size() != columns) {
        fail(std::string(what) + ": Zeile mit falscher Spaltenzahl");
    }
    return value.get_array();
}

GeoPosition position(const boost::json::array& columns)
{
    return GeoPosition { number(columns[0], -90.0, 90.0, "Breite"), number(columns[1], -180.0, 180.0, "Länge") };
}

template<typename Sample>
const Sample* sampleAt(const std::vector<Sample>& samples, double seconds, double interval, bool holdLast)
{
    if (samples.empty() || seconds < 0.0) {
        return nullptr;
    }
    const double index = std::floor(seconds / interval);
    if (index >= static_cast<double>(samples.size())) {
        return holdLast ? &samples.back() : nullptr;
    }
    return &samples[static_cast<std::size_t>(index)];
}

} // namespace

const TimelineVehicleSample* TimelineVehicle::at(double seconds) const
{
    return sampleAt(samples, seconds - startSeconds, intervalSeconds, false);
}

TimelineTrafficLight::State TimelineTrafficLight::at(double seconds) const
{
    double total = 0.0;
    for (const TimelinePhase& phase : cycle) {
        total += phase.seconds;
    }
    if (cycle.empty() || total <= 0.0) {
        return {};
    }
    double position = std::fmod(seconds + offsetSeconds, total);
    if (position < 0.0) {
        position += total;
    }
    for (const TimelinePhase& phase : cycle) {
        if (position < phase.seconds) {
            return State { phase.signal, phase.seconds - position };
        }
        position -= phase.seconds;
    }
    return State { cycle.front().signal, cycle.front().seconds };
}

const TimelineEgoSample* Timeline::egoAt(double seconds) const
{
    return sampleAt(ego, seconds, egoIntervalSeconds, true);
}

Timeline parseTimeline(std::string_view json)
{
    boost::system::error_code errorCode;
    const boost::json::value parsed = boost::json::parse(json, errorCode);
    if (errorCode || !parsed.is_object()) {
        fail("kein gültiges JSON");
    }
    const boost::json::object& root = parsed.get_object();
    if (number(field(root, "version"), 1.0, 1.0, "version") != 1.0) {
        fail("unbekannte Version");
    }

    Timeline timeline;
    const boost::json::value& name = field(root, "name");
    if (!name.is_string() || name.get_string().size() > 120) {
        fail("name ist kein kurzer Text");
    }
    timeline.name = std::string(name.get_string());
    timeline.durationSeconds = number(field(root, "duration"), 0.0, maximumDurationSeconds, "duration");

    const boost::json::value& ego = field(root, "ego");
    if (!ego.is_object()) {
        fail("ego ist kein Objekt");
    }
    timeline.egoIntervalSeconds = number(field(ego.get_object(), "interval"), 0.05, 5.0, "ego.interval");
    const boost::json::value& egoSamples = field(ego.get_object(), "samples");
    if (!egoSamples.is_array() || egoSamples.get_array().empty() || egoSamples.get_array().size() > maximumEgoSamples) {
        fail("ego.samples fehlt oder ist zu groß");
    }
    timeline.ego.reserve(egoSamples.get_array().size());
    for (const boost::json::value& entry : egoSamples.get_array()) {
        const boost::json::array& columns = row(entry, 5, "ego.samples");
        TimelineEgoSample sample;
        sample.position = position(columns);
        sample.speedMps = number(columns[2], 0.0, maximumSpeedMps, "Tempo");
        sample.headingDeg = number(columns[3], 0.0, 360.0, "Kurs");
        sample.yawRateDegPerSec = number(columns[4], -720.0, 720.0, "Drehrate");
        timeline.ego.push_back(sample);
    }

    const boost::json::value& vehicles = field(root, "vehicles");
    if (!vehicles.is_array() || vehicles.get_array().size() > maximumVehicles) {
        fail("vehicles fehlt oder hat zu viele Einträge");
    }
    for (const boost::json::value& entry : vehicles.get_array()) {
        if (!entry.is_object()) {
            fail("Fahrzeug ist kein Objekt");
        }
        const boost::json::object& object = entry.get_object();
        TimelineVehicle vehicle;
        vehicle.stationId = static_cast<std::uint32_t>(number(field(object, "stationId"), 1.0, 4294967295.0, "stationId"));
        vehicle.stationType = static_cast<long>(number(field(object, "stationType"), 0.0, 255.0, "stationType"));
        const boost::json::value& emergency = field(object, "emergency");
        if (!emergency.is_bool()) {
            fail("emergency ist kein Wahrheitswert");
        }
        vehicle.emergency = emergency.get_bool();
        vehicle.lengthMeters = number(field(object, "length"), 0.5, 40.0, "length");
        vehicle.widthMeters = number(field(object, "width"), 0.3, 6.0, "width");
        vehicle.startSeconds = number(field(object, "start"), 0.0, maximumDurationSeconds, "start");
        vehicle.intervalSeconds = number(field(object, "interval"), 0.05, 5.0, "interval");
        const boost::json::value& samples = field(object, "samples");
        if (!samples.is_array() || samples.get_array().empty() || samples.get_array().size() > maximumVehicleSamples) {
            fail("Fahrzeug ohne Samples oder mit zu vielen");
        }
        vehicle.samples.reserve(samples.get_array().size());
        for (const boost::json::value& sampleEntry : samples.get_array()) {
            // Ältere Zeitleisten haben keine Blinker-Spalte
            if (!sampleEntry.is_array() || (sampleEntry.get_array().size() != 8 && sampleEntry.get_array().size() != 9)) {
                fail("Fahrzeug-Samples: Zeile mit falscher Spaltenzahl");
            }
            const boost::json::array& columns = sampleEntry.get_array();
            TimelineVehicleSample sample;
            sample.position = position(columns);
            sample.headingDeg = number(columns[2], 0.0, 360.0, "Kurs");
            sample.speedMps = number(columns[3], 0.0, maximumSpeedMps, "Tempo");
            sample.accelerationMps2 = number(columns[4], -16.0, 16.0, "Beschleunigung");
            sample.yawRateDegPerSec = number(columns[5], -327.0, 327.0, "Drehrate");
            sample.brakePedal = number(columns[6], 0.0, 1.0, "Bremse") != 0.0;
            sample.gasPedal = number(columns[7], 0.0, 1.0, "Gas") != 0.0;
            if (columns.size() == 9) {
                // 0 aus, 1 links, 2 rechts
                const double indicator = number(columns[8], 0.0, 2.0, "Blinker");
                sample.leftIndicator = indicator == 1.0;
                sample.rightIndicator = indicator == 2.0;
            }
            vehicle.samples.push_back(sample);
        }
        timeline.vehicles.push_back(std::move(vehicle));
    }

    // Ältere Zeitleisten haben keine Ampeln
    if (const boost::json::value* lights = root.if_contains("trafficLights")) {
        if (!lights->is_array() || lights->get_array().size() > maximumTrafficLights) {
            fail("trafficLights ist keine Liste oder hat zu viele Einträge");
        }
        for (const boost::json::value& entry : lights->get_array()) {
            if (!entry.is_object()) {
                fail("Ampel ist kein Objekt");
            }
            const boost::json::object& object = entry.get_object();
            TimelineTrafficLight light;
            light.stationId = static_cast<std::uint32_t>(number(field(object, "stationId"), 1.0, 4294967295.0, "stationId"));
            light.intersectionId = static_cast<std::uint16_t>(number(field(object, "intersectionId"), 1.0, 65535.0, "intersectionId"));
            light.stopLine = position(row(field(object, "position"), 2, "Ampel-Position"));
            light.approachHeadingDeg = number(field(object, "heading"), 0.0, 360.0, "heading");
            light.offsetSeconds = number(field(object, "offset"), 0.0, maximumDurationSeconds, "offset");

            const boost::json::value& maneuvers = field(object, "maneuvers");
            if (!maneuvers.is_array() || maneuvers.get_array().empty()) {
                fail("Ampel ohne Fahrtrichtungen");
            }
            light.maneuvers = 0;
            for (const boost::json::value& maneuver : maneuvers.get_array()) {
                if (maneuver == boost::json::value("straight")) {
                    light.maneuvers |= timelineManeuverStraight;
                } else if (maneuver == boost::json::value("left")) {
                    light.maneuvers |= timelineManeuverLeft;
                } else if (maneuver == boost::json::value("right")) {
                    light.maneuvers |= timelineManeuverRight;
                } else {
                    fail("unbekannte Fahrtrichtung");
                }
            }

            const boost::json::value& countdown = field(object, "countdown");
            if (countdown == boost::json::value("none")) {
                light.countdown = TimelineCountdown::none;
            } else if (countdown == boost::json::value("minimum")) {
                light.countdown = TimelineCountdown::minimum;
            } else if (countdown == boost::json::value("exact")) {
                light.countdown = TimelineCountdown::exact;
            } else {
                fail("unbekannte Restzeit-Art");
            }

            const boost::json::value& cycle = field(object, "cycle");
            if (!cycle.is_array() || cycle.get_array().empty() || cycle.get_array().size() > maximumPhases) {
                fail("Ampel ohne Umlauf oder mit zu vielen Phasen");
            }
            for (const boost::json::value& phaseEntry : cycle.get_array()) {
                const boost::json::array& columns = row(phaseEntry, 2, "Ampel-Umlauf");
                TimelinePhase phase;
                if (columns[0] == boost::json::value("green")) {
                    phase.signal = TimelineSignal::green;
                } else if (columns[0] == boost::json::value("amber")) {
                    phase.signal = TimelineSignal::amber;
                } else if (columns[0] == boost::json::value("red")) {
                    phase.signal = TimelineSignal::red;
                } else if (columns[0] == boost::json::value("red-amber")) {
                    phase.signal = TimelineSignal::redAmber;
                } else {
                    fail("unbekannter Signalzustand");
                }
                phase.seconds = number(columns[1], 0.5, 600.0, "Phasendauer");
                light.cycle.push_back(phase);
            }
            timeline.trafficLights.push_back(std::move(light));
        }
    }
    return timeline;
}

Timeline loadTimeline(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        fail("Datei nicht lesbar: " + path.string());
    }
    std::string content(maximumFileBytes + 1, '\0');
    file.read(content.data(), static_cast<std::streamsize>(content.size()));
    content.resize(static_cast<std::size_t>(file.gcount()));
    if (content.size() > maximumFileBytes) {
        fail("Datei ist zu groß");
    }
    return parseTimeline(content);
}

} // namespace citsbike
