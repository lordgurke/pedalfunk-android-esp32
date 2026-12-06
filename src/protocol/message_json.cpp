// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "message_json.hpp"
#include <algorithm>
#include <cctype>
#include <boost/json.hpp>
#include <cmath>
#include <format>
#include <optional>

namespace citsbike
{

namespace
{

// Auf feste Nachkommastellen runden, damit das JSON kompakt bleibt
boost::json::value rounded(double value, int decimals)
{
    const double factor = std::pow(10.0, decimals);
    return std::round(value * factor) / factor;
}

boost::json::value optionalValue(const std::optional<double>& value, int decimals)
{
    return value ? rounded(*value, decimals) : boost::json::value(nullptr);
}

boost::json::value optionalValue(const std::optional<int>& value)
{
    return value ? boost::json::value(*value) : boost::json::value(nullptr);
}

// Punktfolge als [[ost, nord], …] in Metern; leer wird zu null, damit die Anzeige einen Fall weniger hat
boost::json::value toJson(const std::vector<LocalPoint>& points)
{
    if (points.empty()) {
        return nullptr;
    }
    boost::json::array result;
    result.reserve(points.size());
    for (const LocalPoint& point : points) {
        result.emplace_back(boost::json::array { rounded(point.east, 1), rounded(point.north, 1) });
    }
    return result;
}

boost::json::object toJson(const ObjectReport& object)
{
    return boost::json::object {
        { "id", object.stationId },
        { "type", stationTypeKey(object.stationType) },
        { "lat", rounded(object.position.latitudeDeg, 7) },
        { "lon", rounded(object.position.longitudeDeg, 7) },
        { "heading", optionalValue(object.headingDeg, 1) },
        { "speed", optionalValue(object.speedMps, 2) },
        { "age", rounded(object.ageSeconds, 2) },
        { "distance", optionalValue(object.distanceMeters, 1) },
        { "bearing", optionalValue(object.bearingDeg, 1) },
        { "relativeBearing", optionalValue(object.relativeBearingDeg, 1) },
        { "level", threatLevelKey(object.level) },
        { "timeToConflict", optionalValue(object.timeToConflict, 1) },
        { "closestDistance", optionalValue(object.closestDistance, 1) },
        { "lightBar", object.lightBarActive },
        { "siren", object.sirenActive },
        { "acceleration", optionalValue(object.accelerationMps2, 1) },
        { "brake", object.brakePedal },
        { "gas", object.gasPedal },
        { "reversing", object.reversing },
        { "indicatorLeft", object.leftIndicator },
        { "indicatorRight", object.rightIndicator },
        { "yielding", object.yielding },
        { "length", optionalValue(object.lengthMeters, 1) },
        { "width", optionalValue(object.widthMeters, 1) },
        { "wideOncoming", object.wideOncoming },
        { "path", toJson(object.predictedPath) },
    };
}

boost::json::value toJson(const std::optional<TrafficLightReport>& trafficLight)
{
    if (!trafficLight) {
        return nullptr;
    }
    boost::json::array signalReports;
    for (const SignalReport& signalReport : trafficLight->signalReports) {
        boost::json::object signalObject {
            { "maneuver", maneuverKey(signalReport.maneuver) },
            { "state", signalPhaseKey(signalReport.phase) },
        };
        // Restzeit nur, wenn die Anlage sie sendet
        if (signalReport.remaining) {
            signalObject["remaining"] = rounded(signalReport.remaining->seconds, 1);
            signalObject["minimum"] = signalReport.remaining->isMinimum;
        }
        // Fußgänger haben auf diesem Weg Grün (nur gesetzt, wenn es zutrifft)
        if (signalReport.pedestriansCrossing) {
            signalObject["pedestrians"] = true;
        }
        signalReports.push_back(std::move(signalObject));
    }
    return boost::json::object {
        { "stationId", trafficLight->stationId },
        // approach: Zufahrt mit Signalen je Fahrtrichtung; crosswalk: Fußgängerfurt, Entfernung bis zum Bordstein
        { "kind", trafficLight->crosswalk ? "crosswalk" : "approach" },
        { "distance", rounded(trafficLight->distanceMeters, 0) },
        { "signals", std::move(signalReports) },
    };
}

/**
 * Kreuzungssicht vollständig, mit Geometrie: Über den lokalen WebSocket spielt die Größe keine Rolle
 */
boost::json::value toJson(const std::optional<JunctionReport>& junction)
{
    if (!junction) {
        return nullptr;
    }
    boost::json::array elements;
    for (const JunctionElement& element : junction->elements) {
        boost::json::array points;
        for (const LocalPoint& point : element.points) {
            // Meter nach Osten und Norden ab dem Referenzpunkt
            points.push_back(boost::json::array { rounded(point.east, 1), rounded(point.north, 1) });
        }
        boost::json::array signalStates;
        for (const JunctionSignal& signalState : element.signalStates) {
            signalStates.push_back(boost::json::object {
                { "maneuver", maneuverKey(signalState.maneuver) },
                { "state", signalPhaseKey(signalState.phase) },
            });
        }
        elements.push_back(boost::json::object {
            { "kind", junctionElementKindKey(element.kind) },
            { "points", std::move(points) },
            { "signals", std::move(signalStates) },
            { "own", element.own },
        });
    }
    return boost::json::object {
        { "stationId", junction->stationId },
        { "version", junction->geometryVersion },
        { "lat", rounded(junction->referencePoint.latitudeDeg, 7) },
        { "lon", rounded(junction->referencePoint.longitudeDeg, 7) },
        { "elements", std::move(elements) },
    };
}

boost::json::object statisticsToJson(const ReceiverStatistics& statistics)
{
    return boost::json::object {
        { "frames", statistics.receivedFrames },
        { "cam", statistics.camCount },
        { "denm", statistics.denmCount },
        { "spatem", statistics.spatemCount },
        { "mapem", statistics.mapemCount },
        { "undecodable", statistics.undecodableCount },
        { "routerDrops", statistics.routerDrops },
        { "suppressedTx", statistics.suppressedTransmissions },
        { "egoRejected", statistics.egoRejected },
    };
}

boost::json::object toJson(const EventReport& event)
{
    const std::string_view causeKey = event.causeCode ? causeCodeKey(*event.causeCode) : std::string_view {};
    return boost::json::object {
        { "originatingStationId", event.originatingStationId },
        { "sequenceNumber", event.sequenceNumber },
        { "stationType", stationTypeKey(event.stationType) },
        { "causeCode", optionalValue(event.causeCode) },
        { "subCauseCode", optionalValue(event.subCauseCode) },
        { "cause", causeKey.empty() ? boost::json::value(nullptr) : boost::json::value(causeKey) },
        { "lat", rounded(event.position.latitudeDeg, 7) },
        { "lon", rounded(event.position.longitudeDeg, 7) },
        { "age", rounded(event.ageSeconds, 1) },
        { "distance", optionalValue(event.distanceMeters, 0) },
        { "bearing", optionalValue(event.bearingDeg, 1) },
        { "relativeBearing", optionalValue(event.relativeBearingDeg, 1) },
    };
}

} // namespace

std::string situationToJson(const SituationSnapshot& snapshot, const ReceiverStatistics& statistics)
{
    boost::json::array objects;
    for (const auto& object : snapshot.objects) {
        objects.push_back(toJson(object));
    }

    boost::json::array events;
    for (const auto& event : snapshot.events) {
        events.push_back(toJson(event));
    }

    const EgoState& ego = snapshot.ego;
    boost::json::object message {
        { "type", "situation" },
        { "level", threatLevelKey(snapshot.highestLevel) },
        { "ego", boost::json::object {
            { "fix", ego.hasFix },
            { "moving", snapshot.egoMoving },
            { "lat", ego.hasFix ? rounded(ego.position.latitudeDeg, 7) : boost::json::value(nullptr) },
            { "lon", ego.hasFix ? rounded(ego.position.longitudeDeg, 7) : boost::json::value(nullptr) },
            { "speed", rounded(ego.speedMps, 2) },
            { "heading", optionalValue(ego.headingDeg, 1) },
            { "cycleTrack", snapshot.egoOnCycleTrack },
            // Eigene Drehrate (positiv = nach links), falls die Positionsquelle eine liefert: für den Kurven-Pfeil
            { "yawRate", optionalValue(ego.yawRateDegPerSec, 1) },
        } },
        { "objects", std::move(objects) },
        { "events", std::move(events) },
        { "trafficLight", toJson(snapshot.trafficLight) },
        { "junction", toJson(snapshot.junction) },
        { "stats", statisticsToJson(statistics) },
    };

    return boost::json::serialize(message);
}

std::string eventToJson(const SituationEvent& event)
{
    const std::string_view causeKey = event.causeCode ? causeCodeKey(*event.causeCode) : std::string_view {};
    boost::json::object message {
        { "type", "event" },
        { "kind", situationEventKey(event.kind) },
        { "level", threatLevelKey(event.level) },
        { "stationId", event.stationId },
        { "stationType", stationTypeKey(event.stationType) },
        { "distance", optionalValue(event.distanceMeters, 0) },
        { "timeToConflict", optionalValue(event.timeToConflict, 1) },
        { "sector", optionalValue(event.sector) },
        { "relativeSector", event.relativeSector },
        { "clock", optionalValue(event.clock) },
    };
    if (event.yielding) {
        message["yielding"] = true;
    }
    if (event.junction) {
        message["junction"] = *event.junction == 2 ? "crossing" : "merge";
    }
    if (event.kind == SituationEventKind::signalChange) {
        message["to"] = event.signalToGreen ? "green" : "red";
        message["seconds"] = optionalValue(event.signalSeconds, 1);
        // Leer = gilt für alle Fahrtrichtungen der Zufahrt
        boost::json::array maneuvers;
        for (const Maneuver maneuver : { Maneuver::left, Maneuver::straight, Maneuver::right }) {
            if ((event.signalManeuvers & maneuverBit(maneuver)) != 0) {
                maneuvers.push_back(boost::json::value(maneuverKey(maneuver)));
            }
        }
        message["maneuvers"] = std::move(maneuvers);
    }
    if (event.kind == SituationEventKind::wideOncoming) {
        message["width"] = optionalValue(event.widthMeters, 1);
    }
    if (event.kind == SituationEventKind::crossing) {
        boost::json::array who;
        if (event.crossingPedestrians) {
            who.push_back("pedestrians");
        }
        message["who"] = std::move(who);
        // Leer = auf allen Fahrtrichtungen der Zufahrt
        boost::json::array maneuvers;
        for (const Maneuver maneuver : { Maneuver::left, Maneuver::straight, Maneuver::right }) {
            if ((event.signalManeuvers & maneuverBit(maneuver)) != 0) {
                maneuvers.push_back(boost::json::value(maneuverKey(maneuver)));
            }
        }
        message["maneuvers"] = std::move(maneuvers);
    }
    if (event.kind == SituationEventKind::hazardStart || event.kind == SituationEventKind::hazardEnd) {
        message["sequenceNumber"] = event.sequenceNumber;
        message["causeCode"] = optionalValue(event.causeCode);
        message["cause"] = causeKey.empty() ? boost::json::value(nullptr) : boost::json::value(causeKey);
    }
    return boost::json::serialize(message);
}

namespace
{

boost::json::object statusObject(const char* type, const ReceiverStatus& status)
{
    boost::json::object statistics = statisticsToJson(status.statistics);
    // Nur im Status, nicht in jedem Lagebild: Pakete je BTP-Zielport, auch auf nicht ausgewerteten Ports
    boost::json::object ports;
    for (const auto& [port, count] : status.statistics.btpPorts) {
        ports[std::to_string(port)] = count;
    }
    statistics["ports"] = std::move(ports);
    statistics["otherPorts"] = status.statistics.btpOtherPorts;
    boost::json::object message {
        { "type", type },
        { "version", protocolVersion },
        { "egoSource", egoSourceKey(status.egoSource) },
        { "egoFix", status.egoFix },
        { "radioUp", status.radioUp },
        { "role", roadUserRoleKey(status.role) },
        { "simulation", status.simulation },
        { "maps", boost::json::value_from(status.loadedMaps) },
        { "stats", std::move(statistics) },
    };
    if (const auto& firmware = status.espFirmware) {
        boost::json::object esp {
            { "version", std::format("{}.{}.{}", firmware->major, firmware->minor, firmware->patch) },
            { "protocol", firmware->protocolVersion },
        };
        if (firmware->minimumAppVersionCode) {
            esp["minimumAppVersionCode"] = *firmware->minimumAppVersionCode;
        }
        message["espFirmware"] = std::move(esp);
    }
    return message;
}

std::optional<double> numberField(const boost::json::object& object, std::string_view key)
{
    const boost::json::value* value = object.if_contains(key);
    if (!value || value->is_null()) {
        return std::nullopt;
    }
    if (value->is_double()) {
        return value->get_double();
    }
    if (value->is_int64()) {
        return static_cast<double>(value->get_int64());
    }
    if (value->is_uint64()) {
        return static_cast<double>(value->get_uint64());
    }
    // Falscher Typ -> NaN, wird von der Validierung abgelehnt
    return std::nan("");
}

// Client-Nachrichten sind klein; alles darüber ist Müll oder Angriff
constexpr std::size_t maximumClientMessageSize = 1024;

} // namespace

std::string statusToJson(const ReceiverStatus& status)
{
    return boost::json::serialize(statusObject("status", status));
}

std::string helloToJson(const ReceiverStatus& status)
{
    boost::json::object message = statusObject("hello", status);
    message["capabilities"] = boost::json::array { "situation", "event", "status", "ego", "subscribe", "traffic-light", "ego-yaw", "config", "ego-simulated", "junction" };
    return boost::json::serialize(message);
}

std::string pairingToJson(const PairingState& state)
{
    return boost::json::serialize(boost::json::object {
        { "type", "pairing" },
        { "bonded", state.bondedDevices },
        { "connected", state.connectedDevices },
        { "openSeconds", state.openSeconds },
    });
}

ClientMessage parseClientMessage(std::string_view text)
{
    if (text.size() > maximumClientMessageSize) {
        return ClientMessageError { "too-large" };
    }

    boost::system::error_code errorCode;
    const boost::json::value parsed = boost::json::parse(text, errorCode);
    if (errorCode || !parsed.is_object()) {
        return ClientMessageError { "malformed" };
    }
    const boost::json::object& object = parsed.get_object();
    const boost::json::value* type = object.if_contains("type");
    if (!type || !type->is_string()) {
        return ClientMessageError { "missing-type" };
    }

    if (type->get_string() == "subscribe") {
        const boost::json::value* live = object.if_contains("live");
        if (!live || !live->is_bool()) {
            return ClientMessageError { "subscribe-live" };
        }
        return SubscribeRequest { live->get_bool() };
    }

    if (type->get_string() == "config") {
        const boost::json::value* role = object.if_contains("role");
        const auto parsedRole = role && role->is_string() ? roadUserRoleFromKey(role->get_string()) : std::nullopt;
        if (!parsedRole) {
            return ClientMessageError { "config-role" };
        }
        ClientConfig config { *parsedRole };
        if (const boost::json::value* junction = object.if_contains("junction"); junction && junction->is_bool()) {
            config.junctionView = junction->get_bool();
        }
        return config;
    }

    if (type->get_string() == "pairing") {
        const boost::json::value* action = object.if_contains("action");
        if (action && action->is_string() && action->get_string() == "open") {
            return PairingRequest { PairingRequest::Action::open };
        }
        if (action && action->is_string() && action->get_string() == "forget") {
            return PairingRequest { PairingRequest::Action::forget };
        }
        return ClientMessageError { "pairing-action" };
    }

    if (type->get_string() == "simulation") {
        const boost::json::value* action = object.if_contains("action");
        if (action && action->is_string() && action->get_string() == "stop") {
            return SimulationRequest { SimulationRequest::Action::stop, {} };
        }
        const boost::json::value* id = object.if_contains("id");
        if (action && action->is_string() && action->get_string() == "start" && id && id->is_string()) {
            const std::string_view text = id->get_string();
            const bool valid = !text.empty() && text.size() <= 40
                && std::all_of(text.begin(), text.end(), [](unsigned char character) {
                       return std::isalnum(character) || character == '-' || character == '_';
                   });
            if (valid) {
                return SimulationRequest { SimulationRequest::Action::start, std::string(text) };
            }
        }
        return ClientMessageError { "simulation-request" };
    }

    if (type->get_string() == "ego") {
        const auto latitude = numberField(object, "lat");
        const auto longitude = numberField(object, "lon");
        const auto ageMs = numberField(object, "ageMs");
        if (!latitude || !longitude || !ageMs) {
            return ClientMessageError { "ego-fields" };
        }
        EgoReport report;
        report.position = GeoPosition { *latitude, *longitude };
        report.speedMps = numberField(object, "speed");
        report.headingDeg = numberField(object, "heading");
        report.accuracyMeters = numberField(object, "accuracy");
        report.ageSeconds = *ageMs / 1000.0;
        report.yawRateDegPerSec = numberField(object, "yawRate");
        const boost::json::value* trusted = object.if_contains("headingTrusted");
        report.headingTrusted = trusted && trusted->is_bool() && trusted->get_bool();
        const boost::json::value* simulated = object.if_contains("simulated");
        report.simulated = simulated && simulated->is_bool() && simulated->get_bool();
        return report;
    }

    return ClientMessageError { "unknown-type" };
}

} // namespace citsbike
