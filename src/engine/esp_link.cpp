// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "esp_link.hpp"

namespace citsbike
{

EspLink::EspLink() :
    decoder_([this](const UsbRecord& record) { handleRecord(record); })
{
}

void EspLink::feed(std::span<const std::uint8_t> bytes, TimePoint receivedAt)
{
    feedTime_ = receivedAt;
    decoder_.feed(bytes);
}

bool EspLink::isUpAt(TimePoint now) const
{
    return status_ && status_->radioReady && statusTime_ && now - *statusTime_ <= statusTimeout;
}

EspLinkStatistics EspLink::linkStatistics() const
{
    return EspLinkStatistics { decoder_.statistics(), fcsErrors_, rejected_, positions_, positionsIgnored_,
                               transmittedFrames_ };
}

void EspLink::handleRecord(const UsbRecord& record)
{
    if (const auto* frame = std::get_if<UsbFrameRecord>(&record)) {
        handleFrame(*frame);
    } else if (const auto* position = std::get_if<UsbPositionRecord>(&record)) {
        handlePosition(*position);
    } else if (std::holds_alternative<UsbTxFrameRecord>(record)) {
        // Eigene Sendungen aus einem Mitschnitt: nur zählen, nicht als Empfang behandeln
        ++transmittedFrames_;
    } else if (std::holds_alternative<UsbTxControlRecord>(record)) {
        // Sendeerlaubnis an den ESP; für den Empfangsweg bedeutungslos
    } else if (std::holds_alternative<UsbModeRecord>(record)) {
        /*
         * Betriebsart an den ESP. In einem Mitschnitt steht sie mit drin, für den Empfangsweg
         * bedeutet sie nichts – die Frequenz, die daraus folgt, meldet der ESP im Status.
         */
    } else {
        handleStatus(std::get<UsbStatusRecord>(record));
    }
}

void EspLink::handleFrame(const UsbFrameRecord& record)
{
    // Gemeldete FCS muss stimmen; dot11ToEthernet() schneidet sie dann ab
    if (record.hasFcs && stripFcs(record.frame).size() == record.frame.size()) {
        ++fcsErrors_;
        return;
    }
    const Dot11Conversion converted = dot11ToEthernet(record.frame);
    if (const auto* rejection = std::get_if<Dot11Rejection>(&converted)) {
        ++rejected_[*rejection];
        return;
    }
    inject(std::get<std::vector<std::uint8_t>>(converted));
}

void EspLink::handlePosition(const UsbPositionRecord& record)
{
    if (!positionListener_) {
        ++positionsIgnored_;
        return;
    }
    ++positions_;
    positionListener_(record);
}

void EspLink::handleStatus(const UsbStatusRecord& record)
{
    const bool changed = !status_ || status_->radioReady != record.radioReady || status_->channelMhz != record.channelMhz
        || status_->protocolVersion != record.protocolVersion || status_->firmwareMajor != record.firmwareMajor
        || status_->firmwareMinor != record.firmwareMinor || status_->firmwarePatch != record.firmwarePatch;
    status_ = record;
    statusTime_ = feedTime_;
    if (changed && statusListener_) {
        statusListener_(record);
    }
}

std::optional<EspFirmware> espFirmwareOf(const EspLink& link)
{
    const auto& status = link.espStatus();
    if (!status) {
        return std::nullopt;
    }
    EspFirmware firmware { status->firmwareMajor, status->firmwareMinor, status->firmwarePatch,
                           status->protocolVersion, status->minimumAppVersionCode,
                           status->transmit && status->transmit->capable };
    if (const auto& mode = status->mode) {
        firmware.modeSwitchable = mode->switchable;
        firmware.txTestMode = mode->mode == UsbRadioMode::TxTest;
        firmware.normalMhz = mode->normalMhz;
        firmware.testMhz = mode->testMhz;
    }
    return firmware;
}

EgoReport toEgoReport(const UsbPositionRecord& record)
{
    EgoReport report;
    report.position = GeoPosition { record.latitudeDeg, record.longitudeDeg };
    report.speedMps = record.speedMps;
    report.headingDeg = record.headingDeg;
    report.accuracyMeters = record.accuracyMeters;
    report.ageSeconds = 0.0;
    // Geht in die Vorausberechnung der eigenen Bahn ein (CTRV), nicht nur in die Kurvenanzeige
    report.yawRateDegPerSec = record.yawRateDegPerSec;
    report.headingTrusted = record.headingTrusted;
    // Bremsen und Anfahren gehen in die Bewertung ein – ohne sie wäre die Wiedergabe nicht dieselbe Lage
    report.accelerationMps2 = record.accelerationMps2;
    return report;
}

} // namespace citsbike
