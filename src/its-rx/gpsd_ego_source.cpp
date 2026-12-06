// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "gpsd_ego_source.hpp"
#include <vanetza/units/length.hpp>
#include <gps.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>

namespace citsbike
{

namespace
{

// gpsd meldet 1-Sigma-Fehler, Vanetza erwartet 95 %-Konfidenz
constexpr double scaleOneDof95 = 2.0;

constexpr auto pollInterval = std::chrono::milliseconds(100);
constexpr auto reconnectInterval = std::chrono::seconds(2);

} // namespace

GpsdEgoSource::GpsdEgoSource(boost::asio::io_context& ioContext, const vanetza::Runtime& runtime, const GpsdParameters& parameters) :
    timer_(ioContext),
    runtime_(runtime),
    parameters_(parameters),
    gpsData_(std::make_unique<gps_data_t>())
{
    reconnect();
    schedulePoll();
}

GpsdEgoSource::~GpsdEgoSource()
{
    if (connected_) {
        gps_stream(gpsData_.get(), WATCH_DISABLE, nullptr);
        gps_close(gpsData_.get());
    }
}

const vanetza::PositionFix& GpsdEgoSource::position_fix()
{
    fillPositionFix(fix_, runtime_, egoState());
    return fix_;
}

EgoState GpsdEgoSource::egoState() const
{
    EgoState state = state_;
    const auto fixAge = std::chrono::duration<double>(SteadyClock::now() - lastFixTime_).count();
    if (fixAge > parameters_.fixTimeoutSeconds) {
        state.hasFix = false;
    }
    return state;
}

void GpsdEgoSource::reconnect()
{
    if (connected_) {
        gps_close(gpsData_.get());
        connected_ = false;
    }

    if (gps_open(parameters_.host.c_str(), parameters_.port.c_str(), gpsData_.get()) != 0) {
        // Ohne GNSS-Empfänger (Smartphone als Quelle) nicht alle 2 s ins Log schreiben
        if (!unreachableReported_) {
            std::cerr << "gpsd nicht erreichbar (" << parameters_.host << ":" << parameters_.port << "): "
                      << gps_errstr(errno) << " – versuche es weiter\n";
            unreachableReported_ = true;
        }
        return;
    }
    gps_stream(gpsData_.get(), WATCH_ENABLE | WATCH_JSON, nullptr);
    connected_ = true;
    if (unreachableReported_) {
        std::cerr << "gpsd wieder erreichbar\n";
        unreachableReported_ = false;
    }
}

void GpsdEgoSource::schedulePoll()
{
    timer_.expires_after(connected_ ? std::chrono::duration_cast<std::chrono::steady_clock::duration>(pollInterval)
                                    : std::chrono::duration_cast<std::chrono::steady_clock::duration>(reconnectInterval));
    timer_.async_wait([this](const boost::system::error_code& errorCode) {
        if (errorCode == boost::asio::error::operation_aborted) {
            return;
        }
        poll();
        schedulePoll();
    });
}

void GpsdEgoSource::poll()
{
    if (!connected_) {
        reconnect();
        return;
    }

    while (gps_waiting(gpsData_.get(), 0)) {
        if (gps_read(gpsData_.get(), nullptr, 0) < 0) {
            std::cerr << "Verbindung zu gpsd verloren, versuche Reconnect\n";
            reconnect();
            return;
        }
        applyGpsData();
    }
}

void GpsdEgoSource::applyGpsData()
{
    const gps_data_t& data = *gpsData_;
    if ((data.set & MODE_SET) == 0 || data.fix.mode < MODE_2D) {
        return;
    }
    if ((data.set & LATLON_SET) == 0 || !std::isfinite(data.fix.latitude) || !std::isfinite(data.fix.longitude)) {
        return;
    }

    state_.hasFix = true;
    state_.position = GeoPosition { data.fix.latitude, data.fix.longitude };
    state_.source = EgoSourceKind::gpsd;
    lastFixTime_ = SteadyClock::now();
    state_.fixTime = lastFixTime_;

    if ((data.set & SPEED_SET) && std::isfinite(data.fix.speed)) {
        state_.speedMps = data.fix.speed;
    }

    // Kurs nur bei ausreichender Geschwindigkeit übernehmen, sonst letzten gültigen halten
    if ((data.set & TRACK_SET) && std::isfinite(data.fix.track) && state_.speedMps >= parameters_.minimumSpeedForCourseMps) {
        state_.headingDeg = data.fix.track;
    }

    if (std::isfinite(data.fix.epx) && std::isfinite(data.fix.epy)) {
        const double semiMajor = scaleOneDof95 * std::max(data.fix.epx, data.fix.epy);
        const double semiMinor = scaleOneDof95 * std::min(data.fix.epx, data.fix.epy);
        fix_.confidence.semi_major = semiMajor * vanetza::units::si::meter;
        fix_.confidence.semi_minor = semiMinor * vanetza::units::si::meter;
    }
}

} // namespace citsbike
