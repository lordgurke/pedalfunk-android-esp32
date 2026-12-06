// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "its_receiver.hpp"
#include "junction_advisor.hpp"
#include "situation_tracker.hpp"
#include "traffic_light.hpp"
#include "traffic_light_tracker.hpp"

namespace citsbike
{

/**
 * Leitet die dekodierten Nachrichten an die Tracker weiter – in its-rx und in der App gleich
 *
 * @param verbose CAM und DENM einzeln ins Log (SPATEM nie, sie kommt bis zu 10x pro Sekunde)
 */
void forwardObservations(ItsReceiver& receiver, SituationTracker& tracker, TrafficLightTracker& trafficLights, bool verbose);

/**
 * Hängt die Straßenkarte an die Tracker: Brücken, Kreisverkehr und – nur als Radfahrer – die Radweg-Regel.
 * Die Ampeln braucht sie für dieselbe Ebenen-Frage: Eine Kreuzung auf einer Brücke über dem eigenen Weg
 * ist nicht die eigene, und die MAPEM tragen keine Höhe.
 */
void useRoadMap(SituationTracker& tracker, TrafficLightTracker& trafficLights, JunctionAdvisor& advisor,
                RoadUserRole role);

} // namespace citsbike
