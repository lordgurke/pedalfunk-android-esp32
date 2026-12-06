// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "esp_link.hpp"
#include <boost/asio/io_context.hpp>
#include <boost/asio/posix/stream_descriptor.hpp>
#include <boost/asio/steady_timer.hpp>
#include <array>
#include <cstdint>
#include <string>

namespace citsbike
{

/**
 * Liest den USB-Strom des ESP32-Empfängers und reicht ihn an den EspLink: vom USB-Serial/JTAG des
 * ESP (/dev/ttyACM0, roh ohne Zeilenbearbeitung) oder aus der FIFO des Simulators esp-sim.
 *
 * Die Steuerleitungen DTR/RTS bleiben, wie der Kernel sie beim Öffnen setzt – bestimmte Folgen davon
 * setzen den ESP zurück. Verschwindet das Gerät oder schließt der Schreiber, wird alle 2 s neu geöffnet.
 */
class SerialEspReader
{
public:
    SerialEspReader(boost::asio::io_context& ioContext, std::string device, EspLink& link);
    ~SerialEspReader();

private:
    void open();
    void read();
    void closeDevice();
    void scheduleReopen();

    boost::asio::posix::stream_descriptor stream_;
    boost::asio::steady_timer timer_;
    std::string device_;
    EspLink& link_;
    std::array<std::uint8_t, 4096> buffer_ {};
    // Nur Zustandswechsel ins Log, nicht jeden Versuch
    bool receiving_ = false;
    bool unavailableReported_ = false;
};

} // namespace citsbike
