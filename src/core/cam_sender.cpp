// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "cam_sender.hpp"
#include "geo.hpp"
#include <cmath>

namespace citsbike
{

namespace
{

/*
 * Android meldet als Genauigkeit den Radius, in dem die Position mit 68 % Wahrscheinlichkeit liegt.
 * Die CAM will die Halbachsen der Konfidenzellipse auf dem Niveau 95 % (TS 102 894-2). Für eine
 * zweidimensionale Normalverteilung ist das Verhältnis der Radien
 *   sqrt(-2*ln(0,05)) / sqrt(-2*ln(0,32)) = 2,448 / 1,510
 * also rund 1,62. Ohne diesen Faktor würde die CAM die eigene Position zu genau darstellen.
 */
constexpr double accuracy68To95 = 1.62;

double distanceMeters(const GeoPosition& from, const GeoPosition& to)
{
    const LocalProjection projection(from);
    const LocalPoint point = projection.project(to);
    return std::hypot(point.east, point.north);
}

} // namespace

const char* camSuppressionKey(CamSuppression suppression)
{
    switch (suppression) {
        case CamSuppression::none: return "none";
        case CamSuppression::noFix: return "noFix";
        case CamSuppression::positionTooOld: return "positionTooOld";
        case CamSuppression::positionTooCoarse: return "positionTooCoarse";
        case CamSuppression::speedImplausible: return "speedImplausible";
        case CamSuppression::tooSoon: return "tooSoon";
        case CamSuppression::noChange: return "noChange";
    }
    return "unknown";
}

const char* camTriggerKey(CamTrigger trigger)
{
    switch (trigger) {
        case CamTrigger::none: return "none";
        case CamTrigger::first: return "first";
        case CamTrigger::elapsed: return "elapsed";
        case CamTrigger::position: return "position";
        case CamTrigger::heading: return "heading";
        case CamTrigger::speed: return "speed";
        case CamTrigger::headingAvailability: return "headingAvailability";
    }
    return "unknown";
}

CamSender::CamSender(std::uint32_t stationId, StationType stationType, const CamSenderLimits& limits) :
    stationId_(stationId),
    stationType_(stationType),
    limits_(limits)
{
}

std::optional<CamState> CamSender::update(const EgoReport& report, TimePoint now)
{
    if (report.ageSeconds > limits_.maxAgeSeconds) {
        suppression_ = CamSuppression::positionTooOld;
        ++statistics_.suppressedTooOld;
        return std::nullopt;
    }
    // Ohne bekannte Genauigkeit wird nicht gesendet: Was wir nicht belegen können, behaupten wir nicht
    if (!report.accuracyMeters || *report.accuracyMeters > limits_.maxAccuracyMeters) {
        suppression_ = CamSuppression::positionTooCoarse;
        ++statistics_.suppressedTooCoarse;
        return std::nullopt;
    }
    if (report.speedMps && (!std::isfinite(*report.speedMps) || *report.speedMps < 0.0)) {
        suppression_ = CamSuppression::speedImplausible;
        ++statistics_.suppressedImplausible;
        return std::nullopt;
    }

    CamState state = camStateForType(stationType_);
    state.stationId = stationId_;
    state.position = report.position;
    state.positionConfidenceMeters = *report.accuracyMeters * accuracy68To95;
    state.speedMps = report.speedMps;
    state.yawRateDegPerSec = report.yawRateDegPerSec;
    /*
     * Im Stand ist der GNSS-Kurs Rauschen. Nur wenn die Quelle ihn ausdrücklich als verlässlich
     * meldet (Sensorfusion), gilt er auch langsam.
     */
    const bool headingUsable = report.headingTrusted
        || (report.speedMps && *report.speedMps >= limits_.minSpeedForHeadingMps);
    if (report.headingDeg && headingUsable) {
        state.headingDeg = report.headingDeg;
    }
    state.headingConfidenceDeg = report.headingAccuracyDeg.value_or(0.0);
    state.speedConfidenceMps = report.speedAccuracyMps.value_or(0.0);

    if (!lastSent_ || !lastSentTime_) {
        return accept(state, now, CamTrigger::first);
    }

    const auto sinceLast = std::chrono::duration_cast<std::chrono::milliseconds>(now - *lastSentTime_);
    if (sinceLast < limits_.minimumInterval) {
        suppression_ = CamSuppression::tooSoon;
        ++statistics_.suppressedTooSoon;
        return std::nullopt;
    }

    // Die Reihenfolge bestimmt nur, welcher Auslöser gemeldet wird; gesendet wird bei jedem
    if (distanceMeters(lastSent_->position, state.position) > limits_.positionDeltaMeters) {
        return accept(state, now, CamTrigger::position);
    }
    if (state.headingDeg.has_value() != lastSent_->headingDeg.has_value()) {
        // Der Kurs ist gerade verlässlich geworden oder nicht mehr – das gehört gemeldet
        return accept(state, now, CamTrigger::headingAvailability);
    }
    if (state.headingDeg && lastSent_->headingDeg
        && std::abs(normalizeAngleDeg(*state.headingDeg - *lastSent_->headingDeg)) > limits_.headingDeltaDeg) {
        return accept(state, now, CamTrigger::heading);
    }
    if (state.speedMps && lastSent_->speedMps
        && std::abs(*state.speedMps - *lastSent_->speedMps) > limits_.speedDeltaMps) {
        return accept(state, now, CamTrigger::speed);
    }
    if (sinceLast >= limits_.maximumInterval) {
        return accept(state, now, CamTrigger::elapsed);
    }

    suppression_ = CamSuppression::noChange;
    ++statistics_.suppressedNoChange;
    return std::nullopt;
}

CamState CamSender::accept(const CamState& state, TimePoint now, CamTrigger trigger)
{
    if (lastSentTime_) {
        lastInterval_ = std::chrono::duration_cast<std::chrono::milliseconds>(now - *lastSentTime_);
    }
    suppression_ = CamSuppression::none;
    trigger_ = trigger;
    lastSent_ = state;
    lastSentTime_ = now;
    ++statistics_.sent;
    switch (trigger) {
        case CamTrigger::first: ++statistics_.byFirst; break;
        case CamTrigger::elapsed: ++statistics_.byElapsed; break;
        case CamTrigger::position: ++statistics_.byPosition; break;
        case CamTrigger::heading: ++statistics_.byHeading; break;
        case CamTrigger::speed: ++statistics_.bySpeed; break;
        case CamTrigger::headingAvailability: ++statistics_.byHeadingAvailability; break;
        case CamTrigger::none: break;
    }
    return state;
}

} // namespace citsbike
