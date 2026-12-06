// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "time_trigger.hpp"
#include <boost/date_time/posix_time/posix_time.hpp>
#include <utility>

namespace citsbike
{

vanetza::Clock::time_point TimeTrigger::systemUtcTime()
{
    return vanetza::Clock::at(boost::posix_time::microsec_clock::universal_time());
}

TimeTrigger::TimeTrigger(boost::asio::io_context& ioContext, UtcClock clock) :
    timer_(ioContext),
    clock_(std::move(clock)),
    runtime_(clock_())
{
    schedule();
}

void TimeTrigger::schedule()
{
    runtime_.trigger(clock_());

    const auto next = runtime_.next();
    if (next < vanetza::Clock::time_point::max()) {
        timer_.expires_after(next - runtime_.now());
        timer_.async_wait([this](const boost::system::error_code& errorCode) { onTimeout(errorCode); });
    } else {
        timer_.cancel();
    }
}

void TimeTrigger::onTimeout(const boost::system::error_code& errorCode)
{
    if (errorCode != boost::asio::error::operation_aborted) {
        schedule();
    }
}

} // namespace citsbike
