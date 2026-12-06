// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "dbus_asio_loop.hpp"
#include <boost/asio/post.hpp>
#include <poll.h>
#include <unistd.h>
#include <chrono>

namespace citsbike
{

DbusAsioLoop::DbusAsioLoop(boost::asio::io_context& ioContext, sdbus::IConnection& connection) :
    ioContext_(ioContext),
    connection_(connection),
    busDescriptor_(ioContext),
    eventDescriptor_(ioContext),
    timer_(ioContext)
{
    const auto pollData = connection_.getEventLoopPollData();
    // Deskriptoren gehören sd-bus – asio bekommt Duplikate, die es selbst schließen darf
    busDescriptor_.assign(::dup(pollData.fd));
    eventDescriptor_.assign(::dup(pollData.eventFd));
    process();
}

DbusAsioLoop::~DbusAsioLoop()
{
    alive_.reset();
    ++generation_;
    boost::system::error_code ignored;
    busDescriptor_.cancel(ignored);
    eventDescriptor_.cancel(ignored);
    timer_.cancel();
}

void DbusAsioLoop::requestProcessing()
{
    if (processingRequested_) {
        return;
    }
    processingRequested_ = true;
    boost::asio::post(ioContext_, [this, alive = std::weak_ptr<bool>(alive_)] {
        if (alive.expired()) {
            return;
        }
        processingRequested_ = false;
        process();
    });
}

void DbusAsioLoop::process()
{
    while (connection_.processPendingEvent()) {
    }
    arm();
}

void DbusAsioLoop::arm()
{
    const std::uint64_t generation = ++generation_;
    boost::system::error_code ignored;
    busDescriptor_.cancel(ignored);
    eventDescriptor_.cancel(ignored);

    const auto onReady = [this, generation](const boost::system::error_code& errorCode) {
        if (errorCode == boost::asio::error::operation_aborted || generation != generation_) {
            return;
        }
        process();
    };

    const auto pollData = connection_.getEventLoopPollData();
    if (pollData.events & POLLIN) {
        busDescriptor_.async_wait(boost::asio::posix::stream_descriptor::wait_read, onReady);
    }
    if (pollData.events & POLLOUT) {
        busDescriptor_.async_wait(boost::asio::posix::stream_descriptor::wait_write, onReady);
    }
    eventDescriptor_.async_wait(boost::asio::posix::stream_descriptor::wait_read, onReady);

    const auto relativeTimeout = pollData.getRelativeTimeout();
    if (relativeTimeout != std::chrono::microseconds::max()) {
        timer_.expires_after(relativeTimeout);
        timer_.async_wait(onReady);
    } else {
        timer_.cancel();
    }
}

} // namespace citsbike
