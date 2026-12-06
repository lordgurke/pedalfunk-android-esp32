// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "usb_stream.hpp"
#include <array>
#include "crc32.hpp"
#include <cmath>
#include <algorithm>
#include <limits>
#include <utility>

namespace citsbike
{

namespace
{

constexpr std::size_t crcSize = 4;
// Ein COBS-Block trägt höchstens 254 Byte, dazu das Codebyte
constexpr std::size_t maximumEncodedSize = maximumUsbRecordSize + maximumUsbRecordSize / 254 + 1;
constexpr std::uint8_t frameFlagFcs = 0x01;
constexpr std::uint8_t statusFlagRadioReady = 0x01;
// "Unbekannt" in den Feldern des Positionsdatensatzes
constexpr std::int32_t altitudeUnknown = std::numeric_limits<std::int32_t>::min();
constexpr std::uint16_t uint16Unknown = 0xFFFF;
constexpr double degreeScale = 1e7;
constexpr double centimetersPerMeter = 100.0;
constexpr double headingScale = 100.0;
// Größter gültiger Kurs: 359,99 Grad
constexpr std::uint16_t headingMaximum = 35999;
constexpr std::int16_t yawRateUnknown = std::numeric_limits<std::int16_t>::min();
constexpr double yawRateScale = 100.0;
constexpr std::uint8_t positionFlagHeadingTrusted = 0x01;
constexpr std::int16_t accelerationUnknown = std::numeric_limits<std::int16_t>::min();
constexpr double accelerationScale = 100.0;

std::uint64_t readLittleEndian(std::span<const std::uint8_t> bytes)
{
    std::uint64_t value = 0;
    for (std::size_t iFor1 = bytes.size(); iFor1 > 0; --iFor1) {
        value = (value << 8) | bytes[iFor1 - 1];
    }
    return value;
}

void appendLittleEndian(std::vector<std::uint8_t>& bytes, std::uint64_t value, std::size_t size)
{
    for (std::size_t iFor1 = 0; iFor1 < size; ++iFor1) {
        bytes.push_back(static_cast<std::uint8_t>(value >> (8 * iFor1)));
    }
}

UsbFrameRecord parseFrame(std::span<const std::uint8_t> payload)
{
    UsbFrameRecord record;
    record.espTimeMicros = readLittleEndian(payload.first(8));
    record.rssiDbm = static_cast<std::int8_t>(payload[8]);
    record.hasFcs = payload[9] & frameFlagFcs;
    const auto frame = payload.subspan(usbFrameHeaderSize);
    record.frame.assign(frame.begin(), frame.end());
    return record;
}

UsbStatusRecord parseStatus(std::span<const std::uint8_t> payload)
{
    UsbStatusRecord record;
    record.protocolVersion = payload[0];
    record.firmwareMajor = payload[1];
    record.firmwareMinor = payload[2];
    record.firmwarePatch = payload[3];
    record.channelMhz = static_cast<std::uint16_t>(readLittleEndian(payload.subspan(4, 2)));
    record.radioReady = payload[6] & statusFlagRadioReady;
    record.receivedFrames = static_cast<std::uint32_t>(readLittleEndian(payload.subspan(7, 4)));
    record.queueFull = static_cast<std::uint32_t>(readLittleEndian(payload.subspan(11, 4)));
    record.usbFull = static_cast<std::uint32_t>(readLittleEndian(payload.subspan(15, 4)));
    record.espTimeMicros = readLittleEndian(payload.subspan(19, 8));
    if (payload.size() >= usbStatusSize + usbStatusDiagnosticsSize) {
        const auto counter = [&payload](std::size_t index) {
            return static_cast<std::uint32_t>(readLittleEndian(payload.subspan(usbStatusSize + 4 * index, 4)));
        };
        record.diagnostics = UsbStatusDiagnostics { counter(0), counter(1), counter(2), counter(3), counter(4) };
    }
    if (payload.size() >= usbStatusSize + usbStatusDiagnosticsSize + usbStatusCompatibilitySize) {
        record.minimumAppVersionCode = static_cast<std::uint32_t>(
            readLittleEndian(payload.subspan(usbStatusSize + usbStatusDiagnosticsSize, usbStatusCompatibilitySize)));
    }
    constexpr std::size_t transmitOffset = usbStatusSize + usbStatusDiagnosticsSize + usbStatusCompatibilitySize;
    if (payload.size() >= transmitOffset + usbStatusTransmitSize) {
        const auto transmit = payload.subspan(transmitOffset, usbStatusTransmitSize);
        const auto counter = [&transmit](std::size_t index) {
            return static_cast<std::uint32_t>(readLittleEndian(transmit.subspan(4 + 4 * index, 4)));
        };
        UsbStatusTransmit parsed;
        parsed.capable = transmit[0] != 0;
        parsed.enabled = transmit[1] != 0;
        parsed.channelBusyPermille = static_cast<std::uint16_t>(readLittleEndian(transmit.subspan(2, 2)));
        parsed.framesSent = counter(0);
        parsed.sendErrors = counter(1);
        parsed.rejectedDisabled = counter(2);
        parsed.rejectedTooSoon = counter(3);
        parsed.rejectedDutyCycle = counter(4);
        parsed.rejectedLength = counter(5);
        parsed.bandMode = transmit[28];
        parsed.bandProtocol = transmit[29];
        parsed.bandErrors = transmit[30];
        parsed.bandErrorCode = transmit[31];
        record.transmit = parsed;
    }
    constexpr std::size_t modeOffset = transmitOffset + usbStatusTransmitSize;
    if (payload.size() >= modeOffset + usbStatusModeSize) {
        const auto block = payload.subspan(modeOffset, usbStatusModeSize);
        UsbStatusMode parsed;
        parsed.mode = block[0] != 0 ? UsbRadioMode::TxTest : UsbRadioMode::Normal;
        parsed.switchable = (block[1] & usbModeFlagSwitchable) != 0;
        parsed.canTransmit = (block[1] & usbModeFlagCanTransmit) != 0;
        parsed.normalMhz = static_cast<std::uint16_t>(readLittleEndian(block.subspan(2, 2)));
        parsed.testMhz = static_cast<std::uint16_t>(readLittleEndian(block.subspan(4, 2)));
        record.mode = parsed;
    }
    constexpr std::size_t sendErrorOffset = modeOffset + usbStatusModeSize;
    if (payload.size() >= sendErrorOffset + usbStatusSendErrorSize) {
        const auto block = payload.subspan(sendErrorOffset, usbStatusSendErrorSize);
        record.sendError = UsbStatusSendError {
            static_cast<std::uint16_t>(readLittleEndian(block.subspan(0, 2))),
            static_cast<std::uint16_t>(readLittleEndian(block.subspan(2, 2))),
        };
    }
    constexpr std::size_t txDoneOffset = sendErrorOffset + usbStatusSendErrorSize;
    if (payload.size() >= txDoneOffset + usbStatusTxDoneSize) {
        const auto block = payload.subspan(txDoneOffset, usbStatusTxDoneSize);
        record.txDone = UsbStatusTxDone {
            static_cast<std::uint32_t>(readLittleEndian(block.subspan(0, 4))),
            static_cast<std::uint32_t>(readLittleEndian(block.subspan(4, 4))),
        };
    }
    return record;
}

std::int32_t readSigned32(std::span<const std::uint8_t> bytes)
{
    return static_cast<std::int32_t>(static_cast<std::uint32_t>(readLittleEndian(bytes)));
}

UsbPositionRecord parsePosition(std::span<const std::uint8_t> payload)
{
    UsbPositionRecord record;
    record.writerTimeMicros = readLittleEndian(payload.first(8));
    record.latitudeDeg = readSigned32(payload.subspan(8, 4)) / degreeScale;
    record.longitudeDeg = readSigned32(payload.subspan(12, 4)) / degreeScale;
    if (const std::int32_t altitude = readSigned32(payload.subspan(16, 4)); altitude != altitudeUnknown) {
        record.altitudeMeters = altitude / centimetersPerMeter;
    }
    if (const auto speed = static_cast<std::uint16_t>(readLittleEndian(payload.subspan(20, 2))); speed != uint16Unknown) {
        record.speedMps = speed / centimetersPerMeter;
    }
    if (const auto heading = static_cast<std::uint16_t>(readLittleEndian(payload.subspan(22, 2))); heading <= headingMaximum) {
        record.headingDeg = heading / headingScale;
    }
    if (const auto accuracy = static_cast<std::uint16_t>(readLittleEndian(payload.subspan(24, 2))); accuracy != uint16Unknown) {
        record.accuracyMeters = accuracy / centimetersPerMeter;
    }
    if (const std::uint64_t clock = readLittleEndian(payload.subspan(26, 8)); clock != 0) {
        record.clockTimeMs = static_cast<std::int64_t>(clock);
    }
    // Fassung 2: Drehrate und Flags. Ältere Mitschnitte enden hier, das ist kein Fehler.
    if (payload.size() >= usbPositionSize + usbPositionMotionSize) {
        const auto raw = static_cast<std::int16_t>(static_cast<std::uint16_t>(readLittleEndian(payload.subspan(34, 2))));
        if (raw != yawRateUnknown) {
            record.yawRateDegPerSec = raw / yawRateScale;
        }
        record.headingTrusted = (payload[36] & positionFlagHeadingTrusted) != 0;
    }
    // Fassung 3: Längsbeschleunigung
    if (payload.size() >= usbPositionSize + usbPositionMotionSize + usbPositionAccelerationSize) {
        const auto raw = static_cast<std::int16_t>(static_cast<std::uint16_t>(readLittleEndian(payload.subspan(37, 2))));
        if (raw != accelerationUnknown) {
            record.accelerationMps2 = raw / accelerationScale;
        }
    }
    return record;
}

/**
 * Rundet und begrenzt auf den Wertebereich; nullopt wird zur "unbekannt"-Marke
 */
std::uint16_t toScaledUint16(const std::optional<double>& value, double scale)
{
    if (!value || !std::isfinite(*value) || *value < 0.0) {
        return uint16Unknown;
    }
    const double scaled = std::round(*value * scale);
    return scaled >= uint16Unknown ? static_cast<std::uint16_t>(uint16Unknown - 1) : static_cast<std::uint16_t>(scaled);
}

} // namespace

std::vector<std::uint8_t> cobsEncode(std::span<const std::uint8_t> data)
{
    std::vector<std::uint8_t> encoded;
    encoded.reserve(data.size() + data.size() / 254 + 1);
    std::size_t codeIndex = 0;
    std::uint8_t code = 1;
    encoded.push_back(0);
    for (std::size_t iFor1 = 0; iFor1 < data.size(); ++iFor1) {
        const std::uint8_t byte = data[iFor1];
        if (byte != 0) {
            encoded.push_back(byte);
            ++code;
        }
        if (byte == 0 || code == 0xFF) {
            encoded[codeIndex] = code;
            code = 1;
            // Endet die Eingabe mit einem vollen Block, folgt kein weiteres Codebyte
            if (byte == 0 || iFor1 + 1 < data.size()) {
                codeIndex = encoded.size();
                encoded.push_back(0);
            } else {
                return encoded;
            }
        }
    }
    encoded[codeIndex] = code;
    return encoded;
}

std::optional<std::vector<std::uint8_t>> cobsDecode(std::span<const std::uint8_t> encoded)
{
    std::vector<std::uint8_t> decoded;
    decoded.reserve(encoded.size());
    std::size_t index = 0;
    while (index < encoded.size()) {
        const std::uint8_t code = encoded[index++];
        if (code == 0 || index + code - 1 > encoded.size()) {
            return std::nullopt;
        }
        for (std::uint8_t iFor1 = 1; iFor1 < code; ++iFor1) {
            const std::uint8_t byte = encoded[index++];
            if (byte == 0) {
                return std::nullopt;
            }
            decoded.push_back(byte);
        }
        if (code != 0xFF && index < encoded.size()) {
            decoded.push_back(0);
        }
    }
    return decoded;
}

std::vector<std::uint8_t> encodeUsbRecord(std::uint8_t type, std::span<const std::uint8_t> payload)
{
    std::vector<std::uint8_t> record;
    record.reserve(1 + payload.size() + crcSize);
    record.push_back(type);
    record.insert(record.end(), payload.begin(), payload.end());
    appendLittleEndian(record, crc32(record), crcSize);
    std::vector<std::uint8_t> encoded = cobsEncode(record);
    encoded.push_back(0);
    return encoded;
}

std::vector<std::uint8_t> encodeUsbRecord(const UsbRecord& record)
{
    std::vector<std::uint8_t> payload;
    if (const auto* frame = std::get_if<UsbFrameRecord>(&record)) {
        appendLittleEndian(payload, frame->espTimeMicros, 8);
        payload.push_back(static_cast<std::uint8_t>(frame->rssiDbm));
        payload.push_back(frame->hasFcs ? frameFlagFcs : 0);
        payload.insert(payload.end(), frame->frame.begin(), frame->frame.end());
        return encodeUsbRecord(static_cast<std::uint8_t>(UsbRecordType::frame), payload);
    }
    if (const auto* position = std::get_if<UsbPositionRecord>(&record)) {
        appendLittleEndian(payload, position->writerTimeMicros, 8);
        appendLittleEndian(payload, static_cast<std::uint32_t>(static_cast<std::int32_t>(
            std::llround(position->latitudeDeg * degreeScale))), 4);
        appendLittleEndian(payload, static_cast<std::uint32_t>(static_cast<std::int32_t>(
            std::llround(position->longitudeDeg * degreeScale))), 4);
        const std::int32_t altitude = position->altitudeMeters && std::isfinite(*position->altitudeMeters)
            ? static_cast<std::int32_t>(std::llround(*position->altitudeMeters * centimetersPerMeter))
            : altitudeUnknown;
        appendLittleEndian(payload, static_cast<std::uint32_t>(altitude), 4);
        appendLittleEndian(payload, toScaledUint16(position->speedMps, centimetersPerMeter), 2);
        // Kurs im Kreis halten: 359,999 Grad darf nicht auf die "unbekannt"-Marke laufen
        std::uint16_t heading = uint16Unknown;
        if (position->headingDeg && std::isfinite(*position->headingDeg)) {
            const double wrapped = std::fmod(std::fmod(*position->headingDeg, 360.0) + 360.0, 360.0);
            heading = static_cast<std::uint16_t>(std::llround(wrapped * headingScale) % (headingMaximum + 1));
        }
        appendLittleEndian(payload, heading, 2);
        appendLittleEndian(payload, toScaledUint16(position->accuracyMeters, centimetersPerMeter), 2);
        appendLittleEndian(payload, static_cast<std::uint64_t>(position->clockTimeMs.value_or(0)), 8);
        std::int16_t yawRate = yawRateUnknown;
        if (position->yawRateDegPerSec && std::isfinite(*position->yawRateDegPerSec)) {
            const double scaled = std::round(*position->yawRateDegPerSec * yawRateScale);
            yawRate = static_cast<std::int16_t>(std::clamp(scaled, static_cast<double>(yawRateUnknown + 1),
                                                           static_cast<double>(std::numeric_limits<std::int16_t>::max())));
        }
        appendLittleEndian(payload, static_cast<std::uint16_t>(yawRate), 2);
        payload.push_back(position->headingTrusted ? positionFlagHeadingTrusted : 0);
        std::int16_t acceleration = accelerationUnknown;
        if (position->accelerationMps2 && std::isfinite(*position->accelerationMps2)) {
            const double scaled = std::round(*position->accelerationMps2 * accelerationScale);
            acceleration = static_cast<std::int16_t>(std::clamp(scaled, static_cast<double>(accelerationUnknown + 1),
                                                                static_cast<double>(std::numeric_limits<std::int16_t>::max())));
        }
        appendLittleEndian(payload, static_cast<std::uint16_t>(acceleration), 2);
        return encodeUsbRecord(static_cast<std::uint8_t>(UsbRecordType::position), payload);
    }
    if (const auto* txFrame = std::get_if<UsbTxFrameRecord>(&record)) {
        return encodeUsbRecord(static_cast<std::uint8_t>(UsbRecordType::txFrame), txFrame->frame);
    }
    if (const auto* modeRecord = std::get_if<UsbModeRecord>(&record)) {
        const std::array<std::uint8_t, 1> value { static_cast<std::uint8_t>(modeRecord->mode) };
        return encodeUsbRecord(static_cast<std::uint8_t>(UsbRecordType::mode), value);
    }
    if (const auto* txControl = std::get_if<UsbTxControlRecord>(&record)) {
        const std::array<std::uint8_t, 1> flag { static_cast<std::uint8_t>(txControl->enabled ? 1 : 0) };
        return encodeUsbRecord(static_cast<std::uint8_t>(UsbRecordType::txControl), flag);
    }
    const auto& status = std::get<UsbStatusRecord>(record);
    payload.push_back(status.protocolVersion);
    payload.push_back(status.firmwareMajor);
    payload.push_back(status.firmwareMinor);
    payload.push_back(status.firmwarePatch);
    appendLittleEndian(payload, status.channelMhz, 2);
    payload.push_back(status.radioReady ? statusFlagRadioReady : 0);
    appendLittleEndian(payload, status.receivedFrames, 4);
    appendLittleEndian(payload, status.queueFull, 4);
    appendLittleEndian(payload, status.usbFull, 4);
    appendLittleEndian(payload, status.espTimeMicros, 8);
    if (const auto& diagnostics = status.diagnostics) {
        for (const std::uint32_t counter : { diagnostics->framesSeen, diagnostics->rxErrors, diagnostics->notBroadcast,
                                             diagnostics->badLength, diagnostics->phyReapplied }) {
            appendLittleEndian(payload, counter, 4);
        }
        // Steht hinter den Zählern: ohne sie gibt es keinen Platz für die Angabe
        if (status.minimumAppVersionCode) {
            appendLittleEndian(payload, *status.minimumAppVersionCode, usbStatusCompatibilitySize);
            // Und der Sendeteil wiederum hinter der Verträglichkeitsangabe
            if (const auto& transmit = status.transmit) {
                payload.push_back(transmit->capable ? 1 : 0);
                payload.push_back(transmit->enabled ? 1 : 0);
                appendLittleEndian(payload, transmit->channelBusyPermille, 2);
                for (const std::uint32_t counter : { transmit->framesSent, transmit->sendErrors,
                                                     transmit->rejectedDisabled, transmit->rejectedTooSoon,
                                                     transmit->rejectedDutyCycle, transmit->rejectedLength }) {
                    appendLittleEndian(payload, counter, 4);
                }
                payload.push_back(transmit->bandMode);
                payload.push_back(transmit->bandProtocol);
                payload.push_back(transmit->bandErrors);
                payload.push_back(transmit->bandErrorCode);
                // Und die Betriebsart hinter dem Sendeteil
                if (const auto& mode = status.mode) {
                    payload.push_back(static_cast<std::uint8_t>(mode->mode));
                    payload.push_back(static_cast<std::uint8_t>(
                        (mode->switchable ? usbModeFlagSwitchable : 0)
                        | (mode->canTransmit ? usbModeFlagCanTransmit : 0)));
                    appendLittleEndian(payload, mode->normalMhz, 2);
                    appendLittleEndian(payload, mode->testMhz, 2);
                    // Und die Sendefehler hinter der Betriebsart
                    if (const auto& sendError = status.sendError) {
                        appendLittleEndian(payload, sendError->first, 2);
                        appendLittleEndian(payload, sendError->last, 2);
                        // Und die Sendebestätigungen hinter den Sendefehlern
                        if (const auto& txDone = status.txDone) {
                            appendLittleEndian(payload, txDone->success, 4);
                            appendLittleEndian(payload, txDone->failed, 4);
                        }
                    }
                }
            }
        }
    }
    return encodeUsbRecord(static_cast<std::uint8_t>(UsbRecordType::status), payload);
}

UsbStreamDecoder::UsbStreamDecoder(RecordHandler handler) :
    handler_(std::move(handler))
{
    encoded_.reserve(maximumEncodedSize);
}

void UsbStreamDecoder::feed(std::span<const std::uint8_t> bytes)
{
    for (const std::uint8_t byte : bytes) {
        if (byte == 0) {
            finishRecord();
            continue;
        }
        if (overflow_) {
            continue;
        }
        if (encoded_.size() == maximumEncodedSize) {
            ++statistics_.oversized;
            overflow_ = true;
            encoded_.clear();
            continue;
        }
        encoded_.push_back(byte);
    }
}

void UsbStreamDecoder::finishRecord()
{
    if (overflow_) {
        overflow_ = false;
        return;
    }
    // Leere Abschnitte (mehrere 0x00 hintereinander, Sync am Anfang) sind kein Fehler
    if (encoded_.empty()) {
        return;
    }
    const auto record = cobsDecode(encoded_);
    encoded_.clear();
    if (!record) {
        ++statistics_.cobsErrors;
        return;
    }
    if (record->size() > maximumUsbRecordSize) {
        ++statistics_.oversized;
        return;
    }
    if (record->size() < 1 + crcSize) {
        ++statistics_.malformed;
        return;
    }
    const std::span<const std::uint8_t> content(record->data(), record->size() - crcSize);
    const std::uint32_t transmitted = static_cast<std::uint32_t>(readLittleEndian(std::span(*record).last(crcSize)));
    if (crc32(content) != transmitted) {
        ++statistics_.crcErrors;
        return;
    }
    dispatch(content);
}

void UsbStreamDecoder::dispatch(std::span<const std::uint8_t> record)
{
    const std::uint8_t type = record[0];
    const auto payload = record.subspan(1);
    switch (type) {
        case static_cast<std::uint8_t>(UsbRecordType::frame):
            if (payload.size() < usbFrameHeaderSize) {
                ++statistics_.malformed;
                return;
            }
            ++statistics_.records;
            handler_(parseFrame(payload));
            return;
        case static_cast<std::uint8_t>(UsbRecordType::status):
            // Längere Status einer neueren Firmware: bekannte Felder lesen (auch die Diagnose), den Rest übergehen
            if (payload.size() < usbStatusSize) {
                ++statistics_.malformed;
                return;
            }
            ++statistics_.records;
            handler_(parseStatus(payload));
            return;
        case static_cast<std::uint8_t>(UsbRecordType::position):
            // Längere Datensätze einer neueren Fassung: bekannte Felder lesen, den Rest übergehen
            if (payload.size() < usbPositionSize) {
                ++statistics_.malformed;
                return;
            }
            ++statistics_.records;
            handler_(parsePosition(payload));
            return;
        case static_cast<std::uint8_t>(UsbRecordType::txControl):
            if (payload.empty()) {
                ++statistics_.malformed;
                return;
            }
            ++statistics_.records;
            handler_(UsbTxControlRecord { payload[0] != 0 });
            return;
        case static_cast<std::uint8_t>(UsbRecordType::mode):
            if (payload.empty()) {
                ++statistics_.malformed;
                return;
            }
            ++statistics_.records;
            handler_(UsbModeRecord { payload[0] != 0 ? UsbRadioMode::TxTest : UsbRadioMode::Normal });
            return;
        case static_cast<std::uint8_t>(UsbRecordType::txFrame): {
            // Von der App zum ESP; im Mitschnitt steht damit auch, was gesendet wurde
            if (payload.empty() || payload.size() > maximumDot11FrameSize) {
                ++statistics_.malformed;
                return;
            }
            ++statistics_.records;
            UsbTxFrameRecord parsed;
            parsed.frame.assign(payload.begin(), payload.end());
            handler_(parsed);
            return;
        }
        default:
            ++statistics_.unknownType;
            return;
    }
}

} // namespace citsbike
