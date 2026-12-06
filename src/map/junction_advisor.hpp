// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "road_map.hpp"
#include "situation_tracker.hpp"
#include <optional>
#include <string_view>
#include <vector>

namespace citsbike
{

/**
 * Wo ein warnendes Fahrzeug auf die eigene Straße trifft. Werte gehen unverändert durchs Protokoll.
 */
enum class JunctionKind : int
{
    // Seitenstraße endet an der eigenen Straße
    merge = 1,
    // Die andere Straße führt über die eigene hinweg weiter
    crossing = 2,
};

std::string_view junctionKindKey(JunctionKind kind);

/**
 * Was die Karte zu einer Position mit Fahrtrichtung sagt – für Diagnose und Auswertung aufgezeichneter Fahrten
 */
struct MapPositionInfo
{
    // Einem Weg der Karte zugeordnet (wie das Rad bei der Ebenen-Prüfung: auch Rad- und Feldwege)
    bool matched = false;
    int kind = 0;
    int layer = 0;
    // Wege verschiedener Ebenen liegen in gleicher Richtung übereinander: Die Ebene ist nicht eindeutig
    bool layerAmbiguous = false;
    // Ein anderer Weg quert hier auf höherer bzw. tieferer Ebene, also schräg zur Fahrtrichtung:
    // Man fährt unter einer Brücke durch bzw. über einen Weg hinweg, auch wenn der eigene Weg ebenerdig bleibt.
    // Wege gleicher Richtung (Hochstraße, Rampe daneben) zählen nicht – die meldet layerAmbiguous
    bool layerAbove = false;
    bool layerBelow = false;
    bool roundabout = false;
    double distanceMeters = 0.0;
    // Auf einem baulich getrennten Radweg; separateCycleway: als eigener Weg der Karte
    bool cycleTrack = false;
    bool separateCycleway = false;
};

struct JunctionParameters
{
    // Zuordnung zur Straße: höchstens so weit entfernt und so schräg zur Fahrtrichtung
    double egoMatchMeters = 15.0;
    double objectMatchMeters = 12.0;
    double matchAngleDeg = 30.0;
    // So weit voraus werden die Wege verfolgt
    double egoLookAheadMeters = 120.0;
    double objectLookAheadMeters = 150.0;
    // Zwei Straßen treffen sich, wenn sie sich so nahe kommen
    double touchMeters = 2.5;
    // Erst ab hier zählt eine Einmündung als "voraus"
    double minimumAheadMeters = 5.0;
    // An einem Straßenende geht es auf dem Linienzug weiter, der höchstens so stark abknickt
    double continuationAngleDeg = 40.0;
    // Führt die andere Straße mindestens so weit über die eigene hinaus, ist es eine Kreuzung
    double crossingBeyondMeters = 10.0;
    // Einmündungen, die so dicht davor liegen, gehören zur selben Kreuzung
    // (getrennte Fahrbahnen einer Hauptstraße liegen als zwei Linien wenige Meter nebeneinander)
    double sameJunctionMeters = 25.0;
    // Ebenen-Prüfung: so weit zurück zählt eine Kreuzung noch (man steht gerade auf der Brücke)
    double lookBehindMeters = 25.0;
    // Kreisverkehr: Eine Ausfahrt beginnt höchstens so weit neben dem Ring (die Karte ist auf 1,5 m vereinfacht)
    double exitTouchMeters = 2.5;
    // Radweg als eigener Weg der Karte: Das Rad liegt höchstens so weit daneben
    double cyclewayMatchMeters = 8.0;
    // Radweg als Eigenschaft der Straße: Das Rad fährt mindestens so weit rechts der Straßenmitte …
    double cycleTrackOffsetMeters = 3.5;
    // … und die Straße, neben der ein Radweg verläuft, liegt höchstens so weit entfernt
    double cycleTrackRoadMeters = 25.0;
    // So weit voraus darf der eigene Radweg die Fahrbahn nicht kreuzen
    double cycleTrackLookAheadMeters = 60.0;
};

/**
 * Stellt mit der Straßenkarte fest, ob ein Fahrzeug an der nächsten Einmündung oder Kreuzung voraus
 * auf die eigene Straße trifft – für den Zusatz "an der nächsten Einmündung" in der Warnung.
 *
 * Die Aussage kommt nur, wenn sie eindeutig ist: Rad und Fahrzeug liegen jeweils klar auf einer Straße
 * (nicht derselben), der Weg des Fahrzeugs trifft den eigenen Weg voraus, und davor liegt auf dem eigenen
 * Weg keine andere Einmündung. GNSS-Fehler von einigen Metern machen jede Zuordnung unsicher – im Zweifel
 * gibt es keinen Zusatz.
 */
class JunctionAdvisor : public GradeSeparationCheck, public RoadLevelCheck, public PathPredictor,
                        public CycleTrackCheck, public ContraflowCheck
{
public:
    explicit JunctionAdvisor(RoadTileSource& source, const JunctionParameters& parameters = {});

    /**
     * @param egoHeadingDeg/objectHeadingDeg Fahrtrichtungen im Uhrzeigersinn ab Nord
     * @return Art des Zusammentreffens an der nächsten Einmündung voraus, sonst nullopt
     */
    std::optional<JunctionKind> assess(const GeoPosition& ego, double egoHeadingDeg,
                                       const GeoPosition& object, double objectHeadingDeg);

    /**
     * Kreuzt der Weg des Fahrzeugs den eigenen auf einer anderen Ebene (Brücke, Unterführung, Tunnel)?
     *
     * Ja nur, wenn beide eindeutig auf einem Weg der Karte liegen, sich die beiden Wege im verfolgten Bereich
     * kreuzen und die Karte dort verschiedene Ebenen nennt. Liegen an der eigenen Position oder der des
     * Fahrzeugs Wege verschiedener Ebenen übereinander (Hochstraße über einer Straße gleicher Richtung),
     * ist die Zuordnung nicht eindeutig – dann nein. Für das Rad zählen auch Rad- und Feldwege.
     */
    bool gradeSeparated(const GeoPosition& ego, double egoHeadingDeg,
                        const GeoPosition& object, double objectHeadingDeg) override;

    /**
     * Weg eines Fahrzeugs im Kreisverkehr: ohne Blinker rechts bleibt es im Ring, mit Blinker rechts nimmt es
     * die nächste Ausfahrt. Auch für Fahrzeuge auf einer Zufahrt, die innerhalb der Vorausschau am Ring endet.
     * Sonst (und auf älteren Karten ohne das Kennzeichen) nullopt.
     *
     * Beide Blinker zugleich sind der Warnblinker und keine Abbiegeabsicht.
     */
    std::optional<std::vector<GeoPosition>> predictedPath(const GeoPosition& position, double headingDeg,
                                                          bool leftIndicator, bool rightIndicator,
                                                          double lengthMeters) override;

    /**
     * Fährt das Rad auf einem baulich getrennten Radweg? Entweder liegt es auf einem eigenen Radweg der Karte
     * (näher als an der nächsten Straße), oder die Straße hat auf seiner Seite einen Radweg und es fährt
     * deutlich rechts der Straßenmitte. Die Position ist nur auf einige Meter genau – im Zweifel nein.
     */
    bool onCycleTrack(const GeoPosition& ego, double egoHeadingDeg) override;

    /**
     * Folgt das Fahrzeug der Fahrbahn, neben der das Rad auf dem Radweg fährt? Ja nur, wenn es eindeutig auf
     * dieser Straße liegt (davor, daneben oder dahinter), sie kein Kreisverkehr ist und der Radweg die Fahrbahn
     * auf dem betrachteten Stück nicht kreuzt.
     */
    bool passesOnCarriageway(const GeoPosition& ego, double egoHeadingDeg,
                             const GeoPosition& object, double objectHeadingDeg) override;

    /**
     * Fährt das Rad auf einer Straße (kein Rad- oder Feldweg) gegen deren Einbahnrichtung? Kreisverkehre
     * zählen nicht – dort fährt niemand regulär entgegen.
     */
    bool againstOneway(const GeoPosition& ego, double egoHeadingDeg) override;

    /**
     * Kommt das Fahrzeug dem Rad auf derselben Einbahnstraße entgegen? Ja nur, wenn das Rad gegen die
     * Einbahnrichtung fährt, das Fahrzeug eindeutig auf einer Einbahnstraße in deren Richtung liegt und
     * diese auf dem verfolgten Weg des Rads voraus liegt.
     */
    bool oncomingOnSameOneway(const GeoPosition& ego, double egoHeadingDeg,
                              const GeoPosition& object, double objectHeadingDeg) override;

    /**
     * Zuordnung einer Position zur Karte mit denselben Regeln wie im Fahrbetrieb
     */
    MapPositionInfo describe(const GeoPosition& position, double headingDeg);

    /**
     * Ebene des Weges an dieser Stelle. Anders als gradeSeparated() wird hier nicht verlangt, dass
     * sich zwei Wege treffen – unter einer Brücke laufen sie parallel.
     *
     * @return nullopt, wenn der Punkt keinem Weg zuzuordnen ist
     */
    std::optional<int> levelAt(const GeoPosition& position, double headingDeg) override;

    /**
     * Ebene der Ampeln, die in der Karte um diese Stelle eingetragen sind – damit lässt sich eine
     * Kreuzung einordnen, ohne ihren Referenzpunkt einem Weg zuordnen zu müssen (der liegt oft
     * zwischen den Fahrbahnen). Es gilt die Ebene der nächstgelegenen Ampel.
     *
     * @return nullopt, wenn die Karte keine Ampeln führt oder keine in Reichweite ist
     */
    std::optional<int> signalLevelNear(const GeoPosition& position, double radiusMeters) override;

    /**
     * Warum die letzte Auswertung keinen Zusatz ergab (für die Diagnose), leer nach einem Treffer
     */
    std::string_view lastReason() const { return reason_; }

private:
    struct Match
    {
        const RoadLine* line = nullptr;
        std::size_t segment = 0;
        // Fußpunkt auf der Straße
        MapPoint point;
        // true: Fahrt in Richtung aufsteigender Punktindizes
        bool forward = true;
    };

    struct Path
    {
        std::vector<MapPoint> points;
        std::vector<const RoadLine*> lines;
        // Je Punkt der Linienzug, auf dem der Abschnitt bis zu diesem Punkt liegt
        std::vector<const RoadLine*> pointLines;
    };

    struct CycleTrackPosition
    {
        // Straße, neben der der Radweg verläuft (fehlt bei einem Radweg abseits jeder Straße)
        std::optional<Match> road;
        // Eigener Radweg der Karte, auf dem das Rad liegt (fehlt, wenn der Radweg nur Eigenschaft der Straße ist)
        std::optional<Match> cycleway;
    };

    std::optional<CycleTrackPosition> locateOnCycleTrack(const std::vector<const RoadLine*>& lines, const MapPoint& ego,
                                                         double headingDeg, double unitsPerMeter) const;
    std::vector<const RoadLine*> collectLines(const MapPoint& center, double radiusUnits, int maximumKind);
    std::optional<Match> match(const std::vector<const RoadLine*>& lines, const MapPoint& point, double headingDeg,
                               double maximumMeters, double unitsPerMeter, int maximumKind) const;
    bool layerAmbiguous(const std::vector<const RoadLine*>& lines, const MapPoint& point, double headingDeg,
                        double maximumMeters, double unitsPerMeter, int maximumKind, int layer) const;
    void crossingLayers(const std::vector<const RoadLine*>& lines, const MapPoint& point, double headingDeg, double maximumMeters,
                        double unitsPerMeter, int layer, bool& above, bool& below) const;
    Path followBothWays(const std::vector<const RoadLine*>& lines, const Match& start, double aheadUnits,
                        double behindUnits, double unitsPerMeter) const;
    Path follow(const std::vector<const RoadLine*>& lines, const Match& start, double lengthUnits, double unitsPerMeter) const;

    RoadTileSource& source_;
    JunctionParameters parameters_;
    std::string_view reason_;
    // Hält die Kacheln der laufenden Auswertung am Leben (die Linien werden per Zeiger benutzt)
    std::vector<std::shared_ptr<const RoadTile>> tiles_;
};

} // namespace citsbike
