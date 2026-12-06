// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "event_generator.hpp"
#include <chrono>
#include <cmath>

namespace citsbike
{

namespace
{

void applyDirection(SituationEvent& event, const std::optional<double>& relativeBearing, const std::optional<double>& bearing)
{
    if (relativeBearing) {
        event.sector = directionSector(*relativeBearing);
        event.relativeSector = true;
        event.clock = directionClock(*relativeBearing);
    } else if (bearing) {
        event.sector = directionSector(*bearing);
        event.relativeSector = false;
    }
}

SituationEvent objectEvent(SituationEventKind kind, const ObjectReport& object)
{
    SituationEvent event;
    event.kind = kind;
    event.level = object.level;
    event.stationId = object.stationId;
    event.stationType = object.stationType;
    event.distanceMeters = object.distanceMeters;
    event.timeToConflict = object.timeToConflict;
    event.yielding = object.yielding;
    applyDirection(event, object.relativeBearingDeg, object.bearingDeg);
    return event;
}

SituationEvent hazardEvent(SituationEventKind kind, const EventReport& hazard)
{
    SituationEvent event;
    event.kind = kind;
    event.stationId = hazard.originatingStationId;
    event.sequenceNumber = hazard.sequenceNumber;
    event.stationType = hazard.stationType;
    event.causeCode = hazard.causeCode;
    event.distanceMeters = hazard.distanceMeters;
    applyDirection(event, hazard.relativeBearingDeg, hazard.bearingDeg);
    return event;
}

} // namespace

const char* situationEventKey(SituationEventKind kind)
{
    switch (kind) {
        case SituationEventKind::warningStart: return "warning-start";
        case SituationEventKind::warningUpdate: return "warning-update";
        case SituationEventKind::warningEnd: return "warning-end";
        case SituationEventKind::emergencyStart: return "emergency-start";
        case SituationEventKind::emergencyEnd: return "emergency-end";
        case SituationEventKind::hazardStart: return "hazard-start";
        case SituationEventKind::hazardEnd: return "hazard-end";
        case SituationEventKind::signalChange: return "signal-change";
        case SituationEventKind::crossing: return "crossing";
        case SituationEventKind::wideOncoming: return "wide-oncoming";
    }
    return "unknown";
}

int directionSector(double bearingDeg)
{
    const double normalized = std::fmod(std::fmod(bearingDeg, 360.0) + 360.0, 360.0);
    return static_cast<int>(std::lround(normalized / 45.0)) % 8;
}

int directionClock(double relativeBearingDeg)
{
    const double normalized = std::fmod(std::fmod(relativeBearingDeg, 360.0) + 360.0, 360.0);
    const int hour = static_cast<int>(std::lround(normalized / 30.0)) % 12;
    return hour == 0 ? 12 : hour;
}

EventGenerator::EventGenerator(const EventGeneratorParameters& parameters) :
    parameters_(parameters)
{
}

std::vector<SituationEvent> EventGenerator::update(const SituationSnapshot& snapshot, TimePoint now)
{
    std::vector<SituationEvent> events;

    // --- Warnung: kritischstes Objekt (Tracker sortiert nach Stufe, dann Distanz) ---
    const ObjectReport* primary = nullptr;
    for (const auto& object : snapshot.objects) {
        if (object.level != ThreatLevel::none) {
            primary = &object;
            break;
        }
    }

    if (primary) {
        SituationEvent current = objectEvent(SituationEventKind::warningStart, *primary);
        if (!warning_) {
            events.push_back(current);
            warning_ = current;
            lastWarningEmission_ = now;
        } else {
            const bool majorChange = warning_->stationId != current.stationId || warning_->level != current.level
                || warning_->yielding != current.yielding;
            const double sinceLastEmission = std::chrono::duration<double>(now - lastWarningEmission_).count();
            const bool sectorChange = warning_->sector != current.sector && sinceLastEmission >= parameters_.minSectorUpdateSeconds;
            if (majorChange || sectorChange) {
                current.kind = SituationEventKind::warningUpdate;
                events.push_back(current);
                warning_ = current;
                lastWarningEmission_ = now;
            } else {
                // Sektor bleibt beim zuletzt gemeldeten Wert, Messwerte werden aktualisiert
                const std::optional<int> reportedSector = warning_->sector;
                const bool reportedRelative = warning_->relativeSector;
                warning_ = current;
                warning_->sector = reportedSector;
                warning_->relativeSector = reportedRelative;
            }
        }
    } else if (warning_) {
        SituationEvent ended = *warning_;
        ended.kind = SituationEventKind::warningEnd;
        ended.level = ThreatLevel::none;
        events.push_back(ended);
        warning_.reset();
    }

    // --- Einsatzfahrzeuge mit Blaulicht/Martinshorn ---
    std::set<std::uint32_t> currentEmergencies;
    std::vector<SituationEvent> currentEmergencyEvents;
    for (const auto& object : snapshot.objects) {
        if (!object.lightBarActive && !object.sirenActive) {
            continue;
        }
        currentEmergencies.insert(object.stationId);
        currentEmergencyEvents.push_back(objectEvent(SituationEventKind::emergencyStart, object));
        if (!emergencies_.contains(object.stationId)) {
            events.push_back(currentEmergencyEvents.back());
        }
    }
    for (const auto& previous : emergencyEvents_) {
        if (!currentEmergencies.contains(previous.stationId)) {
            SituationEvent ended = previous;
            ended.kind = SituationEventKind::emergencyEnd;
            events.push_back(ended);
        }
    }
    emergencies_ = std::move(currentEmergencies);
    emergencyEvents_ = std::move(currentEmergencyEvents);

    // --- DENM-Gefahrenmeldungen ---
    std::set<HazardKey> currentHazards;
    std::vector<SituationEvent> currentHazardEvents;
    for (const auto& hazard : snapshot.events) {
        const HazardKey key { hazard.originatingStationId, hazard.sequenceNumber };
        currentHazards.insert(key);
        currentHazardEvents.push_back(hazardEvent(SituationEventKind::hazardStart, hazard));
        if (!hazards_.contains(key)) {
            events.push_back(currentHazardEvents.back());
        }
    }
    for (const auto& previous : hazardEvents_) {
        if (!currentHazards.contains({ previous.stationId, previous.sequenceNumber })) {
            SituationEvent ended = previous;
            ended.kind = SituationEventKind::hazardEnd;
            events.push_back(ended);
        }
    }
    hazards_ = std::move(currentHazards);
    hazardEvents_ = std::move(currentHazardEvents);

    // --- Breites Fahrzeug kommt in der Einbahnstraße entgegen: nur der Hinweis, keine Entwarnung ---
    std::set<std::uint32_t> currentWideOncoming;
    for (const auto& object : snapshot.objects) {
        if (!object.wideOncoming) {
            continue;
        }
        currentWideOncoming.insert(object.stationId);
        if (!wideOncoming_.contains(object.stationId)) {
            SituationEvent event = objectEvent(SituationEventKind::wideOncoming, object);
            // Ein Hinweis, keine Warnung – die Stufe gehört zur Kollisionsbewertung
            event.level = ThreatLevel::none;
            event.timeToConflict.reset();
            event.yielding = false;
            event.widthMeters = object.widthMeters;
            events.push_back(event);
        }
    }
    wideOncoming_ = std::move(currentWideOncoming);

    return events;
}

std::vector<SituationEvent> EventGenerator::currentState() const
{
    std::vector<SituationEvent> events;
    if (warning_) {
        SituationEvent current = *warning_;
        current.kind = SituationEventKind::warningStart;
        events.push_back(current);
    }
    events.insert(events.end(), emergencyEvents_.begin(), emergencyEvents_.end());
    events.insert(events.end(), hazardEvents_.begin(), hazardEvents_.end());
    return events;
}

} // namespace citsbike
