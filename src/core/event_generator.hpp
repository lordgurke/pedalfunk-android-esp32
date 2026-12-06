// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "situation_tracker.hpp"
#include <cstdint>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace citsbike
{

enum class SituationEventKind : int
{
    warningStart,
    warningUpdate,
    warningEnd,
    emergencyStart,
    emergencyEnd,
    hazardStart,
    hazardEnd,
    // Ein Signal der eigenen Zufahrt wechselt gleich (SignalAnnouncer); kein Start/Ende, nur die Ansage
    signalChange,
    // Die eigene Ampel ist auf Grün gesprungen, auf dem eigenen Weg hat aber noch jemand Grün (CrossingAnnouncer)
    crossing,
    // In der Einbahnstraße kommt ein breites Fahrzeug entgegen; einmal je Fahrzeug, kein Ende
    wideOncoming,
};

const char* situationEventKey(SituationEventKind kind);

/**
 * Änderung der Lage – Grundlage für Sprachausgabe/Vibration auf dem Smartphone
 */
struct SituationEvent
{
    SituationEventKind kind = SituationEventKind::warningStart;
    ThreatLevel level = ThreatLevel::none;
    std::uint32_t stationId = 0;
    std::uint16_t sequenceNumber = 0;
    StationType stationType = StationType::unknown;
    std::optional<int> causeCode;
    std::optional<double> distanceMeters;
    std::optional<double> timeToConflict;
    // Richtungssektor 0..7 (0 = vorn bzw. Nord, im Uhrzeigersinn), nullopt wenn unbekannt
    std::optional<int> sector;
    // true: Sektor relativ zur Fahrtrichtung, false: absolut (Nord)
    bool relativeSector = false;
    // Richtung als Uhrzeit 1..12 (12 = vorn), nur relativ zur Fahrtrichtung
    std::optional<int> clock;
    // Das Fahrzeug trifft an der nächsten Einmündung (1) bzw. Kreuzung (2) voraus auf die eigene Straße.
    // Nur mit Straßenkarte und nur, wenn die Zuordnung eindeutig ist (JunctionAdvisor).
    std::optional<int> junction;
    // Das Fahrzeug bremst für das Rad (oder steht schon): Hinweis "Aufmerksamkeit" statt Warnung
    bool yielding = false;
    // Nur signalChange: wohin es wechselt (true = Grün), in wie vielen Sekunden und für welche Fahrtrichtungen
    // (Bitmaske aus maneuverBit(); 0 = für alle Richtungen der Zufahrt)
    bool signalToGreen = false;
    std::optional<double> signalSeconds;
    unsigned signalManeuvers = 0;
    // Nur crossing: wer kreuzt. Die betroffenen Fahrtrichtungen stehen in signalManeuvers (0 = alle der Zufahrt).
    bool crossingPedestrians = false;
    // Nur wideOncoming: gemeldete Breite des Fahrzeugs
    std::optional<double> widthMeters;
};

struct EventGeneratorParameters
{
    // Reine Richtungswechsel (gleiches Objekt, gleiche Stufe) höchstens so oft melden
    double minSectorUpdateSeconds = 2.0;
};

/**
 * Erzeugt aus aufeinanderfolgenden Lagebildern nur die Änderungen.
 *
 * Warnungen beziehen sich auf das kritischste Objekt. Wechsel von Stufe oder Objekt
 * werden sofort gemeldet, reine Richtungswechsel gedrosselt (sonst plappert die
 * Sprachausgabe beim Vorbeifahren). Die Hysterese der Stufen macht der SituationTracker.
 */
class EventGenerator
{
public:
    explicit EventGenerator(const EventGeneratorParameters& parameters = {});

    std::vector<SituationEvent> update(const SituationSnapshot& snapshot, TimePoint now);

    /**
     * Aktueller Zustand als Start-Events, z.B. für einen neu verbundenen Client
     */
    std::vector<SituationEvent> currentState() const;

private:
    using HazardKey = std::pair<std::uint32_t, std::uint16_t>;

    EventGeneratorParameters parameters_;
    std::optional<SituationEvent> warning_;
    TimePoint lastWarningEmission_;
    std::set<std::uint32_t> emergencies_;
    std::vector<SituationEvent> emergencyEvents_;
    std::set<HazardKey> hazards_;
    std::vector<SituationEvent> hazardEvents_;
    // Breite Fahrzeuge, die gerade entgegenkommen und schon gemeldet sind
    std::set<std::uint32_t> wideOncoming_;
};

/**
 * @return Sektor 0..7 aus einer Peilung (0 = vorn/Nord, im Uhrzeigersinn)
 */
int directionSector(double bearingDeg);

/**
 * @return Stunde 1..12 aus einer Peilung relativ zur Fahrtrichtung (12 = vorn, 3 = rechts)
 */
int directionClock(double relativeBearingDeg);

} // namespace citsbike
