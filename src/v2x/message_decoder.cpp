// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "message_decoder.hpp"
#include <vanetza/asn1/cam.hpp>
#include <vanetza/asn1/denm.hpp>
#include <vanetza/asn1/mapem.hpp>
#include <vanetza/asn1/spatem.hpp>
// asn1c deklariert verschachtelte Typen nur vorwärts – hier vollständig einbinden
#include <vanetza/asn1/its/Connection.h>
#include <vanetza/asn1/its/ConnectsToList.h>
#include <vanetza/asn1/its/GenericLane.h>
#include <vanetza/asn1/its/IntersectionGeometry.h>
#include <vanetza/asn1/its/IntersectionGeometryList.h>
#include <vanetza/asn1/its/IntersectionState.h>
#include <vanetza/asn1/its/MovementEvent.h>
#include <vanetza/asn1/its/MovementState.h>
#include <vanetza/asn1/its/NodeOffsetPointXY.h>
#include <vanetza/asn1/its/NodeSetXY.h>
#include <vanetza/asn1/its/NodeXY.h>
#include <vanetza/asn1/its/TimeChangeDetails.h>

namespace citsbike
{

namespace
{

// Sentinel-Werte laut CDD, in r1 und r2 identisch
constexpr long latitudeUnavailable = 900000001;
constexpr long longitudeUnavailable = 1800000001;
constexpr long headingUnavailable = 3601;
constexpr std::int64_t millisecondsPerMinute = 60000;
constexpr long speedUnavailable = 16383;
constexpr long yawRateUnavailable = 32767;
constexpr long vehicleLengthOutOfRange = 1022;
constexpr long vehicleWidthOutOfRange = 61;

// ASN.1-CHOICE-Index (asn1c: 0 = NOTHING), in r1 und r2 identisch
constexpr int basicVehicleHighFrequencyChoice = 1;
constexpr int emergencyContainerChoice = 6;

constexpr unsigned lightBarActivatedBit = 0;
constexpr unsigned sirenActivatedBit = 1;

constexpr long longitudinalAccelerationUnavailable = 161;
constexpr long driveDirectionForward = 0;
constexpr long driveDirectionBackward = 1;
constexpr int basicVehicleLowFrequencyChoice = 1;
// AccelerationControl
constexpr unsigned brakePedalEngagedBit = 0;
constexpr unsigned gasPedalEngagedBit = 1;
// ExteriorLights
constexpr unsigned lowBeamHeadlightsOnBit = 0;
constexpr unsigned leftTurnSignalOnBit = 2;
constexpr unsigned rightTurnSignalOnBit = 3;

bool isBitSet(const BIT_STRING_t& bitString, unsigned bit)
{
    const std::size_t byteIndex = bit / 8;
    if (!bitString.buf || byteIndex >= bitString.size) {
        return false;
    }
    return (bitString.buf[byteIndex] & (0x80u >> (bit % 8))) != 0;
}

template<typename ReferencePosition>
std::optional<GeoPosition> toGeoPosition(const ReferencePosition& reference)
{
    if (reference.latitude == latitudeUnavailable || reference.longitude == longitudeUnavailable) {
        return std::nullopt;
    }
    return GeoPosition { reference.latitude / 1e7, reference.longitude / 1e7 };
}

/**
 * Wert der Längsbeschleunigung: das Feld heißt in r1 longitudinalAccelerationValue, in r2 value
 */
template<typename Acceleration>
long accelerationValue(const Acceleration& acceleration)
{
    if constexpr (requires { acceleration.longitudinalAccelerationValue; }) {
        return acceleration.longitudinalAccelerationValue;
    } else {
        return acceleration.value;
    }
}

/**
 * r1 und r2 haben bei CAM-Parametern identische Feldnamen, nur die Typnamen
 * unterscheiden sich – daher gemeinsames Template.
 */
template<typename CamParameters>
bool extractCamParameters(const CamParameters& parameters, CamObservation& observation)
{
    const auto& basic = parameters.basicContainer;
    const auto position = toGeoPosition(basic.referencePosition);
    if (!position) {
        return false;
    }
    observation.stationType = toStationType(basic.stationType);
    observation.position = *position;

    const auto& highFrequency = parameters.highFrequencyContainer;
    if (static_cast<int>(highFrequency.present) == basicVehicleHighFrequencyChoice) {
        const auto& vehicle = highFrequency.choice.basicVehicleContainerHighFrequency;

        if (vehicle.heading.headingValue != headingUnavailable) {
            observation.headingDeg = vehicle.heading.headingValue / 10.0;
        }
        if (vehicle.speed.speedValue != speedUnavailable) {
            observation.speedMps = vehicle.speed.speedValue / 100.0;
        }
        if (vehicle.yawRate.yawRateValue != yawRateUnavailable) {
            observation.yawRateDegPerSec = vehicle.yawRate.yawRateValue / 100.0;
        }
        const long lengthValue = vehicle.vehicleLength.vehicleLengthValue;
        if (lengthValue > 0 && lengthValue < vehicleLengthOutOfRange) {
            observation.lengthMeters = lengthValue / 10.0;
        }
        if (vehicle.vehicleWidth > 0 && vehicle.vehicleWidth < vehicleWidthOutOfRange) {
            observation.widthMeters = vehicle.vehicleWidth / 10.0;
        }
        const long acceleration = accelerationValue(vehicle.longitudinalAcceleration);
        if (acceleration != longitudinalAccelerationUnavailable) {
            observation.longitudinalAccelerationMps2 = acceleration / 10.0;
        }
        if (vehicle.driveDirection == driveDirectionForward || vehicle.driveDirection == driveDirectionBackward) {
            observation.reversing = vehicle.driveDirection == driveDirectionBackward;
        }
        if (const auto* accelerationControl = vehicle.accelerationControl) {
            observation.brakePedal = isBitSet(*accelerationControl, brakePedalEngagedBit);
            observation.gasPedal = isBitSet(*accelerationControl, gasPedalEngagedBit);
        }
    }

    const auto* lowFrequency = parameters.lowFrequencyContainer;
    if (lowFrequency && static_cast<int>(lowFrequency->present) == basicVehicleLowFrequencyChoice) {
        const auto& lights = lowFrequency->choice.basicVehicleContainerLowFrequency.exteriorLights;
        observation.exteriorLights = ExteriorLights {
            isBitSet(lights, leftTurnSignalOnBit),
            isBitSet(lights, rightTurnSignalOnBit),
            isBitSet(lights, lowBeamHeadlightsOnBit),
        };
    }

    const auto* special = parameters.specialVehicleContainer;
    if (special && static_cast<int>(special->present) == emergencyContainerChoice) {
        const auto& lightBarSiren = special->choice.emergencyContainer.lightBarSirenInUse;
        observation.lightBarActive = isBitSet(lightBarSiren, lightBarActivatedBit);
        observation.sirenActive = isBitSet(lightBarSiren, sirenActivatedBit);
    }

    return true;
}

std::optional<CamObservation> decodeCamR1(const std::uint8_t* data, std::size_t size)
{
    vanetza::asn1::r1::Cam message;
    if (!message.decode(data, size)) {
        return std::nullopt;
    }

    CamObservation observation;
    observation.protocolVersion = static_cast<int>(message->header.protocolVersion);
    observation.stationId = static_cast<std::uint32_t>(message->header.stationID);
    observation.generationDeltaTime = static_cast<std::uint16_t>(message->cam.generationDeltaTime);
    if (!extractCamParameters(message->cam.camParameters, observation)) {
        return std::nullopt;
    }
    return observation;
}

std::optional<CamObservation> decodeCamR2(const std::uint8_t* data, std::size_t size)
{
    vanetza::asn1::r2::Cam message;
    if (!message.decode(data, size)) {
        return std::nullopt;
    }

    CamObservation observation;
    observation.protocolVersion = static_cast<int>(message->header.protocolVersion);
    observation.stationId = static_cast<std::uint32_t>(message->header.stationId);
    observation.generationDeltaTime = static_cast<std::uint16_t>(message->cam.generationDeltaTime);
    if (!extractCamParameters(message->cam.camParameters, observation)) {
        return std::nullopt;
    }
    return observation;
}

std::optional<DenmObservation> decodeDenmR1(const std::uint8_t* data, std::size_t size)
{
    vanetza::asn1::r1::Denm message;
    if (!message.decode(data, size)) {
        return std::nullopt;
    }

    const auto& management = message->denm.management;
    const auto position = toGeoPosition(management.eventPosition);
    if (!position) {
        return std::nullopt;
    }

    DenmObservation observation;
    observation.protocolVersion = static_cast<int>(message->header.protocolVersion);
    observation.originatingStationId = static_cast<std::uint32_t>(management.actionID.originatingStationID);
    observation.sequenceNumber = static_cast<std::uint16_t>(management.actionID.sequenceNumber);
    observation.stationType = toStationType(management.stationType);
    observation.eventPosition = *position;
    observation.isTermination = management.termination != nullptr;
    if (management.validityDuration) {
        observation.validityDurationSeconds = static_cast<std::uint32_t>(*management.validityDuration);
    }
    if (const auto* situation = message->denm.situation) {
        observation.causeCode = static_cast<int>(situation->eventType.causeCode);
        observation.subCauseCode = static_cast<int>(situation->eventType.subCauseCode);
    }
    return observation;
}

std::optional<DenmObservation> decodeDenmR2(const std::uint8_t* data, std::size_t size)
{
    vanetza::asn1::r2::Denm message;
    if (!message.decode(data, size)) {
        return std::nullopt;
    }

    const auto& management = message->denm.management;
    const auto position = toGeoPosition(management.eventPosition);
    if (!position) {
        return std::nullopt;
    }

    DenmObservation observation;
    observation.protocolVersion = static_cast<int>(message->header.protocolVersion);
    observation.originatingStationId = static_cast<std::uint32_t>(management.actionId.originatingStationId);
    observation.sequenceNumber = static_cast<std::uint16_t>(management.actionId.sequenceNumber);
    observation.stationType = toStationType(management.stationType);
    observation.eventPosition = *position;
    observation.isTermination = management.termination != nullptr;
    if (management.validityDuration) {
        observation.validityDurationSeconds = static_cast<std::uint32_t>(*management.validityDuration);
    }
    if (const auto* situation = message->denm.situation) {
        /*
         * CauseCodeV2 ist eine CHOICE: Der Choice-Index (minus NOTHING) ist der causeCode.
         * Alle Alternativen sind INTEGER-Subcause-Codes, daher über `reserved0` lesbar.
         */
        const auto& choice = situation->eventType.ccAndScc;
        if (choice.present != Vanetza_ITS2_CauseCodeChoice_PR_NOTHING) {
            observation.causeCode = static_cast<int>(choice.present) - 1;
            observation.subCauseCode = static_cast<int>(choice.choice.reserved0);
        }
    }
    return observation;
}

// LaneDirection, LaneSharing und AllowedManeuvers (SAE J2735)
constexpr unsigned ingressPathBit = 0;
constexpr unsigned egressPathBit = 1;
constexpr unsigned individualMotorizedVehicleTrafficBit = 3;
constexpr unsigned cyclistVehicleTrafficBit = 7;
constexpr unsigned maneuverStraightBit = 0;
constexpr unsigned maneuverLeftBit = 1;
constexpr unsigned maneuverRightBit = 2;
constexpr double centimetersPerMeter = 100.0;

/**
 * Restzeit des aktuellen Zustands: bevorzugt der wahrscheinliche Zeitpunkt, sonst das früheste Ende.
 * Das früheste Ende ist nur dann exakt, wenn das späteste Ende denselben Wert hat.
 */
std::optional<RemainingTime> extractRemaining(const TimeChangeDetails_t& timing, const IntersectionState_t& intersection)
{
    if (!intersection.moy || !intersection.timeStamp) {
        return std::nullopt;
    }
    const long minuteOfYear = *intersection.moy;
    const long millisecondOfMinute = *intersection.timeStamp;
    const auto earliest = secondsUntilTimeMark(timing.minEndTime, minuteOfYear, millisecondOfMinute);
    if (timing.likelyTime) {
        /*
         * "Wahrscheinlich = spätestens" bei deutlich früherem frühestem Ende ist keine Prognose, sondern der
         * Horizont der Anlage (beobachtet: ruht in Grün, meldet dauerhaft 60 s). Dann gilt nur die Untergrenze.
         */
        const bool isHorizon = timing.maxEndTime && *timing.maxEndTime == *timing.likelyTime && earliest
            && *timing.likelyTime != timing.minEndTime;
        if (const auto seconds = secondsUntilTimeMark(*timing.likelyTime, minuteOfYear, millisecondOfMinute); seconds && !isHorizon) {
            return RemainingTime { *seconds, false };
        }
    }
    if (const auto seconds = secondsUntilTimeMark(timing.minEndTime, minuteOfYear, millisecondOfMinute)) {
        const bool exact = timing.maxEndTime && *timing.maxEndTime == timing.minEndTime;
        return RemainingTime { *seconds, !exact };
    }
    return std::nullopt;
}

std::uint32_t toIntersectionId(const IntersectionReferenceID_t& id)
{
    const std::uint32_t region = id.region ? static_cast<std::uint32_t>(*id.region) & 0xFFFFu : 0u;
    return (region << 16) | (static_cast<std::uint32_t>(id.id) & 0xFFFFu);
}

/**
 * Knotenliste in Meter relativ zum Referenzpunkt umrechnen. XY-Knoten sind Versätze zum
 * jeweils vorigen Knoten, LatLon-Knoten absolute Positionen.
 *
 * @return false, wenn die Liste nicht auswertbar ist (berechneter Fahrstreifen, regionale Erweiterung)
 */
bool extractLaneNodes(const NodeListXY_t& nodeList, const LocalProjection& projection, std::vector<LocalPoint>& nodes)
{
    if (nodeList.present != NodeListXY_PR_nodes) {
        return false;
    }
    LocalPoint current;
    const auto& list = nodeList.choice.nodes.list;
    for (int iFor1 = 0; iFor1 < list.count; ++iFor1) {
        const NodeOffsetPointXY_t& delta = list.array[iFor1]->delta;
        const auto advance = [&current](const auto& offset) {
            current.east += offset.x / centimetersPerMeter;
            current.north += offset.y / centimetersPerMeter;
        };
        switch (delta.present) {
            case NodeOffsetPointXY_PR_node_XY1: advance(delta.choice.node_XY1); break;
            case NodeOffsetPointXY_PR_node_XY2: advance(delta.choice.node_XY2); break;
            case NodeOffsetPointXY_PR_node_XY3: advance(delta.choice.node_XY3); break;
            case NodeOffsetPointXY_PR_node_XY4: advance(delta.choice.node_XY4); break;
            case NodeOffsetPointXY_PR_node_XY5: advance(delta.choice.node_XY5); break;
            case NodeOffsetPointXY_PR_node_XY6: advance(delta.choice.node_XY6); break;
            case NodeOffsetPointXY_PR_node_LatLon: {
                const auto& absolute = delta.choice.node_LatLon;
                if (absolute.lat == latitudeUnavailable || absolute.lon == longitudeUnavailable) {
                    return false;
                }
                current = projection.project(GeoPosition { absolute.lat / 1e7, absolute.lon / 1e7 });
                break;
            }
            default:
                return false;
        }
        nodes.push_back(current);
    }
    return true;
}

/**
 * Ausfahrt-Fahrstreifen (Kfz, Rad): Beginn an der Kreuzung und Richtung von dort weg
 */
std::optional<EgressLane> extractEgressLane(const GenericLane_t& lane, const LocalProjection& projection)
{
    const auto& attributes = lane.laneAttributes;
    const bool isDrivable = attributes.laneType.present == LaneTypeAttributes_PR_vehicle
        || attributes.laneType.present == LaneTypeAttributes_PR_bikeLane;
    if (!isDrivable || !isBitSet(attributes.directionalUse, egressPathBit)) {
        return std::nullopt;
    }
    std::vector<LocalPoint> nodes;
    if (!extractLaneNodes(lane.nodeList, projection, nodes) || nodes.empty()) {
        return std::nullopt;
    }
    EgressLane result;
    result.laneId = static_cast<int>(lane.laneID);
    result.start = nodes[0];
    if (nodes.size() >= 2 && distance(nodes[0], nodes[1]) > 0.0) {
        result.headingDeg = bearingDeg(nodes[0], nodes[1]);
    }
    return result;
}

/**
 * Zufahrts-Fahrstreifen (Kfz, Rad) oder ein Ende einer Fußgängerfurt mit seinen signalisierten Verbindungen
 *
 * @param[out] isCrosswalk true, wenn es eine Furt ist
 */
std::optional<MapLane> extractSignalizedLane(const GenericLane_t& lane, const LocalProjection& projection, bool& isCrosswalk)
{
    const auto& attributes = lane.laneAttributes;
    const bool isBikeLane = attributes.laneType.present == LaneTypeAttributes_PR_bikeLane;
    isCrosswalk = attributes.laneType.present == LaneTypeAttributes_PR_crosswalk;
    if (attributes.laneType.present != LaneTypeAttributes_PR_vehicle && !isBikeLane && !isCrosswalk) {
        return std::nullopt;
    }
    // Furten werden in beide Richtungen begangen; bei Fahrstreifen zählt nur die Zufahrt
    if (!lane.connectsTo || (!isCrosswalk && !isBitSet(attributes.directionalUse, ingressPathBit))) {
        return std::nullopt;
    }

    MapLane result;
    result.laneId = static_cast<int>(lane.laneID);
    if (lane.ingressApproach) {
        result.approachId = static_cast<int>(*lane.ingressApproach);
    }
    result.isBikeLane = isBikeLane;
    result.cyclistAllowed = isBikeLane || isBitSet(attributes.sharedWith, cyclistVehicleTrafficBit);
    result.motorAllowed = !isBikeLane && !isCrosswalk && isBitSet(attributes.sharedWith, individualMotorizedVehicleTrafficBit);
    if (!extractLaneNodes(lane.nodeList, projection, result.nodes)) {
        return std::nullopt;
    }

    const auto& connections = lane.connectsTo->list;
    for (int iFor1 = 0; iFor1 < connections.count; ++iFor1) {
        const Connection_t& connection = *connections.array[iFor1];
        if (!connection.signalGroup) {
            continue;
        }
        LaneConnection laneConnection;
        laneConnection.signalGroup = static_cast<int>(*connection.signalGroup);
        laneConnection.connectingLaneId = static_cast<int>(connection.connectingLane.lane);
        if (const BIT_STRING_t* maneuver = connection.connectingLane.maneuver) {
            laneConnection.maneuvers =
                (isBitSet(*maneuver, maneuverStraightBit) ? maneuverBit(Maneuver::straight) : 0u)
                | (isBitSet(*maneuver, maneuverLeftBit) ? maneuverBit(Maneuver::left) : 0u)
                | (isBitSet(*maneuver, maneuverRightBit) ? maneuverBit(Maneuver::right) : 0u);
        }
        result.connections.push_back(laneConnection);
    }
    if (result.connections.empty()) {
        return std::nullopt;
    }
    return result;
}

} // namespace

std::optional<ItsPduHeaderPeek> peekItsPduHeader(const std::uint8_t* data, std::size_t size)
{
    if (!data || size < 2) {
        return std::nullopt;
    }
    return ItsPduHeaderPeek { data[0], data[1] };
}

std::optional<CamObservation> decodeCam(const std::uint8_t* data, std::size_t size)
{
    const auto header = peekItsPduHeader(data, size);
    if (!header || header->messageId != static_cast<int>(ItsMessageId::cam)) {
        return std::nullopt;
    }

    // UPER ist nicht selbstbeschreibend: passendes Release zuerst, das andere als Fallback
    if (header->protocolVersion <= 2) {
        if (auto observation = decodeCamR1(data, size)) {
            return observation;
        }
        return decodeCamR2(data, size);
    }
    if (auto observation = decodeCamR2(data, size)) {
        return observation;
    }
    return decodeCamR1(data, size);
}

std::optional<DenmObservation> decodeDenm(const std::uint8_t* data, std::size_t size)
{
    const auto header = peekItsPduHeader(data, size);
    if (!header || header->messageId != static_cast<int>(ItsMessageId::denm)) {
        return std::nullopt;
    }

    if (header->protocolVersion <= 2) {
        if (auto observation = decodeDenmR1(data, size)) {
            return observation;
        }
        return decodeDenmR2(data, size);
    }
    if (auto observation = decodeDenmR2(data, size)) {
        return observation;
    }
    return decodeDenmR1(data, size);
}

std::optional<SpatObservation> decodeSpatem(const std::uint8_t* data, std::size_t size)
{
    const auto header = peekItsPduHeader(data, size);
    if (!header || header->messageId != static_cast<int>(ItsMessageId::spatem)) {
        return std::nullopt;
    }
    vanetza::asn1::Spatem message;
    if (!message.decode(data, size)) {
        return std::nullopt;
    }

    SpatObservation observation;
    observation.stationId = static_cast<std::uint32_t>(message->header.stationID);
    const auto& intersections = message->spat.intersections.list;
    for (int iFor1 = 0; iFor1 < intersections.count; ++iFor1) {
        const IntersectionState_t& intersection = *intersections.array[iFor1];
        IntersectionSignalState state;
        state.intersectionId = toIntersectionId(intersection.id);
        if (intersection.moy && intersection.timeStamp) {
            state.stationTimeMs = static_cast<std::int64_t>(*intersection.moy) * millisecondsPerMinute + *intersection.timeStamp;
        }
        const auto& movements = intersection.states.list;
        for (int iFor2 = 0; iFor2 < movements.count; ++iFor2) {
            const MovementState_t& movement = *movements.array[iFor2];
            // Der erste Eintrag ist der aktuelle Zustand, weitere wären Vorhersagen
            const auto& events = movement.state_time_speed.list;
            SignalGroupState group;
            group.signalGroup = static_cast<int>(movement.signalGroup);
            if (events.count > 0) {
                const MovementEvent_t& current = *events.array[0];
                group.phase = toSignalPhase(current.eventState);
                if (current.timing) {
                    group.remaining = extractRemaining(*current.timing, intersection);
                }
            }
            state.groups.push_back(group);
        }
        observation.intersections.push_back(std::move(state));
    }
    return observation;
}

std::optional<MapObservation> decodeMapem(const std::uint8_t* data, std::size_t size)
{
    const auto header = peekItsPduHeader(data, size);
    if (!header || header->messageId != static_cast<int>(ItsMessageId::mapem)) {
        return std::nullopt;
    }
    vanetza::asn1::Mapem message;
    if (!message.decode(data, size)) {
        return std::nullopt;
    }

    MapObservation observation;
    observation.stationId = static_cast<std::uint32_t>(message->header.stationID);
    if (!message->map.intersections) {
        return observation;
    }
    const auto& intersections = message->map.intersections->list;
    for (int iFor1 = 0; iFor1 < intersections.count; ++iFor1) {
        const IntersectionGeometry_t& intersection = *intersections.array[iFor1];
        if (intersection.refPoint.lat == latitudeUnavailable || intersection.refPoint.Long == longitudeUnavailable) {
            continue;
        }
        IntersectionGeometry geometry;
        geometry.intersectionId = toIntersectionId(intersection.id);
        geometry.revision = static_cast<int>(intersection.revision);
        geometry.layerId = message->map.layerID ? static_cast<int>(*message->map.layerID) : 0;
        geometry.referencePoint = GeoPosition { intersection.refPoint.lat / 1e7, intersection.refPoint.Long / 1e7 };

        const LocalProjection projection(geometry.referencePoint);
        const auto& lanes = intersection.laneSet.list;
        for (int iFor2 = 0; iFor2 < lanes.count; ++iFor2) {
            bool isCrosswalk = false;
            if (auto lane = extractSignalizedLane(*lanes.array[iFor2], projection, isCrosswalk)) {
                (isCrosswalk ? geometry.crosswalkLanes : geometry.ingressLanes).push_back(std::move(*lane));
            }
            if (auto egress = extractEgressLane(*lanes.array[iFor2], projection)) {
                geometry.egressLanes.push_back(*egress);
            }
        }
        observation.intersections.push_back(std::move(geometry));
    }
    return observation;
}

} // namespace citsbike
