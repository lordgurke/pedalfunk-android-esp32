// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "observations.hpp"

namespace citsbike
{

StationType toStationType(long rawValue)
{
    if (rawValue < 0 || rawValue > static_cast<long>(StationType::roadSideUnit)) {
        return StationType::unknown;
    }
    return static_cast<StationType>(rawValue);
}

std::string_view stationTypeKey(StationType type)
{
    switch (type) {
        case StationType::pedestrian: return "pedestrian";
        case StationType::cyclist: return "cyclist";
        case StationType::moped: return "moped";
        case StationType::motorcycle: return "motorcycle";
        case StationType::passengerCar: return "passengerCar";
        case StationType::bus: return "bus";
        case StationType::lightTruck: return "lightTruck";
        case StationType::heavyTruck: return "heavyTruck";
        case StationType::trailer: return "trailer";
        case StationType::specialVehicle: return "specialVehicle";
        case StationType::tram: return "tram";
        case StationType::lightVruVehicle: return "lightVruVehicle";
        case StationType::animal: return "animal";
        case StationType::agricultural: return "agricultural";
        case StationType::roadSideUnit: return "roadSideUnit";
        case StationType::unknown: break;
    }
    return "unknown";
}

VehicleDimensions defaultDimensions(StationType type)
{
    switch (type) {
        case StationType::pedestrian: return { 0.5, 0.5 };
        case StationType::cyclist:
        case StationType::lightVruVehicle: return { 1.8, 0.7 };
        case StationType::moped:
        case StationType::motorcycle: return { 2.2, 0.9 };
        case StationType::bus: return { 12.0, 2.55 };
        case StationType::lightTruck: return { 6.5, 2.2 };
        case StationType::heavyTruck: return { 16.5, 2.55 };
        case StationType::tram: return { 30.0, 2.65 };
        case StationType::agricultural: return { 8.0, 3.0 };
        case StationType::roadSideUnit: return { 0.0, 0.0 };
        default: break;
    }
    return { 4.6, 1.85 };
}

std::string_view causeCodeKey(int causeCode)
{
    switch (causeCode) {
        case 1: return "trafficCondition";
        case 2: return "accident";
        case 3: return "roadworks";
        case 4: return "detectedRoadworks";
        case 5: return "impassability";
        case 6: return "adverseWeatherAdhesion";
        case 7: return "aquaplaning";
        case 9: return "hazardousSurfaceCondition";
        case 10: return "obstacleOnTheRoad";
        case 11: return "animalOnTheRoad";
        case 12: return "humanPresenceOnTheRoad";
        case 14: return "wrongWayDriving";
        case 15: return "rescueAndRecoveryWorkInProgress";
        case 17: return "adverseWeatherExtremeWeather";
        case 18: return "adverseWeatherVisibility";
        case 19: return "adverseWeatherPrecipitation";
        case 26: return "slowVehicle";
        case 27: return "dangerousEndOfQueue";
        case 28: return "publicTransportVehicleApproaching";
        case 91: return "vehicleBreakdown";
        case 92: return "postCrash";
        case 93: return "humanProblem";
        case 94: return "stationaryVehicle";
        case 95: return "emergencyVehicleApproaching";
        case 96: return "dangerousCurve";
        case 97: return "collisionRisk";
        case 98: return "signalViolation";
        case 99: return "dangerousSituation";
        default: break;
    }
    return "";
}

} // namespace citsbike
