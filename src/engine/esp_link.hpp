// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "dot11_frame.hpp"
#include "ego_report.hpp"
#include "injected_link.hpp"
#include "message_json.hpp"
#include "situation_tracker.hpp"
#include "usb_stream.hpp"
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <utility>

namespace citsbike
{

struct EspLinkStatistics
{
    UsbStreamStatistics stream;
    // Frame mit gemeldeter, aber ungültiger FCS (gestört empfangen)
    std::uint64_t fcsErrors = 0;
    // Kein verwertbarer ITS-G5-Datenframe, nach Grund
    std::map<Dot11Rejection, std::uint64_t> rejected;
    // Positionen aus einem Mitschnitt (Typ 0x11): angenommen bzw. verworfen, weil niemand sie hören will
    std::uint64_t positions = 0;
    std::uint64_t positionsIgnored = 0;
    /*
     * Rahmen, die im Strom zum Senden standen (Typ 0x81). Vom ESP kommen sie nicht; sie stehen in
     * einem Mitschnitt, wenn die App selbst gesendet hat. Der Empfangsweg übergeht sie, zählt sie
     * aber, damit eine Fahrt auswertbar bleibt.
     */
    std::uint64_t transmittedFrames = 0;
};

/**
 * Link zum ESP32-Empfänger: nimmt den USB-Strom (docs/esp32.md), reicht die 802.11-Frames als
 * Ethernet-Rahmen an den GN-Router und gilt als empfangsbereit, solange der ESP höchstens 3 s alten
 * Status mit "Funk bereit" meldet.
 *
 * Woher die Bytes kommen, ist Sache des Aufrufers: its-rx liest eine serielle Schnittstelle,
 * die App die USB-Host-API.
 */
class EspLink : public InjectedLink
{
public:
    using StatusListener = std::function<void(const UsbStatusRecord&)>;
    using PositionListener = std::function<void(const UsbPositionRecord&)>;

    static constexpr std::chrono::seconds statusTimeout { 3 };

    EspLink();

    /**
     * @param receivedAt Empfangszeitpunkt, gilt für den Status darin
     */
    void feed(std::span<const std::uint8_t> bytes, TimePoint receivedAt = SteadyClock::now());

    bool isUp() const override { return isUpAt(SteadyClock::now()); }
    bool isUpAt(TimePoint now) const;

    /**
     * Zuletzt empfangener Status des ESP
     */
    const std::optional<UsbStatusRecord>& espStatus() const { return status_; }
    const std::optional<TimePoint>& espStatusTime() const { return statusTime_; }

    /**
     * Wird bei jedem Status aufgerufen, der sich in Funk, Kanal oder Firmware vom vorigen unterscheidet
     */
    void setStatusListener(StatusListener listener) { statusListener_ = std::move(listener); }

    /**
     * Nimmt die Positionen an, die ein Mitschnitt trägt (Typ 0x11), und gibt sie weiter.
     *
     * Ohne Listener werden sie nur gezählt und verworfen – das ist die Vorgabe. Der ESP sendet keine
     * Positionen; sie stammen vom Gerät, das mitgeschnitten hat. Wer den Listener setzt, erklärt damit,
     * eine fremde Position in die Bewertung zu lassen: das darf nur die Wiedergabe tun, nie der Fahrbetrieb.
     */
    void setCapturePositionListener(PositionListener listener) { positionListener_ = std::move(listener); }

    EspLinkStatistics linkStatistics() const;

private:
    void handleRecord(const UsbRecord& record);
    void handleFrame(const UsbFrameRecord& record);
    void handleStatus(const UsbStatusRecord& record);
    void handlePosition(const UsbPositionRecord& record);

    UsbStreamDecoder decoder_;
    TimePoint feedTime_;
    std::optional<UsbStatusRecord> status_;
    std::optional<TimePoint> statusTime_;
    StatusListener statusListener_;
    PositionListener positionListener_;
    std::uint64_t fcsErrors_ = 0;
    std::uint64_t positions_ = 0;
    std::uint64_t positionsIgnored_ = 0;
    std::uint64_t transmittedFrames_ = 0;
    std::map<Dot11Rejection, std::uint64_t> rejected_;
};

/**
 * Was der ESP über seine Firmware meldet, für den Status an den Client
 *
 * @return nullopt, solange sich kein ESP gemeldet hat
 */
std::optional<EspFirmware> espFirmwareOf(const EspLink& link);

/**
 * Position eines Mitschnitts als Meldung, wie sie sonst ein Smartphone schickt.
 *
 * Das Alter ist 0: Der Schreiber trägt den Gültigkeitszeitpunkt ein, und die Wiedergabe läuft im
 * ursprünglichen Takt – die Meldung kommt also so frisch an wie damals.
 */
EgoReport toEgoReport(const UsbPositionRecord& record);

} // namespace citsbike
