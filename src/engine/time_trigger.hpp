// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "runtime_driver.hpp"
#include <vanetza/common/manual_runtime.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/steady_timer.hpp>
#include <functional>

namespace citsbike
{

/**
 * Treibt Vanetzas ManualRuntime über einen asio-Timer mit der UTC-Zeit an
 */
class TimeTrigger : public RuntimeDriver
{
public:
    using UtcClock = std::function<vanetza::Clock::time_point()>;

    /**
     * @param clock Quelle der UTC-Zeit, Vorgabe die Systemzeit. In der App später die um den Versatz
     *              zur GNSS-Zeit korrigierte Systemzeit. Darf nicht rückwärts laufen (ManualRuntime).
     */
    explicit TimeTrigger(boost::asio::io_context& ioContext, UtcClock clock = systemUtcTime);

    static vanetza::Clock::time_point systemUtcTime();

    vanetza::Runtime& runtime() override { return runtime_; }

    /**
     * Runtime auf aktuelle Zeit setzen, fällige Callbacks ausführen, nächsten Timer planen
     */
    void schedule() override;

private:
    void onTimeout(const boost::system::error_code& errorCode);

    boost::asio::steady_timer timer_;
    // Vor runtime_: Die Runtime startet mit der Zeit dieser Uhr
    UtcClock clock_;
    vanetza::ManualRuntime runtime_;
};

} // namespace citsbike
