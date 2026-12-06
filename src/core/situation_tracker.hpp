// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "collision_assessor.hpp"
#include "observations.hpp"
#include "traffic_light.hpp"
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace citsbike
{

using SteadyClock = std::chrono::steady_clock;
using TimePoint = SteadyClock::time_point;

enum class EgoSourceKind : int
{
    none = 0,
    gpsd,
    phone,
    fixed,
};

const char* egoSourceKey(EgoSourceKind source);

struct EgoState
{
    bool hasFix = false;
    GeoPosition position;
    double speedMps = 0.0;
    std::optional<double> headingDeg;
    // Drehrate, positiv = nach links; nur wenn die Quelle sie liefert (Smartphone mit Gyroskop)
    std::optional<double> yawRateDegPerSec;
    // Längsbeschleunigung, negativ = bremst; nur wenn die Quelle sie liefert (Smartphone mit Accelerometer)
    std::optional<double> accelerationMps2;
    // Zeitpunkt, zu dem die Position gültig war (für die Hochrechnung)
    std::optional<TimePoint> fixTime;
    EgoSourceKind source = EgoSourceKind::none;
    // Fest eingestellte Position vom Smartphone (Test), keine echte Messung
    bool simulated = false;
};

struct TrackerParameters
{
    double maxObjectAgeSeconds = 2.0;
    double holdTimeSeconds = 1.5;
    // Darunter gilt das Rad als stehend (GNSS-Kurs ist dann Rauschen)
    double egoMinSpeedMps = 0.8;
    double objectMaxRangeMeters = 300.0;
    double eventMaxRangeMeters = 2000.0;
    double eventMaxHoldSeconds = 600.0;
    // Ego-Position höchstens so weit in die Zukunft hochrechnen (bei ausbleibenden Fixes)
    double maxEgoExtrapolationSeconds = 2.0;
    /*
     * Parallelverkehr (gleiche oder entgegengesetzte Richtung, z.B. Überholer neben dem Radstreifen) warnt
     * nicht allein wegen des Abstands – GNSS kann den Seitenabstand ohnehin nicht auflösen. Gewarnt wird nur
     * bei einem Zeichen für eine Bahnänderung zum Rad hin: Blinker oder Drehung. 0 schaltet die Regel ab.
     */
    double parallelToleranceDeg = 20.0;
    // Ab dieser Gierrate gilt ein paralleles Fahrzeug als abbiegend
    double turningYawRateDegPerSec = 6.0;
    // Blinker zum Rad hin warnt bis zu diesem Abstand auch ohne vorausberechneten Konflikt
    double indicatorWarningDistanceMeters = 15.0;
    // Blinker/Licht kommen nicht in jeder CAM – letzten Stand so lange halten
    double lightsHoldSeconds = 2.0;
    /*
     * Bremsen und Beschleunigen fließen in die Vorausberechnung ein. Beschleunigen zählt sofort (es macht die
     * Lage gefährlicher), Bremsen erst, wenn es so lange anhält – einzelne Werte in echten CAMs schwanken.
     * Käme ein bremsendes Fahrzeug rechtzeitig zum Stehen, gibt es statt der Warnung nur den Hinweis
     * "Aufmerksamkeit" (Stufe caution mit yielding): Der Fahrer könnte die Bremse wieder lösen.
     */
    double brakingThresholdMps2 = 0.5;
    double brakingConfirmSeconds = 0.5;
    // Gemeldete Beschleunigungen jenseits davon sind Messfehler
    double maxAccelerationMps2 = 4.0;
    double maxDecelerationMps2 = 9.0;
    // Darunter steht ein Fahrzeug, das für das Rad gebremst hat, noch
    double standingSpeedMps = 0.5;
    /*
     * "Stünde rechtzeitig" heißt: Das Fahrzeug steht, bevor es dem Rad am nächsten kommt, und bleibt ihm dabei
     * mindestens so fern. Wer an einer Haltlinie stoppt, steht oft nur wenige Meter neben dem Weg des Rads –
     * also innerhalb der Abstände, die sonst eine Warnung auslösen.
     */
    double yieldClearanceMeters = 1.5;
    // Radweg neben der Fahrbahn: Fahrzeuge bis zu diesem Kursunterschied gelten als "in gleicher Richtung"
    double cycleTrackSameDirectionDeg = 60.0;
    // Vorhersage entlang der Karte (Kreisverkehr) nur für Fahrzeuge, die mindestens so schnell fahren
    double pathPredictionMinSpeedMps = 1.0;
    /*
     * Eine begonnene Warnung bleibt als "Vorsicht" bestehen, solange das Fahrzeug innerhalb dieser Entfernung ist
     * und mindestens so schnell näher kommt (mit kurzer Nachlaufzeit gegen Messrauschen).
     */
    double stickyRangeMeters = 40.0;
    double closingSpeedMps = 0.3;
    double closingHoldSeconds = 0.6;
    /*
     * Eigene Längsbeschleunigung (Accelerometer des Smartphones). Beschleunigen zählt, sobald es die Lage gefährlicher
     * macht. Bremsen darf nur eine neue Warnung verhindern: Eine laufende Warnung und jede "Gefahr" bleiben – wer
     * bremst, hat die Lage vielleicht erkannt, aber noch nicht entschärft.
     */
    double egoAccelerationThresholdMps2 = 0.5;
    double egoBrakingThresholdMps2 = 1.0;
    // Aus dem Stand (zu langsam für egoMoving): ab dieser Beschleunigung fährt das Rad an, z.B. bei Grün
    double egoStartAccelerationMps2 = 0.5;
    // Gemeldete Werte jenseits davon werden begrenzt
    double egoMaxAccelerationMps2 = 3.0;
    double egoMaxDecelerationMps2 = 7.0;
    /*
     * Hinweis "breites Fahrzeug kommt entgegen": Das Rad fährt gegen die Richtung einer Einbahnstraße, ein
     * Fahrzeug kommt ihm auf derselben Straße entgegen und meldet selbst (nicht nur per Vorgabe) mindestens
     * diese Breite. Die CAM-Breite zählt ohne Außenspiegel.
     */
    double wideVehicleMinWidthMeters = 2.1;
    // "Entgegen": Kurs höchstens so weit von der Gegenrichtung entfernt, Fahrzeug höchstens so weit seitlich voraus
    double wideOncomingHeadingToleranceDeg = 30.0;
    double wideOncomingAheadDeg = 45.0;
    double wideOncomingRangeMeters = 100.0;
    // Langsamer gilt das Fahrzeug als stehend (Kurs ist dann nicht verlässlich)
    double wideOncomingMinSpeedMps = 1.0;
};

struct ObjectReport
{
    std::uint32_t stationId = 0;
    StationType stationType = StationType::unknown;
    GeoPosition position;
    std::optional<double> headingDeg;
    std::optional<double> speedMps;
    double ageSeconds = 0.0;
    std::optional<double> distanceMeters;
    std::optional<double> bearingDeg;
    std::optional<double> relativeBearingDeg;
    ThreatLevel level = ThreatLevel::none;
    std::optional<double> timeToConflict;
    std::optional<double> closestDistance;
    bool lightBarActive = false;
    bool sirenActive = false;
    std::optional<double> accelerationMps2;
    bool brakePedal = false;
    bool gasPedal = false;
    bool reversing = false;
    bool leftIndicator = false;
    bool rightIndicator = false;
    // Das Fahrzeug bremst so, dass es rechtzeitig stünde (oder steht schon): Hinweis statt Alarm
    bool yielding = false;
    // Maße nur, wenn das Fahrzeug sie selbst meldet (keine Vorgabewerte)
    std::optional<double> lengthMeters;
    std::optional<double> widthMeters;
    // Breites Fahrzeug kommt dem Rad in der Einbahnstraße entgegen (siehe TrackerParameters)
    bool wideOncoming = false;
    /*
     * Der Weg, den die Bewertung dem Fahrzeug zugetraut hat, als Versatz in Metern ab seiner Position
     * (Ost/Nord, erster Punkt also 0/0). Nur gefüllt, wenn die Karte den Weg kennt (PathPredictor) und das
     * Fahrzeug warnt – nur dort zeigt ihn das Lagebild, und nur so bleibt die Nachricht klein.
     */
    std::vector<LocalPoint> predictedPath;
};

struct EventReport
{
    std::uint32_t originatingStationId = 0;
    std::uint16_t sequenceNumber = 0;
    StationType stationType = StationType::unknown;
    std::optional<int> causeCode;
    std::optional<int> subCauseCode;
    GeoPosition position;
    double ageSeconds = 0.0;
    std::optional<double> distanceMeters;
    std::optional<double> bearingDeg;
    std::optional<double> relativeBearingDeg;
};

struct SituationSnapshot
{
    EgoState ego;
    bool egoMoving = false;
    ThreatLevel highestLevel = ThreatLevel::none;
    std::vector<ObjectReport> objects;
    std::vector<EventReport> events;
    // Laut Karte auf einem baulich getrennten Radweg (nur mit Karte und als Radfahrer)
    bool egoOnCycleTrack = false;
    // Laut Karte gegen die Richtung einer Einbahnstraße unterwegs (nur mit Karte und als Radfahrer)
    bool egoAgainstOneway = false;
    // Ampel der aktuellen Zufahrt (füllt der TrafficLightTracker)
    std::optional<TrafficLightReport> trafficLight;
    // Alle Zufahrten und Furten der nächsten Kreuzung (füllt der TrafficLightTracker)
    std::optional<JunctionReport> junction;
};

/**
 * Hält die zuletzt empfangenen CAMs/DENMs und bewertet sie gegen den Ego-Zustand
 */
/**
 * Auskunft, ob sich zwei Wege auf verschiedenen Ebenen kreuzen (Brücke, Unterführung) – kommt aus der Straßenkarte
 */
class GradeSeparationCheck
{
public:
    /**
     * @return true nur, wenn sicher ist, dass sich die Wege nicht auf derselben Ebene treffen
     */
    virtual bool gradeSeparated(const GeoPosition& ego, double egoHeadingDeg,
                                const GeoPosition& object, double objectHeadingDeg) = 0;

    virtual ~GradeSeparationCheck() = default;
};

/**
 * Auskunft, auf welcher Ebene der Karte ein Punkt liegt (Brücke, Tunnel, ebenerdig).
 *
 * Für die Ampeln: Eine Kreuzung auf der Brücke über dem eigenen Radweg ist nicht die eigene. Die
 * Frage ist eine andere als bei GradeSeparationCheck – dort kreuzen sich zwei Wege, hier liegen sie
 * übereinander, ohne sich je zu treffen.
 */
class RoadLevelCheck
{
public:
    /**
     * @return Ebene laut Karte, nullopt wenn der Punkt keinem Weg zuzuordnen ist
     */
    virtual std::optional<int> levelAt(const GeoPosition& position, double headingDeg) = 0;

    /**
     * Ebene der nächstgelegenen in der Karte eingetragenen Ampel. Verlässlicher als levelAt() für
     * eine Kreuzung: Ampeln stehen genau dort, wo die Kreuzung ist, während ihr Referenzpunkt
     * zwischen den Fahrbahnen liegen kann.
     *
     * @return nullopt, wenn die Karte keine Ampeln führt oder keine in Reichweite liegt
     */
    virtual std::optional<int> signalLevelNear(const GeoPosition& position, double radiusMeters) = 0;

    virtual ~RoadLevelCheck() = default;
};

/**
 * Auskunft aus der Straßenkarte, ob das Rad auf einem baulich getrennten Radweg fährt und ein Fahrzeug
 * daneben auf der Fahrbahn bleibt
 */
class CycleTrackCheck
{
public:
    /**
     * @return true, wenn das Rad laut Karte auf einem Radweg neben oder abseits der Fahrbahn unterwegs ist
     */
    virtual bool onCycleTrack(const GeoPosition& ego, double egoHeadingDeg) = 0;

    /**
     * @return true, wenn das Rad auf einem Radweg neben der Fahrbahn fährt und das Fahrzeug dieser Fahrbahn folgt,
     *         ohne den Radweg zu kreuzen. Im Zweifel false.
     */
    virtual bool passesOnCarriageway(const GeoPosition& ego, double egoHeadingDeg,
                                     const GeoPosition& object, double objectHeadingDeg) = 0;

    virtual ~CycleTrackCheck() = default;
};

/**
 * Auskunft aus der Straßenkarte über Einbahnstraßen, die das Rad in Gegenrichtung befährt
 */
class ContraflowCheck
{
public:
    /**
     * @return true, wenn das Rad eindeutig auf einer Einbahnstraße liegt und gegen deren Richtung fährt
     */
    virtual bool againstOneway(const GeoPosition& ego, double egoHeadingDeg) = 0;

    /**
     * @return true, wenn das Rad gegen eine Einbahnstraße fährt und das Fahrzeug voraus auf derselben
     *         Einbahnstraße in deren Richtung unterwegs ist. Im Zweifel false.
     */
    virtual bool oncomingOnSameOneway(const GeoPosition& ego, double egoHeadingDeg,
                                      const GeoPosition& object, double objectHeadingDeg) = 0;

    virtual ~ContraflowCheck() = default;
};

/**
 * Vorhersage des Wegs eines Fahrzeugs aus der Straßenkarte, wo die momentane Drehrate nichts taugt
 */
class PathPredictor
{
public:
    /**
     * @return Weg ab der Position des Fahrzeugs entlang der Straße, oder nullopt, wenn die Karte dort nichts
     *         Besseres weiß als die Vorausberechnung aus Tempo und Drehrate (also fast überall).
     *         Im Kreisverkehr: ohne Blinker rechts der Ring, mit Blinker die nächste Ausfahrt.
     */
    virtual std::optional<std::vector<GeoPosition>> predictedPath(const GeoPosition& position, double headingDeg,
                                                                  bool leftIndicator, bool rightIndicator,
                                                                  double lengthMeters) = 0;

    virtual ~PathPredictor() = default;
};

class SituationTracker
{
public:
    SituationTracker(const TrackerParameters& trackerParameters, const CollisionParameters& collisionParameters);

    /**
     * Fahrzeuge, deren Weg den eigenen auf einer anderen Ebene kreuzt, lösen keine Warnung aus.
     * nullptr (Standard): keine Karte, alles wird wie auf einer Ebene bewertet.
     */
    void setGradeSeparationCheck(GradeSeparationCheck* check) { gradeSeparation_ = check; }

    /**
     * Auf einem Radweg neben der Fahrbahn lösen Fahrzeuge, die in gleicher Richtung auf der Fahrbahn fahren und
     * nicht blinken, keine Warnung aus. nullptr (Standard): keine Karte, oder nicht als Radfahrer unterwegs.
     */
    void setCycleTrackCheck(CycleTrackCheck* check) { cycleTrack_ = check; }

    /**
     * Fahrzeuge in einem Kreisverkehr werden entlang der Karte vorausberechnet. nullptr (Standard): keine Karte.
     */
    void setPathPredictor(PathPredictor* predictor) { pathPredictor_ = predictor; }

    /**
     * Fährt das Rad gegen eine Einbahnstraße, werden breite entgegenkommende Fahrzeuge gekennzeichnet.
     * nullptr (Standard): keine Karte, oder nicht als Radfahrer unterwegs.
     */
    void setContraflowCheck(ContraflowCheck* check) { contraflow_ = check; }

    /**
     * @param observation dekodierte CAM
     * @param receptionTime Empfangszeitpunkt
     * @param latencySeconds bekannte Latenz seit Generierung (0, wenn unbekannt)
     */
    void updateCam(const CamObservation& observation, TimePoint receptionTime, double latencySeconds = 0.0);

    void updateDenm(const DenmObservation& observation, TimePoint receptionTime);

    SituationSnapshot evaluate(const EgoState& ego, TimePoint now);

    std::size_t trackedObjectCount() const { return objects_.size(); }
    std::size_t trackedEventCount() const { return events_.size(); }

private:
    struct TrackedObject
    {
        CamObservation observation;
        TimePoint receptionTime;
        double latencySeconds = 0.0;
        ThreatLevel heldLevel = ThreatLevel::none;
        TimePoint heldUntil;
        // Letzter Stand aus einer CAM mit Low-Frequency-Container
        std::optional<ExteriorLights> lights;
        TimePoint lightsTime;
        // Seit wann das Fahrzeug ununterbrochen bremst
        std::optional<TimePoint> brakingSince;
        // Hat für das Rad gebremst; gilt weiter, solange es steht
        bool yielding = false;
        // Abstand bei der letzten Bewertung und bis wann das Fahrzeug als "kommt näher" gilt
        double lastDistance = 0.0;
        std::optional<TimePoint> lastDistanceTime;
        TimePoint closingUntil;
        // Als breites entgegenkommendes Fahrzeug erkannt; gilt, solange es weiter entgegenkommt
        bool wideOncoming = false;
    };

    struct TrackedEvent
    {
        DenmObservation observation;
        TimePoint receptionTime;
    };

    using EventKey = std::pair<std::uint32_t, std::uint16_t>;

    void expire(TimePoint now);
    ThreatLevel applyParallelTrafficRule(const CollisionAssessment& assessment, const EgoState& ego, const ObjectState& object,
                                         const CamObservation& observation, const ObjectReport& report) const;
    CollisionAssessment assessWithAcceleration(TrackedObject& tracked, const MotionState& ego, const ObjectState& object,
                                               const std::vector<LocalPoint>& path, TimePoint now, bool& yielding);
    CollisionAssessment assessWithEgoAcceleration(TrackedObject& tracked, const MotionState& ego, double egoAccelerationMps2,
                                                  const ObjectState& object, const std::vector<LocalPoint>& path, TimePoint now,
                                                  bool& yielding);
    ObjectReport evaluateObject(TrackedObject& tracked, const EgoState& ego, bool egoMoving,
                                const LocalProjection* projection, TimePoint now);
    bool isWideOncoming(const TrackedObject& tracked, const EgoState& ego, const ObjectReport& report, double objectHeadingDeg,
                        double objectSpeedMps) const;

    TrackerParameters parameters_;
    CollisionAssessor assessor_;
    GradeSeparationCheck* gradeSeparation_ = nullptr;
    PathPredictor* pathPredictor_ = nullptr;
    CycleTrackCheck* cycleTrack_ = nullptr;
    ContraflowCheck* contraflow_ = nullptr;
    // Ergebnisse für die laufende Auswertung
    bool egoOnCycleTrack_ = false;
    bool egoAgainstOneway_ = false;
    std::map<std::uint32_t, TrackedObject> objects_;
    std::map<EventKey, TrackedEvent> events_;
};

} // namespace citsbike
