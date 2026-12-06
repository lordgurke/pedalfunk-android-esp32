// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "gnss_track.hpp"
#include "station_log.hpp"
#include "usb_stream.hpp"
#include <cstdint>
#include <istream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace citsbike
{

class UsbCaptureError : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

/**
 * Eigene Bewegung aus den Sensoren des Smartphones, wie die App sie der Engine mit einer Meldung gegeben hat
 */
struct EgoMotionSample
{
    // Gleiche Zeitbasis wie CaptureFrame::timeSeconds
    double timeSeconds = 0.0;
    std::optional<double> yawRateDegPerSec;
    std::optional<double> accelerationMps2;
};

/**
 * Ein Rahmen aus dem Mitschnitt, schon in Ethernet umgewandelt und mit geprüfter FCS
 */
struct CaptureFrame
{
    // Sekunden seit 1970, sofern der Mitschnitt Uhrzeiten trug (hasWallClock); sonst ab Mitschnittbeginn
    double timeSeconds = 0.0;
    std::int8_t rssiDbm = 0;
    std::string sourceMac;
    std::vector<std::uint8_t> ethernet;
};

/**
 * Was in einem USB-Mitschnitt steckt (docs/esp32.md, docs/mitschnitt.md)
 */
struct UsbCaptureContent
{
    std::vector<CaptureFrame> frames;
    // Aus den Positionsdatensätzen (Typ 0x11) – dieselbe Form wie die GNSS-Spur des Pi
    std::vector<GnssFix> fixes;
    /*
     * Drehrate (ab Fassung 2) und Längsbeschleunigung (ab Fassung 3) aus den Positionsdatensätzen, zur
     * Blockzeit: Beide misst die App beim Senden, nicht zum Gültigkeitszeitpunkt des Fixes – und bei einer
     * Änderung der Beschleunigung schreibt sie den letzten Fix mit dessen Zeit erneut.
     * nullopt = die App hatte keinen Wert.
     */
    std::vector<EgoMotionSample> motionSamples;
    // Signal je Sender aus dem RSSI der Rahmen, als Ersatz für stations.txt des Pi
    std::vector<StationSample> stations;
    std::optional<UsbStatusRecord> lastStatus;
    UsbStreamStatistics stream;
    std::uint64_t positions = 0;
    // Rahmen mit gemeldeter, aber falscher FCS
    std::uint64_t fcsErrors = 0;
    // Kein verwertbarer ITS-G5-Rahmen (fremder EtherType, zu kurz, …)
    std::uint64_t rejectedFrames = 0;
    std::uint64_t blocks = 0;
    /*
     * true: Die Zeiten sind echte Uhrzeit. Dafür braucht der Mitschnitt mindestens einen
     * Positionsdatensatz mit Uhrzeit – ohne den sind alle Zeiten relativ zum Mitschnittbeginn.
     */
    bool hasWallClock = false;
    double durationSeconds = 0.0;
};

/**
 * Liest einen Mitschnitt des USB-Stroms ("PFUSB001") und spielt ihn durch denselben Dekoder wie its-rx.
 *
 * Zeiten: Die Blöcke tragen die monotone Uhr des Schreibers. Rahmen werden über die ESP-Zeit auf diese
 * Uhr bezogen (Versatz aus den Statusdatensätzen, Median) – das übersteht auch den Rückstau beim
 * Anstecken, bei dem gepufferte Rahmen in einem Block ankommen. Auf Uhrzeit kommt die Spur über die
 * Positionsdatensätze, die beides tragen.
 *
 * @throws UsbCaptureError bei fremder oder kaputter Datei
 */
UsbCaptureContent readUsbCapture(std::istream& input);

} // namespace citsbike
