// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "serial_esp_reader.hpp"
#include <boost/asio/buffer.hpp>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <span>
#include <termios.h>
#include <unistd.h>
#include <utility>

namespace citsbike
{

namespace
{

constexpr auto reopenInterval = std::chrono::seconds(2);

/**
 * Rohmodus: keine Zeilenbearbeitung, kein Echo, kein Umsetzen von CR/LF – sonst gehen Bytes des
 * Binärstroms verloren. Die Baudrate ist bei USB-CDC ohne Bedeutung.
 */
bool setRawMode(int fd)
{
    termios settings {};
    if (::tcgetattr(fd, &settings) != 0) {
        return false;
    }
    ::cfmakeraw(&settings);
    settings.c_cflag |= CLOCAL | CREAD;
    settings.c_cc[VMIN] = 1;
    settings.c_cc[VTIME] = 0;
    return ::tcsetattr(fd, TCSANOW, &settings) == 0;
}

} // namespace

SerialEspReader::SerialEspReader(boost::asio::io_context& ioContext, std::string device, EspLink& link) :
    stream_(ioContext),
    timer_(ioContext),
    device_(std::move(device)),
    link_(link)
{
    open();
}

SerialEspReader::~SerialEspReader()
{
    timer_.cancel();
    closeDevice();
}

void SerialEspReader::open()
{
    // Nicht blockierend: Eine FIFO ohne Schreiber würde sonst das Öffnen festhalten
    const int fd = ::open(device_.c_str(), O_RDONLY | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        if (!unavailableReported_) {
            std::cerr << "ESP nicht erreichbar (" << device_ << "): " << std::strerror(errno) << " – versuche es weiter\n";
            unavailableReported_ = true;
        }
        scheduleReopen();
        return;
    }
    if (::isatty(fd) && !setRawMode(fd)) {
        std::cerr << "ESP: Rohmodus für " << device_ << " nicht einstellbar: " << std::strerror(errno) << "\n";
    }
    stream_.assign(fd);
    read();
}

void SerialEspReader::read()
{
    stream_.async_read_some(boost::asio::buffer(buffer_), [this](const boost::system::error_code& errorCode, std::size_t length) {
        if (errorCode == boost::asio::error::operation_aborted) {
            return;
        }
        if (errorCode || length == 0) {
            // Abgezogen (EIO) oder Schreiber der FIFO beendet (EOF)
            if (receiving_) {
                std::cout << "ESP getrennt (" << device_ << "): " << errorCode.message() << "\n";
                receiving_ = false;
            }
            closeDevice();
            scheduleReopen();
            return;
        }
        if (!receiving_) {
            std::cout << "ESP verbunden an " << device_ << "\n";
            receiving_ = true;
            unavailableReported_ = false;
        }
        link_.feed(std::span<const std::uint8_t>(buffer_.data(), length));
        read();
    });
}

void SerialEspReader::closeDevice()
{
    if (stream_.is_open()) {
        boost::system::error_code ignored;
        stream_.close(ignored);
    }
}

void SerialEspReader::scheduleReopen()
{
    timer_.expires_after(reopenInterval);
    timer_.async_wait([this](const boost::system::error_code& errorCode) {
        if (!errorCode) {
            open();
        }
    });
}

} // namespace citsbike
