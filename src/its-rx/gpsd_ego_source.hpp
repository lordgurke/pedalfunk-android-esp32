// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "ego_source.hpp"
#include <boost/asio/io_context.hpp>
#include <boost/asio/steady_timer.hpp>
#include <memory>
#include <string>

struct gps_data_t;

namespace citsbike
{

struct GpsdParameters
{
    std::string host = "localhost";
    std::string port = "2947";
    // Unterhalb dieser Geschwindigkeit wird der GNSS-Kurs nicht übernommen
    double minimumSpeedForCourseMps = 0.8;
    // Fix gilt ohne Aktualisierung nach dieser Zeit als verloren
    double fixTimeoutSeconds = 2.0;
};

/**
 * Ego-Zustand aus gpsd (libgps), nicht blockierend gepollt
 */
class GpsdEgoSource : public EgoSource
{
public:
    GpsdEgoSource(boost::asio::io_context& ioContext, const vanetza::Runtime& runtime, const GpsdParameters& parameters);
    ~GpsdEgoSource() override;

    const vanetza::PositionFix& position_fix() override;
    EgoState egoState() const override;

private:
    void schedulePoll();
    void poll();
    void applyGpsData();
    void reconnect();

    boost::asio::steady_timer timer_;
    const vanetza::Runtime& runtime_;
    GpsdParameters parameters_;
    std::unique_ptr<gps_data_t> gpsData_;
    bool connected_ = false;
    bool unreachableReported_ = false;

    EgoState state_;
    TimePoint lastFixTime_;
    vanetza::PositionFix fix_;
};

} // namespace citsbike
