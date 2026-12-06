// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "usb_capture.hpp"
#include "dot11_frame.hpp"
#include <algorithm>
#include <array>
#include <iomanip>
#include <map>
#include <sstream>

namespace citsbike
{

namespace
{

constexpr std::array<char, 8> captureMagic { 'P', 'F', 'U', 'S', 'B', '0', '0', '1' };
constexpr std::size_t blockHeaderSize = 12;
// Mehr liefert das USB nie an einem Stück – alles darüber ist eine kaputte Datei
constexpr std::uint32_t maximumBlockSize = 1u << 20;
constexpr double microsecondsPerSecond = 1e6;
constexpr double millisecondsPerSecond = 1e3;

std::uint64_t readLittleEndian(const std::uint8_t* bytes, std::size_t size)
{
    std::uint64_t value = 0;
    for (std::size_t iFor1 = size; iFor1 > 0; --iFor1) {
        value = (value << 8) | bytes[iFor1 - 1];
    }
    return value;
}

std::string macText(const std::uint8_t* bytes)
{
    std::ostringstream text;
    text << std::hex << std::setfill('0');
    for (int iFor1 = 0; iFor1 < 6; ++iFor1) {
        text << (iFor1 ? ":" : "") << std::setw(2) << static_cast<int>(bytes[iFor1]);
    }
    return text.str();
}

double median(std::vector<double>& values)
{
    const std::size_t middle = values.size() / 2;
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(middle), values.end());
    return values[middle];
}

/**
 * Ein Datensatz mit der Blockzeit, zu der er vollständig wurde
 */
struct TimedRecord
{
    double blockTimeSeconds = 0.0;
    UsbRecord record;
};

} // namespace

UsbCaptureContent readUsbCapture(std::istream& input)
{
    std::array<char, captureMagic.size()> magic {};
    input.read(magic.data(), static_cast<std::streamsize>(magic.size()));
    if (input.gcount() != static_cast<std::streamsize>(magic.size()) || magic != captureMagic) {
        throw UsbCaptureError("kein USB-Mitschnitt (Kennung fehlt)");
    }

    UsbCaptureContent content;
    std::vector<TimedRecord> records;
    double blockTime = 0.0;
    UsbStreamDecoder decoder([&records, &blockTime](const UsbRecord& record) {
        records.push_back(TimedRecord { blockTime, record });
    });

    std::vector<std::uint8_t> block;
    while (true) {
        std::array<std::uint8_t, blockHeaderSize> header {};
        input.read(reinterpret_cast<char*>(header.data()), blockHeaderSize);
        if (input.gcount() == 0) {
            break;
        }
        if (input.gcount() != static_cast<std::streamsize>(blockHeaderSize)) {
            throw UsbCaptureError("Mitschnitt endet mitten im Blockkopf");
        }
        const std::uint64_t micros = readLittleEndian(header.data(), 8);
        const std::uint64_t length = readLittleEndian(header.data() + 8, 4);
        if (length > maximumBlockSize) {
            throw UsbCaptureError("unplausible Blocklänge: " + std::to_string(length));
        }
        block.resize(length);
        if (length != 0) {
            input.read(reinterpret_cast<char*>(block.data()), static_cast<std::streamsize>(length));
            // Ein abgeschnittener letzter Block ist normal: der Mitschnitt lief noch
            if (input.gcount() != static_cast<std::streamsize>(length)) {
                break;
            }
        }
        blockTime = static_cast<double>(micros) / microsecondsPerSecond;
        content.durationSeconds = std::max(content.durationSeconds, blockTime);
        ++content.blocks;
        decoder.feed(block);
    }
    content.stream = decoder.statistics();

    /*
     * Versatz von der ESP-Uhr auf die Uhr des Schreibers: Der Status kommt jede Sekunde und trägt
     * beide Zeiten. Der Median hält den Rückstau beim Anstecken aus, bei dem viele Datensätze mit
     * derselben Blockzeit ankommen.
     */
    std::vector<double> espOffsets;
    for (const TimedRecord& timed : records) {
        if (const auto* status = std::get_if<UsbStatusRecord>(&timed.record)) {
            espOffsets.push_back(timed.blockTimeSeconds - static_cast<double>(status->espTimeMicros) / microsecondsPerSecond);
        }
    }
    const std::optional<double> espOffset = espOffsets.empty() ? std::nullopt : std::optional(median(espOffsets));

    // Versatz von der Uhr des Schreibers auf Uhrzeit: aus den Positionsdatensätzen, die beides tragen
    std::vector<double> clockOffsets;
    for (const TimedRecord& timed : records) {
        if (const auto* position = std::get_if<UsbPositionRecord>(&timed.record); position && position->clockTimeMs) {
            clockOffsets.push_back(static_cast<double>(*position->clockTimeMs) / millisecondsPerSecond
                                   - static_cast<double>(position->writerTimeMicros) / microsecondsPerSecond);
        }
    }
    const double clockOffset = clockOffsets.empty() ? 0.0 : median(clockOffsets);
    content.hasWallClock = !clockOffsets.empty();

    std::map<std::string, std::uint64_t> framesPerStation;
    for (const TimedRecord& timed : records) {
        if (const auto* frame = std::get_if<UsbFrameRecord>(&timed.record)) {
            // Gemeldete FCS muss stimmen; dot11ToEthernet() schneidet sie dann ab
            if (frame->hasFcs && stripFcs(frame->frame).size() == frame->frame.size()) {
                ++content.fcsErrors;
                continue;
            }
            const Dot11Conversion converted = dot11ToEthernet(frame->frame);
            if (std::holds_alternative<Dot11Rejection>(converted)) {
                ++content.rejectedFrames;
                continue;
            }
            CaptureFrame captured;
            const double writerTime = espOffset
                ? static_cast<double>(frame->espTimeMicros) / microsecondsPerSecond + *espOffset
                : timed.blockTimeSeconds;
            captured.timeSeconds = writerTime + clockOffset;
            captured.rssiDbm = frame->rssiDbm;
            captured.ethernet = std::get<std::vector<std::uint8_t>>(converted);
            if (captured.ethernet.size() >= 12) {
                captured.sourceMac = macText(captured.ethernet.data() + 6);
            }
            // Signal je Sender wie stations.txt: fortlaufende Zählung, damit jede Messung als neu gilt
            StationSample sample;
            sample.systemTimeSeconds = captured.timeSeconds;
            sample.mac = captured.sourceMac;
            sample.signalDbm = frame->rssiDbm;
            sample.rxPackets = ++framesPerStation[captured.sourceMac];
            content.stations.push_back(std::move(sample));
            content.frames.push_back(std::move(captured));
        } else if (const auto* position = std::get_if<UsbPositionRecord>(&timed.record)) {
            ++content.positions;
            GnssFix fix;
            fix.systemTimeSeconds = static_cast<double>(position->writerTimeMicros) / microsecondsPerSecond + clockOffset;
            if (position->clockTimeMs) {
                fix.gnssTimeSeconds = static_cast<double>(*position->clockTimeMs) / millisecondsPerSecond;
            }
            // Ein Datensatz entsteht nur mit Position, also gilt er als 3D-Fix
            fix.mode = 3;
            fix.position = GeoPosition { position->latitudeDeg, position->longitudeDeg };
            fix.speedMps = position->speedMps;
            fix.trackDeg = position->headingDeg;
            fix.headingTrusted = position->headingTrusted;
            content.fixes.push_back(fix);
            content.motionSamples.push_back(
                { timed.blockTimeSeconds + clockOffset, position->yawRateDegPerSec, position->accelerationMps2 });
        } else if (const auto* status = std::get_if<UsbStatusRecord>(&timed.record)) {
            content.lastStatus = *status;
        }
        // Was die App an den ESP geschickt hat (Sendeerlaubnis, Betriebsart, eigene Rahmen), steht
        // im Mitschnitt mit drin und wird hier übergangen – es ist kein Empfang.
    }

    // Die Rahmen kommen über die ESP-Zeit herein; bei Rückstau liegen sie nicht in Blockreihenfolge
    std::stable_sort(content.frames.begin(), content.frames.end(),
                     [](const CaptureFrame& left, const CaptureFrame& right) { return left.timeSeconds < right.timeSeconds; });
    std::stable_sort(content.fixes.begin(), content.fixes.end(),
                     [](const GnssFix& left, const GnssFix& right) { return left.systemTimeSeconds < right.systemTimeSeconds; });
    std::stable_sort(content.motionSamples.begin(), content.motionSamples.end(),
                     [](const EgoMotionSample& left, const EgoMotionSample& right) {
                         return left.timeSeconds < right.timeSeconds;
                     });
    std::stable_sort(content.stations.begin(), content.stations.end(),
                     [](const StationSample& left, const StationSample& right) {
                         return left.systemTimeSeconds < right.systemTimeSeconds;
                     });
    return content;
}

} // namespace citsbike
