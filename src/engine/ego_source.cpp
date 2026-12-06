// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "ego_source.hpp"
#include <vanetza/units/angle.hpp>
#include <vanetza/units/length.hpp>
#include <vanetza/units/velocity.hpp>
#include <chrono>
#include <cmath>
#include <limits>

namespace citsbike
{

namespace
{

const vanetza::units::TrueNorth north = vanetza::units::TrueNorth::from_value(0.0);

} // namespace

void fillPositionFix(vanetza::PositionFix& fix, const vanetza::Runtime& runtime, const EgoState& state)
{
    using namespace vanetza::units;
    fix.timestamp = runtime.now();
    if (state.hasFix) {
        fix.latitude = state.position.latitudeDeg * degree;
        fix.longitude = state.position.longitudeDeg * degree;
    } else {
        fix.latitude = GeoAngle::from_value(std::numeric_limits<double>::infinity());
        fix.longitude = GeoAngle::from_value(std::numeric_limits<double>::infinity());
    }
    fix.speed.assign(state.speedMps * si::meter_per_second, 1.0 * si::meter_per_second);
    fix.course.assign(north + state.headingDeg.value_or(0.0) * degree, north + 10.0 * degree);
}

StaticEgoSource::StaticEgoSource(const vanetza::Runtime& runtime, const GeoPosition& position, std::optional<double> headingDeg) :
    runtime_(runtime)
{
    state_.hasFix = true;
    state_.position = position;
    state_.headingDeg = headingDeg;
    state_.speedMps = 0.0;
    state_.source = EgoSourceKind::fixed;
    fix_.confidence.semi_major = 5.0 * vanetza::units::si::meter;
    fix_.confidence.semi_minor = 5.0 * vanetza::units::si::meter;
}

const vanetza::PositionFix& StaticEgoSource::position_fix()
{
    fillPositionFix(fix_, runtime_, state_);
    return fix_;
}

EgoState StaticEgoSource::egoState() const
{
    return state_;
}

RemoteEgoSource::RemoteEgoSource(const vanetza::Runtime& runtime, const RemoteEgoParameters& parameters) :
    runtime_(runtime),
    parameters_(parameters)
{
    fix_.confidence.semi_major = 10.0 * vanetza::units::si::meter;
    fix_.confidence.semi_minor = 10.0 * vanetza::units::si::meter;
}

bool RemoteEgoSource::update(const EgoReport& report, TimePoint receptionTime)
{
    if (validateEgoReport(report, parameters_.limits)) {
        return false;
    }

    // Ratenbegrenzung: zu dicht aufeinanderfolgende Meldungen verwerfen
    const auto minimumInterval = std::chrono::duration_cast<SteadyClock::duration>(
        std::chrono::duration<double>(1.0 / parameters_.maxRateHz));
    if (lastAccepted_ && receptionTime - *lastAccepted_ < minimumInterval) {
        return false;
    }
    lastAccepted_ = receptionTime;

    const auto age = std::chrono::duration_cast<SteadyClock::duration>(std::chrono::duration<double>(report.ageSeconds));
    state_.hasFix = true;
    state_.source = EgoSourceKind::phone;
    state_.simulated = report.simulated;
    state_.position = report.position;
    state_.fixTime = receptionTime - age;
    state_.speedMps = report.speedMps.value_or(0.0);

    // GNSS-Kurs nur bei ausreichender Geschwindigkeit übernehmen, sonst letzten gültigen halten.
    // Ein als verlässlich gemeldeter Kurs (Sensorfusion, Simulation) gilt auch im Stand.
    if (report.headingDeg && (report.headingTrusted || state_.speedMps >= parameters_.minimumSpeedForCourseMps)) {
        state_.headingDeg = std::fmod(*report.headingDeg, 360.0);
    }
    state_.yawRateDegPerSec = report.yawRateDegPerSec;
    state_.accelerationMps2 = report.accelerationMps2;
    if (report.accuracyMeters) {
        fix_.confidence.semi_major = 2.0 * *report.accuracyMeters * vanetza::units::si::meter;
        fix_.confidence.semi_minor = 2.0 * *report.accuracyMeters * vanetza::units::si::meter;
    }
    return true;
}

const vanetza::PositionFix& RemoteEgoSource::position_fix()
{
    fillPositionFix(fix_, runtime_, egoState());
    return fix_;
}

EgoState RemoteEgoSource::egoState() const
{
    EgoState state = state_;
    if (!state.fixTime) {
        state.hasFix = false;
        return state;
    }
    const auto fixAge = std::chrono::duration<double>(SteadyClock::now() - *state.fixTime).count();
    if (fixAge > parameters_.fixTimeoutSeconds) {
        state.hasFix = false;
    }
    return state;
}

SelectingEgoSource::SelectingEgoSource(std::vector<EgoSource*> sources) :
    sources_(std::move(sources))
{
}

EgoSource* SelectingEgoSource::selected() const
{
    // Eine fest eingestellte Position (Test) übersteuert alles, auch einen Fix des GNSS am Pi
    EgoSource* firstWithFix = nullptr;
    for (EgoSource* source : sources_) {
        const EgoState state = source->egoState();
        if (!state.hasFix) {
            continue;
        }
        if (state.simulated) {
            return source;
        }
        if (!firstWithFix) {
            firstWithFix = source;
        }
    }
    return firstWithFix;
}

const vanetza::PositionFix& SelectingEgoSource::position_fix()
{
    EgoSource* source = selected();
    return source ? source->position_fix() : sources_.front()->position_fix();
}

EgoState SelectingEgoSource::egoState() const
{
    EgoSource* source = selected();
    return source ? source->egoState() : EgoState {};
}

} // namespace citsbike
