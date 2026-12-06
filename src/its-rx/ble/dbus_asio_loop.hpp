// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <boost/asio/io_context.hpp>
#include <boost/asio/posix/stream_descriptor.hpp>
#include <boost/asio/steady_timer.hpp>
#include <sdbus-c++/IConnection.h>
#include <cstdint>
#include <memory>

namespace citsbike
{

/**
 * Treibt eine sdbus-c++-Verbindung aus der asio-Ereignisschleife heraus.
 *
 * So laufen D-Bus-Callbacks im selben Thread wie der Rest von its-rx –
 * kein Locking nötig. Überwacht werden der Bus-Deskriptor, der interne
 * Event-FD von sdbus-c++ und der von sd-bus gewünschte Timeout.
 */
class DbusAsioLoop
{
public:
    DbusAsioLoop(boost::asio::io_context& ioContext, sdbus::IConnection& connection);
    ~DbusAsioLoop();

    DbusAsioLoop(const DbusAsioLoop&) = delete;
    DbusAsioLoop& operator=(const DbusAsioLoop&) = delete;

    /**
     * Verarbeitung nach eigenen Sendevorgängen anstoßen. Wird nur eingereiht (asio::post),
     * weil sd-bus nicht reentrant ist – darf also auch aus D-Bus-Callbacks gerufen werden.
     */
    void requestProcessing();

private:
    void process();
    void arm();

    boost::asio::io_context& ioContext_;
    sdbus::IConnection& connection_;
    bool processingRequested_ = false;
    boost::asio::posix::stream_descriptor busDescriptor_;
    boost::asio::posix::stream_descriptor eventDescriptor_;
    boost::asio::steady_timer timer_;
    // Veraltete Callbacks früherer Wartezyklen ignorieren
    std::uint64_t generation_ = 0;
    // Eingereihte Aufträge prüfen darüber, ob der Loop noch existiert
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

} // namespace citsbike
