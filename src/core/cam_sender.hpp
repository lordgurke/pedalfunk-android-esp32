// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "cam_state.hpp"
#include "ego_report.hpp"
#include <chrono>
#include <cstdint>
#include <optional>

namespace citsbike
{

// Dieselben Aliase wie in situation_tracker.hpp; hier wiederholt, damit diese Komponente
// nicht den ganzen Tracker einbinden muss
using SteadyClock = std::chrono::steady_clock;
using TimePoint = SteadyClock::time_point;

/**
 * Wann eine CAM entsteht: Regeln aus EN 302 637-2, Abschnitt 6.1.3, dazu eine Güteschwelle
 * für die eigene Position.
 */
struct CamSenderLimits
{
    /*
     * Güte der eigenen Position. Strenger als EgoReportLimits, weil diese Werte nach außen gehen:
     * Eine Position, auf die sich niemand verlassen kann, ist schlechter als keine.
     */
    double maxAgeSeconds = 1.0;
    double maxAccuracyMeters = 10.0;
    // Darunter ist der GNSS-Kurs Rauschen (wie TrackerParameters::egoMinSpeedMps)
    double minSpeedForHeadingMps = 0.8;

    // T_GenCam_Min der Norm
    std::chrono::milliseconds minimumInterval { 100 };
    /*
     * T_GenCam_Max der Norm ist 1 s. Hier steht ein kleinerer Wert, weil das Smartphone die Standorte
     * mit 985 bis 1000 ms Abstand liefert: Mit genau 1000 ms griff der Zeitablauf bei einem
     * Abstand von 985 ms nicht, und die Lücke wurde fast 2 s lang (Befund in docs/senden.md).
     * Häufiger zu senden ist erlaubt, die Obergrenze zu reißen nicht.
     */
    std::chrono::milliseconds maximumInterval { 900 };
    // Auslöser: eine dieser Änderungen seit der letzten CAM
    double positionDeltaMeters = 4.0;
    double headingDeltaDeg = 4.0;
    double speedDeltaMps = 0.5;
};

/**
 * Warum gerade keine CAM entstanden ist – für die Anzeige und die Fehlersuche
 */
enum class CamSuppression : int
{
    none = 0,
    noFix,
    positionTooOld,
    positionTooCoarse,
    speedImplausible,
    tooSoon,
    noChange,
};

const char* camSuppressionKey(CamSuppression suppression);

/**
 * Was die CAM ausgelöst hat. Die Verteilung über eine Fahrt zeigt, ob die Regeln greifen:
 * Bei gleichmäßiger Fahrt überwiegt `position`, im Stand `elapsed`.
 */
enum class CamTrigger : int
{
    // noch keine CAM entstanden
    none = 0,
    first,
    // T_GenCam_Max abgelaufen, ohne dass sich etwas geändert hat
    elapsed,
    position,
    heading,
    speed,
    // der Kurs ist verlässlich geworden oder war es nicht mehr
    headingAvailability,
};

const char* camTriggerKey(CamTrigger trigger);

/**
 * Zählt über eine ganze Fahrt mit, wie oft gesendet wurde und warum – bzw. warum nicht
 */
struct CamSenderStatistics
{
    std::uint64_t sent = 0;
    std::uint64_t byFirst = 0;
    std::uint64_t byElapsed = 0;
    std::uint64_t byPosition = 0;
    std::uint64_t byHeading = 0;
    std::uint64_t bySpeed = 0;
    std::uint64_t byHeadingAvailability = 0;

    std::uint64_t suppressedTooOld = 0;
    std::uint64_t suppressedTooCoarse = 0;
    std::uint64_t suppressedImplausible = 0;
    std::uint64_t suppressedTooSoon = 0;
    std::uint64_t suppressedNoChange = 0;

    std::uint64_t suppressed() const
    {
        return suppressedTooOld + suppressedTooCoarse + suppressedImplausible + suppressedTooSoon
            + suppressedNoChange;
    }
};

/**
 * Erzeugt aus den eigenen Positionsmeldungen den Inhalt der CAMs, die gesendet werden sollen.
 *
 * Kennt weder ASN.1 noch Funk: Was hier herauskommt, kodiert cam_encoder und verschickt
 * its_transmitter. Die Entscheidung "jetzt senden" fällt allein hier.
 */
class CamSender
{
public:
    explicit CamSender(std::uint32_t stationId, StationType stationType = StationType::cyclist,
                       const CamSenderLimits& limits = {});

    /**
     * @param report aktuelle eigene Position
     * @param now monotone Zeit des Aufrufs
     * @return der Inhalt der zu sendenden CAM, oder nullopt wenn gerade keine fällig ist
     */
    std::optional<CamState> update(const EgoReport& report, TimePoint now);

    CamSuppression lastSuppression() const { return suppression_; }
    CamTrigger lastTrigger() const { return trigger_; }
    std::uint64_t sentCount() const { return statistics_.sent; }
    const CamSenderStatistics& statistics() const { return statistics_; }
    std::uint32_t stationId() const { return stationId_; }

    /**
     * Abstand zwischen den beiden letzten CAMs – über eine Fahrt der Kehrwert der Senderate
     */
    std::optional<std::chrono::milliseconds> lastInterval() const { return lastInterval_; }

private:
    /**
     * Übernimmt den Zustand als gesendet und zählt den Auslöser mit
     */
    CamState accept(const CamState& state, TimePoint now, CamTrigger trigger);

    std::uint32_t stationId_;
    StationType stationType_;
    CamSenderLimits limits_;
    std::optional<CamState> lastSent_;
    std::optional<TimePoint> lastSentTime_;
    std::optional<std::chrono::milliseconds> lastInterval_;
    CamSuppression suppression_ = CamSuppression::noFix;
    CamTrigger trigger_ = CamTrigger::none;
    CamSenderStatistics statistics_;
};

} // namespace citsbike
