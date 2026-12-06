// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

/*
 * Kodierung der ESP32-Firmware (firmware/esp32c5/main/usb_record.c) gegen dieselben Vektoren wie
 * its-rx und esp-sim: Was die Firmware sendet, muss Byte für Byte passen.
 */

#include "usb_record.h"
#include "usb_stream.hpp"
#include "fixtures/hex.hpp"
#include <boost/json.hpp>
#include <gtest/gtest.h>
#include <fstream>
#include <sstream>

using citsbike::fixtures::fromHex;

namespace
{

using Bytes = std::vector<std::uint8_t>;

boost::json::object loadVectors()
{
    std::ifstream file(std::string(CITSBIKE_FIXTURE_DIR) + "/usb-stream-vectors.json");
    std::stringstream content;
    content << file.rdbuf();
    return boost::json::parse(content.str()).as_object();
}

Bytes encode(std::uint8_t type, const Bytes& payload)
{
    Bytes scratch(payload.size() + 5);
    Bytes output(USB_MAX_ENCODED_SIZE);
    output.resize(usb_encode_record(type, payload.data(), payload.size(), scratch.data(), output.data()));
    return output;
}

} // namespace

TEST(FirmwareRecord, CrcMatchesIeee8023)
{
    const std::string text = "123456789";
    EXPECT_EQ(usb_crc32(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()), 0xCBF43926u);
}

TEST(FirmwareRecord, CobsMatchesSharedVectors)
{
    const boost::json::object vectors = loadVectors();
    for (const auto& entry : vectors.at("cobs").as_array()) {
        const Bytes data = fromHex(entry.at("data").as_string());
        Bytes output(data.size() + data.size() / 254 + 1);
        output.resize(usb_cobs_encode(data.data(), data.size(), output.data()));
        EXPECT_EQ(output, fromHex(entry.at("encoded").as_string()));
    }
}

TEST(FirmwareRecord, FramesMatchSharedVectors)
{
    const boost::json::object vectors = loadVectors();
    for (const auto& entry : vectors.at("frames").as_array()) {
        const auto& vector = entry.as_object();
        const Bytes frame = fromHex(vector.at("frame").as_string());
        Bytes payload(USB_FRAME_HEADER_SIZE);
        usb_frame_header(payload.data(), vector.at("espTimeMicros").to_number<std::uint64_t>(),
                         vector.at("rssiDbm").to_number<std::int8_t>(), vector.at("hasFcs").as_bool());
        payload.insert(payload.end(), frame.begin(), frame.end());
        EXPECT_EQ(encode(USB_RECORD_FRAME, payload), fromHex(vector.at("encoded").as_string()));
    }
}

TEST(FirmwareRecord, StatusMatchesSharedVectors)
{
    const boost::json::object vectors = loadVectors();
    for (const auto& entry : vectors.at("status").as_array()) {
        const auto& vector = entry.as_object();
        const auto& firmware = vector.at("firmware").as_array();
        usb_status_t status {};
        status.firmware_major = firmware.at(0).to_number<std::uint8_t>();
        status.firmware_minor = firmware.at(1).to_number<std::uint8_t>();
        status.firmware_patch = firmware.at(2).to_number<std::uint8_t>();
        status.channel_mhz = vector.at("channelMhz").to_number<std::uint16_t>();
        status.radio_ready = vector.at("radioReady").as_bool();
        status.received_frames = vector.at("receivedFrames").to_number<std::uint32_t>();
        status.queue_full = vector.at("queueFull").to_number<std::uint32_t>();
        status.usb_full = vector.at("usbFull").to_number<std::uint32_t>();
        status.esp_time_us = vector.at("espTimeMicros").to_number<std::uint64_t>();
        Bytes payload(USB_STATUS_SIZE);
        usb_status_payload(&status, payload.data());
        if (const auto* diagnostics = vector.if_contains("diagnostics")) {
            const auto& counters = diagnostics->as_object();
            status.diagnostics.frames_seen = counters.at("framesSeen").to_number<std::uint32_t>();
            status.diagnostics.rx_errors = counters.at("rxErrors").to_number<std::uint32_t>();
            status.diagnostics.not_broadcast = counters.at("notBroadcast").to_number<std::uint32_t>();
            status.diagnostics.bad_length = counters.at("badLength").to_number<std::uint32_t>();
            status.diagnostics.phy_reapplied = counters.at("phyReapplied").to_number<std::uint32_t>();
            payload.resize(USB_STATUS_SIZE + USB_STATUS_DIAGNOSTICS_SIZE);
            usb_status_diagnostics(&status, payload.data() + USB_STATUS_SIZE);
        }
        if (const auto* minimum = vector.if_contains("minAppVersionCode")) {
            status.min_app_version_code = minimum->to_number<std::uint32_t>();
            payload.resize(USB_STATUS_SIZE + USB_STATUS_DIAGNOSTICS_SIZE + USB_STATUS_COMPATIBILITY_SIZE);
            usb_status_compatibility(&status, payload.data() + USB_STATUS_SIZE + USB_STATUS_DIAGNOSTICS_SIZE);
        }
        if (const auto* transmit = vector.if_contains("transmit")) {
            const auto& fields = transmit->as_object();
            status.transmit.capable = fields.at("capable").as_bool();
            status.transmit.enabled = fields.at("enabled").as_bool();
            status.transmit.channel_busy_permille = fields.at("channelBusyPermille").to_number<std::uint16_t>();
            status.transmit.frames_sent = fields.at("framesSent").to_number<std::uint32_t>();
            status.transmit.send_errors = fields.at("sendErrors").to_number<std::uint32_t>();
            status.transmit.rejected_disabled = fields.at("rejectedDisabled").to_number<std::uint32_t>();
            status.transmit.rejected_too_soon = fields.at("rejectedTooSoon").to_number<std::uint32_t>();
            status.transmit.rejected_duty_cycle = fields.at("rejectedDutyCycle").to_number<std::uint32_t>();
            status.transmit.rejected_length = fields.at("rejectedLength").to_number<std::uint32_t>();
            // Die Banddiagnose fehlt in älteren Datensätzen; dort steht 0 für „nicht abgefragt"
            const auto byteOrZero = [&fields](std::string_view key) -> std::uint8_t {
                const auto* value = fields.if_contains(key);
                return value == nullptr ? 0 : value->to_number<std::uint8_t>();
            };
            status.transmit.band_mode = byteOrZero("bandMode");
            status.transmit.band_protocol = byteOrZero("bandProtocol");
            status.transmit.band_errors = byteOrZero("bandErrors");
            status.transmit.band_error_code = byteOrZero("bandErrorCode");
            const std::size_t offset =
                USB_STATUS_SIZE + USB_STATUS_DIAGNOSTICS_SIZE + USB_STATUS_COMPATIBILITY_SIZE;
            payload.resize(offset + USB_STATUS_TRANSMIT_SIZE);
            usb_status_transmit(&status, payload.data() + offset);
        }
        if (const auto* mode = vector.if_contains("mode")) {
            const auto& fields = mode->as_object();
            status.mode.mode = fields.at("mode").to_number<std::uint8_t>();
            status.mode.flags = static_cast<std::uint8_t>(
                (fields.at("switchable").as_bool() ? USB_MODE_FLAG_SWITCHABLE : 0)
                | (fields.at("canTransmit").as_bool() ? USB_MODE_FLAG_CAN_TRANSMIT : 0));
            status.mode.normal_mhz = fields.at("normalMhz").to_number<std::uint16_t>();
            status.mode.test_mhz = fields.at("testMhz").to_number<std::uint16_t>();
            const std::size_t offset = USB_STATUS_SIZE + USB_STATUS_DIAGNOSTICS_SIZE
                + USB_STATUS_COMPATIBILITY_SIZE + USB_STATUS_TRANSMIT_SIZE;
            payload.resize(offset + USB_STATUS_MODE_SIZE);
            usb_status_mode(&status, payload.data() + offset);
        }
        if (const auto* sendError = vector.if_contains("sendError")) {
            const auto& fields = sendError->as_object();
            status.transmit.first_send_error = fields.at("first").to_number<std::uint16_t>();
            status.transmit.last_send_error = fields.at("last").to_number<std::uint16_t>();
            const std::size_t offset = USB_STATUS_SIZE + USB_STATUS_DIAGNOSTICS_SIZE
                + USB_STATUS_COMPATIBILITY_SIZE + USB_STATUS_TRANSMIT_SIZE + USB_STATUS_MODE_SIZE;
            payload.resize(offset + USB_STATUS_SEND_ERROR_SIZE);
            usb_status_send_error(&status, payload.data() + offset);
        }
        if (const auto* txDone = vector.if_contains("txDone")) {
            const auto& fields = txDone->as_object();
            status.transmit.tx_done_success = fields.at("success").to_number<std::uint32_t>();
            status.transmit.tx_done_failed = fields.at("failed").to_number<std::uint32_t>();
            const std::size_t offset = USB_STATUS_SIZE + USB_STATUS_DIAGNOSTICS_SIZE
                + USB_STATUS_COMPATIBILITY_SIZE + USB_STATUS_TRANSMIT_SIZE + USB_STATUS_MODE_SIZE
                + USB_STATUS_SEND_ERROR_SIZE;
            payload.resize(offset + USB_STATUS_TX_DONE_SIZE);
            usb_status_tx_done(&status, payload.data() + offset);
        }
        EXPECT_EQ(encode(USB_RECORD_STATUS, payload), fromHex(vector.at("encoded").as_string()));
    }
}

/**
 * Die Gegenrichtung: Die Firmware muss lesen können, was die App ihr schickt – gegen dieselben
 * Vektoren, die auch C++ und Python prüfen.
 */
TEST(FirmwareRecord, DecodesTransmitFramesFromSharedVectors)
{
    const boost::json::object vectors = loadVectors();
    for (const auto& entry : vectors.at("txFrames").as_array()) {
        const auto& vector = entry.as_object();
        const Bytes expected = fromHex(vector.at("frame").as_string());
        Bytes line = fromHex(vector.at("encoded").as_string());
        // Auf der Leitung folgt ein 0x00; der Dekoder bekommt den Abschnitt ohne dieses
        ASSERT_FALSE(line.empty());
        ASSERT_EQ(line.back(), 0x00);
        line.pop_back();

        Bytes scratch(line.size());
        std::uint8_t type = 0;
        const std::uint8_t* payload = nullptr;
        std::size_t length = 0;
        ASSERT_TRUE(usb_decode_record(line.data(), line.size(), scratch.data(), &type, &payload, &length));
        EXPECT_EQ(type, USB_RECORD_TX_FRAME);
        EXPECT_EQ(Bytes(payload, payload + length), expected);
    }
}

/**
 * COBS in beide Richtungen, gegen dieselben Vektoren
 */
TEST(FirmwareRecord, CobsDecodeMatchesSharedVectors)
{
    const boost::json::object vectors = loadVectors();
    for (const auto& entry : vectors.at("cobs").as_array()) {
        const auto& vector = entry.as_object();
        const Bytes data = fromHex(vector.at("data").as_string());
        const Bytes encoded = fromHex(vector.at("encoded").as_string());

        Bytes output(encoded.size());
        std::size_t decoded = 0;
        ASSERT_TRUE(usb_cobs_decode(encoded.data(), encoded.size(), output.data(), &decoded))
            << "Kodierung: " << vector.at("encoded").as_string();
        output.resize(decoded);
        EXPECT_EQ(output, data);
    }
}

/**
 * Gestörte Datensätze dürfen nicht durchkommen – sonst sendet der ESP Müll über die Luft
 */
TEST(FirmwareRecord, RejectsBrokenRecords)
{
    const Bytes frame { 0x88, 0x00, 0x00, 0x00 };
    Bytes line = encode(USB_RECORD_TX_FRAME, frame);
    ASSERT_FALSE(line.empty());
    line.pop_back();

    Bytes scratch(line.size() + 1);
    std::uint8_t type = 0;
    const std::uint8_t* payload = nullptr;
    std::size_t length = 0;
    ASSERT_TRUE(usb_decode_record(line.data(), line.size(), scratch.data(), &type, &payload, &length));

    // Ein verändertes Byte muss die CRC-Prüfung auffangen
    Bytes damaged = line;
    damaged[damaged.size() / 2] ^= 0x20;
    EXPECT_FALSE(usb_decode_record(damaged.data(), damaged.size(), scratch.data(), &type, &payload, &length));

    // Eine 0x00 darf in der Kodierung nicht vorkommen
    Bytes withZero = line;
    withZero[1] = 0x00;
    EXPECT_FALSE(usb_decode_record(withZero.data(), withZero.size(), scratch.data(), &type, &payload, &length));

    // Zu kurz für Typ und CRC
    const Bytes stub { 0x02, 0x11 };
    EXPECT_FALSE(usb_decode_record(stub.data(), stub.size(), scratch.data(), &type, &payload, &length));

    // Ein Codebyte, das über das Ende hinausweist
    const Bytes overrun { 0x10, 0x11, 0x12 };
    EXPECT_FALSE(usb_decode_record(overrun.data(), overrun.size(), scratch.data(), &type, &payload, &length));
}

/**
 * Was die Firmware kodiert, muss sie auch wieder lesen können
 */
TEST(FirmwareRecord, EncodeAndDecodeAreInverse)
{
    for (const std::size_t size : { std::size_t { 1 }, std::size_t { 253 }, std::size_t { 254 },
                                    std::size_t { 255 }, std::size_t { 600 } }) {
        Bytes payload(size);
        for (std::size_t iFor1 = 0; iFor1 < size; ++iFor1) {
            // Mit Nullen, damit COBS wirklich etwas zu tun hat
            payload[iFor1] = static_cast<std::uint8_t>(iFor1 % 7 == 0 ? 0 : iFor1);
        }
        Bytes line = encode(USB_RECORD_TX_FRAME, payload);
        ASSERT_FALSE(line.empty()) << "Länge " << size;
        line.pop_back();

        Bytes scratch(line.size());
        std::uint8_t type = 0;
        const std::uint8_t* decoded = nullptr;
        std::size_t length = 0;
        ASSERT_TRUE(usb_decode_record(line.data(), line.size(), scratch.data(), &type, &decoded, &length))
            << "Länge " << size;
        EXPECT_EQ(type, USB_RECORD_TX_FRAME);
        EXPECT_EQ(Bytes(decoded, decoded + length), payload) << "Länge " << size;
    }
}

TEST(FirmwareRecord, LimitsAgreeWithReceiver)
{
    EXPECT_EQ(USB_MAX_RECORD_SIZE, citsbike::maximumUsbRecordSize);
    EXPECT_EQ(USB_STATUS_SIZE, citsbike::usbStatusSize);
    EXPECT_EQ(USB_STATUS_DIAGNOSTICS_SIZE, citsbike::usbStatusDiagnosticsSize);
    EXPECT_EQ(USB_STATUS_COMPATIBILITY_SIZE, citsbike::usbStatusCompatibilitySize);
    EXPECT_EQ(USB_STATUS_TRANSMIT_SIZE, citsbike::usbStatusTransmitSize);
    EXPECT_EQ(USB_STATUS_SEND_ERROR_SIZE, citsbike::usbStatusSendErrorSize);
    EXPECT_EQ(USB_STATUS_TX_DONE_SIZE, citsbike::usbStatusTxDoneSize);
    EXPECT_EQ(USB_RECORD_TX_FRAME, static_cast<std::uint8_t>(citsbike::UsbRecordType::txFrame));
    EXPECT_EQ(USB_FRAME_HEADER_SIZE, citsbike::usbFrameHeaderSize);
    // Zu lang: gar nicht erst kodieren
    const Bytes huge(USB_MAX_RECORD_SIZE, 0x11);
    EXPECT_TRUE(encode(USB_RECORD_FRAME, huge).empty());
}
