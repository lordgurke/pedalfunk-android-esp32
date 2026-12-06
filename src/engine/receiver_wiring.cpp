// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "receiver_wiring.hpp"
#include <iostream>

namespace citsbike
{

void forwardObservations(ItsReceiver& receiver, SituationTracker& tracker, TrafficLightTracker& trafficLights, bool verbose)
{
    receiver.onCam([&tracker, verbose](const CamObservation& cam, double latencySeconds) {
        tracker.updateCam(cam, SteadyClock::now(), latencySeconds);
        if (verbose) {
            std::cout << "CAM von " << cam.stationId << " (" << stationTypeKey(cam.stationType) << ")\n";
        }
    });
    receiver.onDenm([&tracker, verbose](const DenmObservation& denm) {
        tracker.updateDenm(denm, SteadyClock::now());
        if (verbose) {
            std::cout << "DENM von " << denm.originatingStationId << " cause=" << denm.causeCode.value_or(-1) << "\n";
        }
    });
    // SPATEM nicht einzeln loggen (siehe "Ampel:" im Publisher)
    receiver.onSpat([&trafficLights](const SpatObservation& spat) {
        trafficLights.updateSpat(spat, SteadyClock::now());
    });
    receiver.onMap([&trafficLights](const MapObservation& map) {
        trafficLights.updateMap(map, SteadyClock::now());
    });
}

void useRoadMap(SituationTracker& tracker, TrafficLightTracker& trafficLights, JunctionAdvisor& advisor,
                RoadUserRole role)
{
    // Fahrzeuge unter oder über einer Brücke kreuzen den eigenen Weg nicht
    tracker.setGradeSeparationCheck(&advisor);
    // Dasselbe für die Ampeln: Die Kreuzung auf der Brücke über uns ist nicht unsere
    trafficLights.setRoadLevelCheck(&advisor);
    // Im Kreisverkehr folgt die Vorausberechnung dem Ring bzw. mit Blinker der nächsten Ausfahrt
    tracker.setPathPredictor(&advisor);
    // Auf dem Radweg neben der Fahrbahn warnt Parallelverkehr auf der Fahrbahn nicht (nur als Radfahrer)
    // Gegen die Einbahnstraße: Hinweis auf breite entgegenkommende Fahrzeuge (ebenfalls nur als Radfahrer)
    if (role == RoadUserRole::cyclist) {
        tracker.setCycleTrackCheck(&advisor);
        tracker.setContraflowCheck(&advisor);
    }
}

} // namespace citsbike
