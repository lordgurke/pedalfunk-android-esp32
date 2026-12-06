// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "message_cbor.hpp"
#include <cmath>
#include <functional>
#include <utility>
#include <vector>

namespace citsbike
{

namespace
{

/**
 * Sammelt Map-Einträge, damit die (definite) Länge beim Schreiben bekannt ist
 */
class MapBuilder
{
public:
    MapBuilder& add(std::int64_t key, const std::function<void(cbor::Writer&)>& writeValue)
    {
        cbor::Writer value;
        writeValue(value);
        entries_.emplace_back(key, value.release());
        return *this;
    }

    MapBuilder& integer(std::int64_t key, std::int64_t value)
    {
        return add(key, [value](cbor::Writer& writer) { writer.signedInteger(value); });
    }

    MapBuilder& boolean(std::int64_t key, bool value)
    {
        return add(key, [value](cbor::Writer& writer) { writer.boolean(value); });
    }

    // Skalierter Integer, weggelassen wenn nicht vorhanden
    MapBuilder& scaled(std::int64_t key, const std::optional<double>& value, double factor)
    {
        if (value && std::isfinite(*value)) {
            integer(key, std::llround(*value * factor));
        }
        return *this;
    }

    MapBuilder& optionalInteger(std::int64_t key, const std::optional<int>& value)
    {
        if (value) {
            integer(key, *value);
        }
        return *this;
    }

    void writeTo(cbor::Writer& writer) const
    {
        writer.beginMap(entries_.size());
        for (const auto& [key, bytes] : entries_) {
            writer.signedInteger(key);
            writer.appendEncoded(bytes);
        }
    }

    cbor::Bytes build() const
    {
        cbor::Writer writer;
        writeTo(writer);
        return writer.release();
    }

private:
    std::vector<std::pair<std::int64_t, cbor::Bytes>> entries_;
};

constexpr double tenths = 10.0;

constexpr std::int64_t objectFlagBrake = 1 << 0;
constexpr std::int64_t objectFlagGas = 1 << 1;
constexpr std::int64_t objectFlagReversing = 1 << 2;
constexpr std::int64_t objectFlagIndicatorLeft = 1 << 3;
constexpr std::int64_t objectFlagIndicatorRight = 1 << 4;
constexpr std::int64_t objectFlagYielding = 1 << 5;
constexpr std::int64_t objectFlagWideOncoming = 1 << 6;

} // namespace

cbor::Bytes espWriteToCbor(std::span<const std::uint8_t> bytes)
{
    cbor::Writer writer;
    writer.beginMap(2);
    writer.signedInteger(0);
    writer.signedInteger(cborprotocol::espWrite);
    writer.signedInteger(1);
    writer.byteString(bytes);
    return writer.release();
}

cbor::Bytes statusToCbor(const ReceiverStatus& status)
{
    const ReceiverStatistics& statistics = status.statistics;
    MapBuilder builder;
    builder.integer(0, cborprotocol::status)
        .integer(1, protocolVersion)
        .integer(2, static_cast<std::int64_t>(status.egoSource))
        .boolean(3, status.egoFix)
        .add(4, [&statistics](cbor::Writer& writer) {
            const std::uint64_t values[] = {
                statistics.receivedFrames, statistics.camCount, statistics.denmCount, statistics.undecodableCount,
                statistics.routerDrops, statistics.suppressedTransmissions, statistics.egoRejected,
                statistics.spatemCount, statistics.mapemCount,
            };
            writer.beginArray(std::size(values));
            for (const std::uint64_t value : values) {
                writer.unsignedInteger(value);
            }
        })
        .boolean(5, status.radioUp)
        .integer(6, cborprotocol::featureEgoExtensions | cborprotocol::featureClientConfig | cborprotocol::featureEgoSimulated
                        | cborprotocol::featureJunction | (status.mapOrderSupported ? cborprotocol::featureMapOrder : 0)
                        | (status.transmitSupported ? cborprotocol::featureTransmit : 0))
        .integer(7, static_cast<std::int64_t>(status.role))
        .optionalInteger(8, status.simulation ? std::optional<int>(1) : std::nullopt);
    if (!status.loadedMaps.empty()) {
        builder.add(9, [&status](cbor::Writer& writer) {
            writer.beginArray(status.loadedMaps.size());
            for (const std::string& name : status.loadedMaps) {
                writer.text(name);
            }
        });
    }
    if (const auto& firmware = status.espFirmware) {
        // Vier Pflichtwerte, die Mindest-App-Version nur von Firmware ab 0.3
        builder.add(10, [&firmware](cbor::Writer& writer) {
            const bool hasMinimum = firmware->minimumAppVersionCode.has_value();
            writer.beginArray(hasMinimum ? 5 : 4);
            writer.unsignedInteger(firmware->major);
            writer.unsignedInteger(firmware->minor);
            writer.unsignedInteger(firmware->patch);
            writer.unsignedInteger(firmware->protocolVersion);
            if (hasMinimum) {
                writer.unsignedInteger(*firmware->minimumAppVersionCode);
            }
        });
        // Getrennter Schlüssel, damit die Liste oben ihre feste Bedeutung behält
        if (firmware->transmitCapable) {
            builder.integer(11, 1);
        }
        /*
         * Betriebsart, wieder in eigenen Schlüsseln. Geschickt wird nur, was eine Firmware ab 0.6
         * überhaupt meldet: Fehlen sie, kennt der ESP keine Betriebsarten.
         */
        if (firmware->modeSwitchable) {
            builder.integer(12, 1);
            builder.integer(13, firmware->txTestMode ? 1 : 0);
            builder.integer(14, firmware->normalMhz);
            builder.integer(15, firmware->testMhz);
        }
    }
    return builder.build();
}

cbor::Bytes eventToCbor(const SituationEvent& event)
{
    MapBuilder builder;
    builder.integer(0, cborprotocol::event)
        .integer(1, static_cast<std::int64_t>(event.kind))
        .integer(2, static_cast<std::int64_t>(event.level))
        .integer(3, event.stationId)
        .integer(4, static_cast<std::int64_t>(event.stationType));
    if (event.kind == SituationEventKind::hazardStart || event.kind == SituationEventKind::hazardEnd) {
        builder.integer(5, event.sequenceNumber).optionalInteger(6, event.causeCode);
    }
    builder.scaled(7, event.distanceMeters, tenths)
        .scaled(8, event.timeToConflict, tenths)
        .optionalInteger(9, event.sector)
        .boolean(10, event.relativeSector)
        .optionalInteger(11, event.clock)
        .optionalInteger(12, event.junction)
        .optionalInteger(13, event.yielding ? std::optional<int>(1) : std::nullopt);
    if (event.kind == SituationEventKind::signalChange) {
        builder.integer(14, event.signalToGreen ? 1 : 2)
            .optionalInteger(15, event.signalManeuvers != 0 ? std::optional<int>(static_cast<int>(event.signalManeuvers)) : std::nullopt)
            .scaled(16, event.signalSeconds, tenths);
    }
    if (event.kind == SituationEventKind::crossing) {
        builder.optionalInteger(15, event.signalManeuvers != 0 ? std::optional<int>(static_cast<int>(event.signalManeuvers)) : std::nullopt)
            .integer(17, event.crossingPedestrians ? cborprotocol::crossingPedestrians : 0);
    }
    if (event.kind == SituationEventKind::wideOncoming) {
        builder.scaled(18, event.widthMeters, tenths);
    }
    return builder.build();
}

cbor::Bytes situationToCbor(const SituationSnapshot& snapshot, bool withJunction)
{
    const EgoState& ego = snapshot.ego;
    MapBuilder egoMap;
    egoMap.boolean(1, ego.hasFix)
        .boolean(2, snapshot.egoMoving)
        .scaled(3, ego.speedMps, 100.0)
        .scaled(4, ego.headingDeg, tenths);
    if (ego.hasFix) {
        // Für die Kartenanzeige in der App
        egoMap.integer(5, std::llround(ego.position.latitudeDeg * 1e7))
            .integer(6, std::llround(ego.position.longitudeDeg * 1e7));
    }
    if (snapshot.egoOnCycleTrack) {
        egoMap.boolean(7, true);
    }
    egoMap.scaled(8, ego.yawRateDegPerSec, tenths);

    MapBuilder message;
    message.integer(0, cborprotocol::situation)
        .integer(1, static_cast<std::int64_t>(snapshot.highestLevel))
        .add(2, [&egoMap](cbor::Writer& writer) { egoMap.writeTo(writer); })
        .add(3, [&snapshot](cbor::Writer& writer) {
            writer.beginArray(snapshot.objects.size());
            for (const auto& object : snapshot.objects) {
                MapBuilder objectMap;
                objectMap.integer(1, object.stationId)
                    .integer(2, static_cast<std::int64_t>(object.stationType))
                    .scaled(3, object.distanceMeters, tenths)
                    .scaled(4, object.bearingDeg, tenths)
                    .scaled(5, object.relativeBearingDeg, tenths)
                    .scaled(6, object.speedMps, 100.0)
                    .scaled(7, object.headingDeg, tenths)
                    .integer(8, static_cast<std::int64_t>(object.level))
                    .scaled(9, object.timeToConflict, tenths)
                    .boolean(10, object.lightBarActive)
                    .boolean(11, object.sirenActive);
                const std::int64_t flags = (object.brakePedal ? objectFlagBrake : 0) | (object.gasPedal ? objectFlagGas : 0)
                    | (object.reversing ? objectFlagReversing : 0) | (object.leftIndicator ? objectFlagIndicatorLeft : 0)
                    | (object.rightIndicator ? objectFlagIndicatorRight : 0) | (object.yielding ? objectFlagYielding : 0)
                    | (object.wideOncoming ? objectFlagWideOncoming : 0);
                if (flags != 0) {
                    objectMap.integer(12, flags);
                }
                objectMap.scaled(13, object.accelerationMps2, tenths);
                // Maße nur, wenn das Fahrzeug sie selbst meldet
                objectMap.scaled(15, object.lengthMeters, tenths).scaled(16, object.widthMeters, tenths);
                if (!object.predictedPath.empty()) {
                    objectMap.add(14, [&object](cbor::Writer& pathWriter) {
                        pathWriter.beginArray(object.predictedPath.size() * 2);
                        for (const LocalPoint& point : object.predictedPath) {
                            pathWriter.signedInteger(std::llround(point.east * tenths));
                            pathWriter.signedInteger(std::llround(point.north * tenths));
                        }
                    });
                }
                objectMap.writeTo(writer);
            }
        })
        .add(4, [&snapshot](cbor::Writer& writer) {
            writer.beginArray(snapshot.events.size());
            for (const auto& hazard : snapshot.events) {
                MapBuilder hazardMap;
                hazardMap.integer(1, hazard.originatingStationId)
                    .optionalInteger(2, hazard.causeCode)
                    .scaled(3, hazard.distanceMeters, tenths)
                    .scaled(4, hazard.bearingDeg, tenths)
                    .scaled(5, hazard.relativeBearingDeg, tenths);
                hazardMap.writeTo(writer);
            }
        });
    if (const auto& trafficLight = snapshot.trafficLight) {
        MapBuilder lightMap;
        lightMap.integer(1, trafficLight->stationId)
            .scaled(2, trafficLight->distanceMeters, tenths)
            .add(3, [&trafficLight](cbor::Writer& writer) {
                writer.beginArray(trafficLight->signalReports.size());
                for (const SignalReport& signalReport : trafficLight->signalReports) {
                    // Restzeit und Untergrenzen-Kennzeichen nur anhängen, wenn vorhanden
                    const auto& remaining = signalReport.remaining;
                    if (signalReport.pedestriansCrossing) {
                        // Fünftes Element: die Plätze davor müssen belegt sein (-1 = keine Restzeit)
                        writer.beginArray(5);
                        writer.signedInteger(static_cast<std::int64_t>(signalReport.maneuver));
                        writer.signedInteger(static_cast<std::int64_t>(signalReport.phase));
                        writer.signedInteger(remaining ? std::llround(remaining->seconds * tenths) : -1);
                        writer.signedInteger(remaining && remaining->isMinimum ? 1 : 0);
                        writer.signedInteger(1);
                        continue;
                    }
                    writer.beginArray(!remaining ? 2 : remaining->isMinimum ? 4 : 3);
                    writer.signedInteger(static_cast<std::int64_t>(signalReport.maneuver));
                    writer.signedInteger(static_cast<std::int64_t>(signalReport.phase));
                    if (remaining) {
                        writer.signedInteger(std::llround(remaining->seconds * tenths));
                        if (remaining->isMinimum) {
                            writer.signedInteger(1);
                        }
                    }
                }
            });
        if (trafficLight->crosswalk) {
            lightMap.integer(4, 1);
        }
        message.add(5, [&lightMap](cbor::Writer& writer) { lightMap.writeTo(writer); });
    }
    if (const auto& junction = snapshot.junction; junction && withJunction) {
        MapBuilder junctionMap;
        junctionMap.integer(1, junction->geometryVersion)
            .add(2, [&junction](cbor::Writer& writer) {
                std::size_t count = 0;
                for (const JunctionElement& element : junction->elements) {
                    count += element.signalStates.size();
                }
                writer.beginArray(count);
                for (const JunctionElement& element : junction->elements) {
                    for (const JunctionSignal& signalState : element.signalStates) {
                        writer.signedInteger(static_cast<std::int64_t>(signalState.phase));
                    }
                }
            });
        std::vector<std::int64_t> ownIndexes;
        for (std::size_t iFor1 = 0; iFor1 < junction->elements.size(); ++iFor1) {
            if (junction->elements[iFor1].own) {
                ownIndexes.push_back(static_cast<std::int64_t>(iFor1));
            }
        }
        if (!ownIndexes.empty()) {
            junctionMap.add(3, [&ownIndexes](cbor::Writer& writer) {
                writer.beginArray(ownIndexes.size());
                for (const std::int64_t index : ownIndexes) {
                    writer.signedInteger(index);
                }
            });
        }
        message.add(6, [&junctionMap](cbor::Writer& writer) { junctionMap.writeTo(writer); });
    }
    return message.build();
}

cbor::Bytes junctionToCbor(const JunctionReport& junction)
{
    return MapBuilder {}
        .integer(0, cborprotocol::junction)
        .integer(1, junction.stationId)
        .integer(2, junction.geometryVersion)
        .integer(3, std::llround(junction.referencePoint.latitudeDeg * 1e7))
        .integer(4, std::llround(junction.referencePoint.longitudeDeg * 1e7))
        .add(5, [&junction](cbor::Writer& writer) {
            writer.beginArray(junction.elements.size());
            for (const JunctionElement& element : junction.elements) {
                writer.beginArray(3);
                writer.signedInteger(static_cast<std::int64_t>(element.kind));
                writer.beginArray(element.signalStates.size());
                for (const JunctionSignal& signalState : element.signalStates) {
                    writer.signedInteger(static_cast<std::int64_t>(signalState.maneuver));
                }
                writer.beginArray(element.points.size() * 2);
                for (const LocalPoint& point : element.points) {
                    writer.signedInteger(std::llround(point.east * tenths));
                    writer.signedInteger(std::llround(point.north * tenths));
                }
            }
        })
        .build();
}

std::optional<EgoReport> parseEgoCbor(std::span<const std::uint8_t> message)
{
    // Kleine flache Map; die Grenzen halten Müll und Angriffe draußen
    const auto decoded = cbor::decode(message, cbor::DecodeLimits { 2, 32, 0 });
    if (!decoded) {
        return std::nullopt;
    }
    const cbor::Map* map = decoded->map();
    if (!map) {
        return std::nullopt;
    }
    const cbor::Value* type = cbor::find(*map, 0);
    if (!type || type->integer() != cborprotocol::ego) {
        return std::nullopt;
    }

    const auto requiredInteger = [map](std::int64_t key) -> std::optional<std::int64_t> {
        const cbor::Value* value = cbor::find(*map, key);
        return value ? value->integer() : std::nullopt;
    };
    const auto optionalScaled = [map](std::int64_t key, double factor) -> std::optional<double> {
        const cbor::Value* value = cbor::find(*map, key);
        if (!value || value->isNull()) {
            return std::nullopt;
        }
        // Falscher Typ -> NaN, fällt bei der Validierung durch
        const auto integer = value->integer();
        return integer ? static_cast<double>(*integer) / factor : std::nan("");
    };

    const auto latitude = requiredInteger(1);
    const auto longitude = requiredInteger(2);
    const auto ageMs = requiredInteger(6);
    if (!latitude || !longitude || !ageMs) {
        return std::nullopt;
    }

    EgoReport report;
    report.position = GeoPosition { static_cast<double>(*latitude) / 1e7, static_cast<double>(*longitude) / 1e7 };
    report.speedMps = optionalScaled(3, 100.0);
    report.headingDeg = optionalScaled(4, tenths);
    report.accuracyMeters = optionalScaled(5, tenths);
    report.ageSeconds = static_cast<double>(*ageMs) / 1000.0;
    report.yawRateDegPerSec = optionalScaled(7, tenths);
    report.accelerationMps2 = optionalScaled(10, tenths);
    if (const cbor::Value* trusted = cbor::find(*map, 8)) {
        report.headingTrusted = trusted->boolean().value_or(false) || trusted->integer() == 1;
    }
    if (const cbor::Value* simulated = cbor::find(*map, 9)) {
        report.simulated = simulated->boolean().value_or(false) || simulated->integer() == 1;
    }
    return report;
}

namespace
{

/**
 * Karten-Bestellung: eigene Grenzen, weil sie als einzige Nachricht der App Listen und Text enthält
 */
std::optional<MapOrder> parseMapOrderCbor(std::span<const std::uint8_t> message)
{
    const auto decoded = cbor::decode(message, cbor::DecodeLimits { 3, 4 + maximumOrderedRegions * 4, 64 });
    const cbor::Map* map = decoded ? decoded->map() : nullptr;
    const cbor::Value* regions = map ? cbor::find(*map, 1) : nullptr;
    const cbor::Array* entries = regions ? regions->array() : nullptr;
    if (!entries) {
        return std::nullopt;
    }
    MapOrder order;
    for (const cbor::Value& value : *entries) {
        const cbor::Array* entry = value.array();
        if (!entry || entry->size() < 3) {
            return std::nullopt;
        }
        const std::string* id = (*entry)[0].text();
        const auto size = (*entry)[1].integer();
        const std::string* sha256 = (*entry)[2].text();
        if (!id || !size || *size <= 0 || !sha256) {
            return std::nullopt;
        }
        order.regions.push_back(MapOrderEntry { *id, static_cast<std::uint64_t>(*size), *sha256 });
    }
    if (!isValidMapOrder(order)) {
        return std::nullopt;
    }
    return order;
}

/**
 * Nachrichtentyp, ohne den Rest zu deuten (der Rest braucht je Typ andere Grenzen)
 */
std::optional<std::int64_t> clientMessageType(std::span<const std::uint8_t> message)
{
    // Erstes Byte: Map; danach Schlüssel 0 und der Typ als kleine Ganzzahl
    if (message.size() < 3 || (message[0] >> 5) != 5 || message[1] != 0x00) {
        return std::nullopt;
    }
    if (message[2] < 24) {
        return message[2];
    }
    return message[2] == 0x18 && message.size() >= 4 ? std::optional<std::int64_t>(message[3]) : std::nullopt;
}

} // namespace

std::optional<ClientCborMessage> parseClientCbor(std::span<const std::uint8_t> message)
{
    if (clientMessageType(message) == cborprotocol::maps) {
        if (const auto order = parseMapOrderCbor(message)) {
            return *order;
        }
        return std::nullopt;
    }
    const auto decoded = cbor::decode(message, cbor::DecodeLimits { 2, 32, 0 });
    const cbor::Map* map = decoded ? decoded->map() : nullptr;
    if (!map) {
        return std::nullopt;
    }
    const cbor::Value* type = cbor::find(*map, 0);
    if (!type) {
        return std::nullopt;
    }
    if (type->integer() == cborprotocol::ego) {
        if (const auto report = parseEgoCbor(message)) {
            return *report;
        }
        return std::nullopt;
    }
    if (type->integer() == cborprotocol::config) {
        const cbor::Value* role = cbor::find(*map, 1);
        const auto rawRole = role ? role->integer() : std::nullopt;
        const auto parsedRole = rawRole ? toRoadUserRole(static_cast<long>(*rawRole)) : std::nullopt;
        if (!parsedRole) {
            return std::nullopt;
        }
        ClientConfig config { *parsedRole };
        if (const cbor::Value* transmit = cbor::find(*map, 3)) {
            if (const auto wanted = transmit->integer(); wanted == 0 || wanted == 1) {
                config.transmit = *wanted == 1;
            }
        }
        if (const cbor::Value* junction = cbor::find(*map, 2)) {
            if (const auto wanted = junction->integer(); wanted == 0 || wanted == 1) {
                config.junctionView = *wanted == 1;
            }
        }
        return config;
    }
    return std::nullopt;
}

} // namespace citsbike
