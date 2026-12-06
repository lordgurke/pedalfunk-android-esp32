// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

/*
 * USB-Protokoll zum ESP32 – gegen dieselben Vektoren wie esp-sim (tools/esp-sim/usb_stream.py)
 */

#include "dot11_frame.hpp"
#include "usb_stream.hpp"
#include "fixtures/hex.hpp"
#include <boost/json.hpp>
#include <gtest/gtest.h>
#include <fstream>
#include <sstream>
#include <string_view>

using namespace citsbike;
using citsbike::fixtures::fromHex;

namespace
{

using Bytes = std::vector<std::uint8_t>;

boost::json::object loadVectors()
{
    const std::string path = std::string(CITSBIKE_FIXTURE_DIR) + "/usb-stream-vectors.json";
    std::ifstream file(path);
    if (!file) {
        throw std::runtime_error("Fixture fehlt: " + path);
    }
    std::stringstream content;
    content << file.rdbuf();
    return boost::json::parse(content.str()).as_object();
}

Bytes hexField(const boost::json::object& object, std::string_view key)
{
    return fromHex(object.at(key).as_string());
}

UsbFrameRecord frameFromVector(const boost::json::object& vector)
{
    UsbFrameRecord record;
    record.espTimeMicros = vector.at("espTimeMicros").to_number<std::uint64_t>();
    record.rssiDbm = vector.at("rssiDbm").to_number<std::int8_t>();
    record.hasFcs = vector.at("hasFcs").as_bool();
    record.frame = hexField(vector, "frame");
    return record;
}

/**
 * Ein Byte aus dem Vektor, 0 wenn der Schlüssel fehlt
 */
std::uint8_t optionalByte(const boost::json::object& object, std::string_view key)
{
    const auto* value = object.if_contains(key);
    return value == nullptr ? 0 : value->to_number<std::uint8_t>();
}

UsbStatusRecord statusFromVector(const boost::json::object& vector)
{
    const auto& firmware = vector.at("firmware").as_array();
    UsbStatusRecord record;
    record.protocolVersion = vector.at("protocolVersion").to_number<std::uint8_t>();
    record.firmwareMajor = firmware.at(0).to_number<std::uint8_t>();
    record.firmwareMinor = firmware.at(1).to_number<std::uint8_t>();
    record.firmwarePatch = firmware.at(2).to_number<std::uint8_t>();
    record.channelMhz = vector.at("channelMhz").to_number<std::uint16_t>();
    record.radioReady = vector.at("radioReady").as_bool();
    record.receivedFrames = vector.at("receivedFrames").to_number<std::uint32_t>();
    record.queueFull = vector.at("queueFull").to_number<std::uint32_t>();
    record.usbFull = vector.at("usbFull").to_number<std::uint32_t>();
    record.espTimeMicros = vector.at("espTimeMicros").to_number<std::uint64_t>();
    if (const auto* diagnostics = vector.if_contains("diagnostics")) {
        const auto& counters = diagnostics->as_object();
        record.diagnostics = UsbStatusDiagnostics {
            counters.at("framesSeen").to_number<std::uint32_t>(), counters.at("rxErrors").to_number<std::uint32_t>(),
            counters.at("notBroadcast").to_number<std::uint32_t>(), counters.at("badLength").to_number<std::uint32_t>(),
            counters.at("phyReapplied").to_number<std::uint32_t>(),
        };
    }
    if (const auto* minimum = vector.if_contains("minAppVersionCode")) {
        record.minimumAppVersionCode = minimum->to_number<std::uint32_t>();
    }
    if (const auto* mode = vector.if_contains("mode")) {
        const auto& fields = mode->as_object();
        UsbStatusMode parsed;
        parsed.mode = fields.at("mode").to_number<std::uint8_t>() != 0 ? UsbRadioMode::TxTest
                                                                       : UsbRadioMode::Normal;
        parsed.switchable = fields.at("switchable").as_bool();
        parsed.canTransmit = fields.at("canTransmit").as_bool();
        parsed.normalMhz = fields.at("normalMhz").to_number<std::uint16_t>();
        parsed.testMhz = fields.at("testMhz").to_number<std::uint16_t>();
        record.mode = parsed;
    }
    if (const auto* transmit = vector.if_contains("transmit")) {
        const auto& fields = transmit->as_object();
        UsbStatusTransmit parsed;
        parsed.capable = fields.at("capable").as_bool();
        parsed.enabled = fields.at("enabled").as_bool();
        parsed.channelBusyPermille = fields.at("channelBusyPermille").to_number<std::uint16_t>();
        parsed.framesSent = fields.at("framesSent").to_number<std::uint32_t>();
        parsed.sendErrors = fields.at("sendErrors").to_number<std::uint32_t>();
        parsed.rejectedDisabled = fields.at("rejectedDisabled").to_number<std::uint32_t>();
        parsed.rejectedTooSoon = fields.at("rejectedTooSoon").to_number<std::uint32_t>();
        parsed.rejectedDutyCycle = fields.at("rejectedDutyCycle").to_number<std::uint32_t>();
        parsed.rejectedLength = fields.at("rejectedLength").to_number<std::uint32_t>();
        // Die Banddiagnose fehlt in älteren Datensätzen; dort steht 0 für „nicht abgefragt"
        parsed.bandMode = optionalByte(fields, "bandMode");
        parsed.bandProtocol = optionalByte(fields, "bandProtocol");
        parsed.bandErrors = optionalByte(fields, "bandErrors");
        parsed.bandErrorCode = optionalByte(fields, "bandErrorCode");
        record.transmit = parsed;
    }
    if (const auto* sendError = vector.if_contains("sendError")) {
        const auto& fields = sendError->as_object();
        record.sendError = UsbStatusSendError { fields.at("first").to_number<std::uint16_t>(),
                                                fields.at("last").to_number<std::uint16_t>() };
    }
    if (const auto* txDone = vector.if_contains("txDone")) {
        const auto& fields = txDone->as_object();
        record.txDone = UsbStatusTxDone { fields.at("success").to_number<std::uint32_t>(),
                                          fields.at("failed").to_number<std::uint32_t>() };
    }
    return record;
}

std::optional<double> optionalNumber(const boost::json::object& object, std::string_view key)
{
    const auto* value = object.if_contains(key);
    return value ? std::optional<double>(value->to_number<double>()) : std::nullopt;
}

UsbPositionRecord positionFromVector(const boost::json::object& vector)
{
    UsbPositionRecord record;
    record.writerTimeMicros = vector.at("writerTimeMicros").to_number<std::uint64_t>();
    record.latitudeDeg = vector.at("latitudeDeg").to_number<double>();
    record.longitudeDeg = vector.at("longitudeDeg").to_number<double>();
    record.altitudeMeters = optionalNumber(vector, "altitudeMeters");
    record.speedMps = optionalNumber(vector, "speedMps");
    record.headingDeg = optionalNumber(vector, "headingDeg");
    record.accuracyMeters = optionalNumber(vector, "accuracyMeters");
    if (const auto* clock = vector.if_contains("clockTimeMs")) {
        record.clockTimeMs = clock->to_number<std::int64_t>();
    }
    record.yawRateDegPerSec = optionalNumber(vector, "yawRateDegPerSec");
    record.accelerationMps2 = optionalNumber(vector, "accelerationMps2");
    if (const auto* trusted = vector.if_contains("headingTrusted")) {
        record.headingTrusted = trusted->as_bool();
    }
    return record;
}

/**
 * Dekodiert einen Strom und sammelt die Datensätze
 */
struct Collected
{
    std::vector<UsbRecord> records;
    UsbStreamStatistics statistics;
};

Collected decodeStream(const Bytes& stream, std::size_t chunkSize = 0)
{
    Collected result;
    UsbStreamDecoder decoder([&result](const UsbRecord& record) { result.records.push_back(record); });
    if (chunkSize == 0) {
        decoder.feed(stream);
    } else {
        for (std::size_t iFor1 = 0; iFor1 < stream.size(); iFor1 += chunkSize) {
            decoder.feed(std::span(stream).subspan(iFor1, std::min(chunkSize, stream.size() - iFor1)));
        }
    }
    result.statistics = decoder.statistics();
    return result;
}

UsbStatusRecord readyStatus()
{
    UsbStatusRecord status;
    status.channelMhz = 5900;
    status.radioReady = true;
    return status;
}

UsbFrameRecord sampleFrame(std::uint64_t espTime)
{
    UsbFrameRecord record;
    record.espTimeMicros = espTime;
    record.rssiDbm = -80;
    record.frame = Bytes(100, 0x11);
    return record;
}

Bytes concat(std::initializer_list<Bytes> parts)
{
    Bytes result;
    for (const Bytes& part : parts) {
        result.insert(result.end(), part.begin(), part.end());
    }
    return result;
}

} // namespace

TEST(UsbStream, CobsMatchesSharedVectors)
{
    // Erst festhalten: Bis C++23 lebt das temporäre Objekt nicht bis in die Schleife
    const boost::json::object vectors = loadVectors();
    for (const auto& entry : vectors.at("cobs").as_array()) {
        const Bytes data = hexField(entry.as_object(), "data");
        const Bytes encoded = hexField(entry.as_object(), "encoded");
        EXPECT_EQ(cobsEncode(data), encoded);
        EXPECT_EQ(cobsDecode(encoded), std::optional<Bytes>(data));
    }
}

TEST(UsbStream, CobsRejectsBrokenEncoding)
{
    EXPECT_FALSE(cobsDecode(Bytes { 0x00 }).has_value());
    EXPECT_FALSE(cobsDecode(Bytes { 0x05, 0x11, 0x22 }).has_value());
    EXPECT_FALSE(cobsDecode(Bytes { 0x03, 0x11, 0x00 }).has_value());
}

TEST(UsbStream, FramesMatchSharedVectors)
{
    // Erst festhalten: Bis C++23 lebt das temporäre Objekt nicht bis in die Schleife
    const boost::json::object vectors = loadVectors();
    for (const auto& entry : vectors.at("frames").as_array()) {
        const auto& vector = entry.as_object();
        const UsbFrameRecord expected = frameFromVector(vector);
        const Bytes encoded = hexField(vector, "encoded");
        EXPECT_EQ(encodeUsbRecord(expected), encoded);

        const Collected collected = decodeStream(encoded);
        ASSERT_EQ(collected.records.size(), 1u);
        EXPECT_EQ(std::get<UsbFrameRecord>(collected.records.front()), expected);
        // Der Frame selbst ist das, was die MQTT-Brücke aus dem Ethernet-Rahmen macht
        EXPECT_EQ(std::get<Bytes>(dot11ToEthernet(expected.frame)), hexField(vector, "ethernet"));
    }
}

TEST(UsbStream, StatusMatchesSharedVectors)
{
    // Erst festhalten: Bis C++23 lebt das temporäre Objekt nicht bis in die Schleife
    const boost::json::object vectors = loadVectors();
    for (const auto& entry : vectors.at("status").as_array()) {
        const auto& vector = entry.as_object();
        const UsbStatusRecord expected = statusFromVector(vector);
        const Bytes encoded = hexField(vector, "encoded");
        EXPECT_EQ(encodeUsbRecord(expected), encoded);

        const Collected collected = decodeStream(encoded);
        ASSERT_EQ(collected.records.size(), 1u);
        EXPECT_EQ(std::get<UsbStatusRecord>(collected.records.front()), expected);
    }
}

TEST(UsbStream, MinimumAppVersionNeedsTheDiagnosticsBlock)
{
    UsbStatusRecord status;
    status.minimumAppVersionCode = 42;
    // Die Blöcke stehen in fester Reihenfolge: ohne Zähler gibt es für die Angabe keinen Platz
    const Collected withoutCounters = decodeStream(encodeUsbRecord(status));
    ASSERT_EQ(withoutCounters.records.size(), 1u);
    EXPECT_FALSE(std::get<UsbStatusRecord>(withoutCounters.records.front()).minimumAppVersionCode.has_value());

    status.diagnostics = UsbStatusDiagnostics {};
    const Collected complete = decodeStream(encodeUsbRecord(status));
    ASSERT_EQ(complete.records.size(), 1u);
    EXPECT_EQ(std::get<UsbStatusRecord>(complete.records.front()).minimumAppVersionCode, 42u);
}

/**
 * Rahmen von der App zum ESP (Typ 0x81), gegen dieselben Vektoren wie Python und die Firmware
 */
TEST(UsbStream, TransmitFramesMatchSharedVectors)
{
    const boost::json::object vectors = loadVectors();
    for (const auto& entry : vectors.at("txFrames").as_array()) {
        const auto& vector = entry.as_object();
        UsbTxFrameRecord expected;
        expected.frame = hexField(vector, "frame");
        const Bytes encoded = hexField(vector, "encoded");
        EXPECT_EQ(encodeUsbRecord(expected), encoded);

        const Collected collected = decodeStream(encoded);
        ASSERT_EQ(collected.records.size(), 1u);
        EXPECT_EQ(std::get<UsbTxFrameRecord>(collected.records.front()), expected);
    }
}

/**
 * Die Sendeerlaubnis (Typ 0x82) gegen dieselben Vektoren
 */
TEST(UsbStream, TransmitControlMatchesSharedVectors)
{
    const boost::json::object vectors = loadVectors();
    for (const auto& entry : vectors.at("txControls").as_array()) {
        const auto& vector = entry.as_object();
        const UsbTxControlRecord expected { vector.at("enabled").as_bool() };
        const Bytes encoded = hexField(vector, "encoded");
        EXPECT_EQ(encodeUsbRecord(expected), encoded);

        const Collected collected = decodeStream(encoded);
        ASSERT_EQ(collected.records.size(), 1u);
        EXPECT_EQ(std::get<UsbTxControlRecord>(collected.records.front()), expected);
    }
}

/**
 * Die Betriebsart (Typ 0x83) gegen dieselben Vektoren
 */
TEST(UsbStream, RadioModeMatchesSharedVectors)
{
    const boost::json::object vectors = loadVectors();
    for (const auto& entry : vectors.at("modes").as_array()) {
        const auto& vector = entry.as_object();
        const UsbModeRecord expected { vector.at("txTest").as_bool() ? UsbRadioMode::TxTest
                                                                     : UsbRadioMode::Normal };
        const Bytes encoded = hexField(vector, "encoded");
        EXPECT_EQ(encodeUsbRecord(expected), encoded);

        const Collected collected = decodeStream(encoded);
        ASSERT_EQ(collected.records.size(), 1u);
        EXPECT_EQ(std::get<UsbModeRecord>(collected.records.front()), expected);
    }
}

/**
 * Eine Betriebsart ohne Byte sagt nichts – im Zweifel bleibt es beim Normalbetrieb
 */
TEST(UsbStream, RejectsEmptyRadioMode)
{
    const Collected collected = decodeStream(encodeUsbRecord(
        static_cast<std::uint8_t>(UsbRecordType::mode), std::span<const std::uint8_t> {}));
    EXPECT_TRUE(collected.records.empty());
    EXPECT_EQ(collected.statistics.malformed, 1u);
}

/**
 * Eine Sendeerlaubnis ohne Byte sagt nichts – sie darf nicht als Freigabe durchgehen
 */
TEST(UsbStream, RejectsEmptyTransmitControl)
{
    const Collected empty = decodeStream(encodeUsbRecord(static_cast<std::uint8_t>(UsbRecordType::txControl), {}));
    EXPECT_TRUE(empty.records.empty());
    EXPECT_EQ(empty.statistics.malformed, 1u);
}

/**
 * Ein leerer Sendeauftrag ist keiner, und ein zu langer Rahmen passt in keinen 802.11-Rahmen
 */
TEST(UsbStream, RejectsEmptyAndOversizedTransmitFrames)
{
    const Collected empty = decodeStream(encodeUsbRecord(static_cast<std::uint8_t>(UsbRecordType::txFrame), {}));
    EXPECT_TRUE(empty.records.empty());
    EXPECT_EQ(empty.statistics.malformed, 1u);

    const Bytes tooLong(maximumDot11FrameSize + 1, 0x42);
    const Collected oversized =
        decodeStream(encodeUsbRecord(static_cast<std::uint8_t>(UsbRecordType::txFrame), tooLong));
    EXPECT_TRUE(oversized.records.empty());
}

/**
 * Der Sendeteil steht hinter der Verträglichkeitsangabe – ohne sie gibt es keinen Platz dafür
 */
TEST(UsbStream, TransmitBlockNeedsTheBlocksBeforeIt)
{
    UsbStatusRecord status;
    status.transmit = UsbStatusTransmit { true, true, 500, 1, 2, 3, 4, 5, 6 };
    const Collected alone = decodeStream(encodeUsbRecord(status));
    ASSERT_EQ(alone.records.size(), 1u);
    EXPECT_FALSE(std::get<UsbStatusRecord>(alone.records.front()).transmit.has_value());

    status.diagnostics = UsbStatusDiagnostics {};
    status.minimumAppVersionCode = 42;
    const Collected complete = decodeStream(encodeUsbRecord(status));
    ASSERT_EQ(complete.records.size(), 1u);
    const auto& decoded = std::get<UsbStatusRecord>(complete.records.front());
    ASSERT_TRUE(decoded.transmit.has_value());
    EXPECT_TRUE(decoded.transmit->capable);
    EXPECT_EQ(decoded.transmit->channelBusyPermille, 500);
    EXPECT_EQ(decoded.transmit->rejectedLength, 6u);
}

/**
 * Eine Firmware ohne Sendeteil ist kein Fehler, sondern eine reine Empfangsfirmware
 */
TEST(UsbStream, StatusWithoutTransmitBlockStaysValid)
{
    UsbStatusRecord status;
    status.diagnostics = UsbStatusDiagnostics {};
    status.minimumAppVersionCode = 1;
    const Collected collected = decodeStream(encodeUsbRecord(status));
    ASSERT_EQ(collected.records.size(), 1u);
    EXPECT_FALSE(std::get<UsbStatusRecord>(collected.records.front()).transmit.has_value());
    EXPECT_EQ(collected.statistics.malformed, 0u);
}

TEST(UsbStream, PositionsMatchSharedVectors)
{
    // Erst festhalten: Bis C++23 lebt das temporäre Objekt nicht bis in die Schleife
    const boost::json::object vectors = loadVectors();
    for (const auto& entry : vectors.at("positions").as_array()) {
        const auto& vector = entry.as_object();
        const UsbPositionRecord expected = positionFromVector(vector);
        const Bytes encoded = hexField(vector, "encoded");
        EXPECT_EQ(encodeUsbRecord(expected), encoded);

        const Collected collected = decodeStream(encoded);
        ASSERT_EQ(collected.records.size(), 1u);
        const auto& decoded = std::get<UsbPositionRecord>(collected.records.front());
        EXPECT_EQ(decoded.writerTimeMicros, expected.writerTimeMicros);
        EXPECT_NEAR(decoded.latitudeDeg, expected.latitudeDeg, 1e-7);
        EXPECT_NEAR(decoded.longitudeDeg, expected.longitudeDeg, 1e-7);
        EXPECT_EQ(decoded.altitudeMeters.has_value(), expected.altitudeMeters.has_value());
        EXPECT_EQ(decoded.speedMps.has_value(), expected.speedMps.has_value());
        EXPECT_EQ(decoded.headingDeg.has_value(), expected.headingDeg.has_value());
        EXPECT_EQ(decoded.accuracyMeters.has_value(), expected.accuracyMeters.has_value());
        EXPECT_EQ(decoded.clockTimeMs, expected.clockTimeMs);
        EXPECT_EQ(decoded.headingTrusted, expected.headingTrusted);
        EXPECT_EQ(decoded.yawRateDegPerSec.has_value(), expected.yawRateDegPerSec.has_value());
        if (expected.headingDeg) {
            EXPECT_NEAR(*decoded.headingDeg, *expected.headingDeg, 0.005);
        }
        if (expected.yawRateDegPerSec) {
            EXPECT_NEAR(*decoded.yawRateDegPerSec, *expected.yawRateDegPerSec, 0.005);
        }
        EXPECT_EQ(decoded.accelerationMps2.has_value(), expected.accelerationMps2.has_value());
        if (expected.accelerationMps2) {
            EXPECT_NEAR(*decoded.accelerationMps2, *expected.accelerationMps2, 0.005);
        }
    }
}

/**
 * Mitschnitte von vor der Beschleunigung (Fassung 2, 37 Byte) bleiben lesbar: Drehrate ja, Beschleunigung nein
 */
TEST(UsbStream, PositionWithoutAccelerationIsAccepted)
{
    // Erst festhalten: Bis C++23 lebt das temporäre Objekt nicht bis in die Schleife
    const boost::json::object vectors = loadVectors();
    for (const auto& entry : vectors.at("positionsV2").as_array()) {
        const auto& vector = entry.as_object();
        const Collected collected = decodeStream(hexField(vector, "encoded"));
        ASSERT_EQ(collected.records.size(), 1u) << "Fassung 2 muss angenommen werden";
        const auto& decoded = std::get<UsbPositionRecord>(collected.records.front());
        EXPECT_NEAR(*decoded.yawRateDegPerSec, vector.at("yawRateDegPerSec").to_number<double>(), 0.005);
        EXPECT_EQ(decoded.headingTrusted, vector.at("headingTrusted").as_bool());
        EXPECT_FALSE(decoded.accelerationMps2.has_value());
    }
}

/**
 * Außerhalb des Wertebereichs wird begrenzt, nicht übergelaufen – und nie zur "unbekannt"-Marke
 */
TEST(UsbStream, PositionAccelerationIsClamped)
{
    UsbPositionRecord record;
    record.latitudeDeg = 51.0;
    record.longitudeDeg = 7.0;
    record.accelerationMps2 = -1000.0;
    const Collected collected = decodeStream(encodeUsbRecord(record));
    ASSERT_EQ(collected.records.size(), 1u);
    const auto& decoded = std::get<UsbPositionRecord>(collected.records.front());
    ASSERT_TRUE(decoded.accelerationMps2.has_value());
    EXPECT_NEAR(*decoded.accelerationMps2, -327.67, 0.005);
}

/**
 * Mitschnitte von vor der Drehrate (34 Byte Nutzlast) bleiben lesbar – nur ohne die neuen Felder
 */
TEST(UsbStream, LegacyPositionWithoutYawRateIsAccepted)
{
    // Erst festhalten: Bis C++23 lebt das temporäre Objekt nicht bis in die Schleife
    const boost::json::object vectors = loadVectors();
    for (const auto& entry : vectors.at("positionsLegacy").as_array()) {
        const auto& vector = entry.as_object();
        const Bytes encoded = hexField(vector, "encoded");
        const Collected collected = decodeStream(encoded);
        ASSERT_EQ(collected.records.size(), 1u) << "Alte Fassung muss angenommen werden";
        const auto& decoded = std::get<UsbPositionRecord>(collected.records.front());
        EXPECT_NEAR(decoded.latitudeDeg, vector.at("latitudeDeg").to_number<double>(), 1e-7);
        EXPECT_NEAR(*decoded.speedMps, vector.at("speedMps").to_number<double>(), 0.01);
        EXPECT_EQ(decoded.clockTimeMs, vector.at("clockTimeMs").to_number<std::int64_t>());
        // Die neuen Felder fehlen und werden nicht erfunden
        EXPECT_FALSE(decoded.yawRateDegPerSec.has_value());
        EXPECT_FALSE(decoded.headingTrusted);
    }
}

/**
 * Der ESP sendet keine Positionen – ein Mitschnitt darf sie aber tragen, und 0x10 bleibt für ein
 * GNSS am ESP frei: dieser Typ muss weiter als unbekannt gelten.
 */
TEST(UsbStream, ReservedGnssTypeStaysUnknown)
{
    const Bytes payload(usbPositionSize, 0x00);
    const Collected collected = decodeStream(encodeUsbRecord(0x10, payload));
    EXPECT_TRUE(collected.records.empty());
    EXPECT_EQ(collected.statistics.unknownType, 1u);
}

TEST(UsbStream, ShortPositionIsMalformed)
{
    const Bytes payload(usbPositionSize - 1, 0x00);
    const Collected collected = decodeStream(encodeUsbRecord(static_cast<std::uint8_t>(UsbRecordType::position), payload));
    EXPECT_TRUE(collected.records.empty());
    EXPECT_EQ(collected.statistics.malformed, 1u);
}

TEST(UsbStream, ArbitraryChunksGiveSameRecords)
{
    const Bytes stream = concat({ encodeUsbRecord(readyStatus()), encodeUsbRecord(sampleFrame(1)), encodeUsbRecord(sampleFrame(2)) });
    for (const std::size_t chunk : { std::size_t { 1 }, std::size_t { 3 }, std::size_t { 64 } }) {
        const Collected collected = decodeStream(stream, chunk);
        EXPECT_EQ(collected.records.size(), 3u) << "Stückgröße " << chunk;
        EXPECT_EQ(collected.statistics.records, 3u);
    }
}

TEST(UsbStream, SurvivesBootMessagesBeforeFirstSync)
{
    const std::string_view boot = "ESP-ROM:esp32c5-eco2-20250121\r\nrst:0x1 (POWERON),boot:0x18 (SPI_FAST_FLASH_BOOT)\r\n";
    Bytes stream(boot.begin(), boot.end());
    // Die Firmware beginnt mit 0x00: Sie schließt die Bootmeldungen ab
    stream.push_back(0);
    stream = concat({ stream, encodeUsbRecord(readyStatus()), encodeUsbRecord(sampleFrame(1)) });

    const Collected collected = decodeStream(stream);
    EXPECT_EQ(collected.records.size(), 2u);
    EXPECT_EQ(collected.statistics.cobsErrors + collected.statistics.crcErrors, 1u);
}

TEST(UsbStream, CorruptedRecordIsDroppedAndNextOneArrives)
{
    Bytes damaged = encodeUsbRecord(sampleFrame(1));
    damaged[20] ^= 0x01;
    const Collected collected = decodeStream(concat({ damaged, encodeUsbRecord(sampleFrame(2)) }));
    ASSERT_EQ(collected.records.size(), 1u);
    EXPECT_EQ(std::get<UsbFrameRecord>(collected.records.front()).espTimeMicros, 2u);
    EXPECT_EQ(collected.statistics.crcErrors + collected.statistics.cobsErrors, 1u);
}

TEST(UsbStream, TruncatedRecordIsDropped)
{
    Bytes truncated = encodeUsbRecord(sampleFrame(1));
    truncated.resize(truncated.size() / 2);
    truncated.push_back(0);
    const Collected collected = decodeStream(concat({ truncated, encodeUsbRecord(sampleFrame(2)) }));
    EXPECT_EQ(collected.records.size(), 1u);
    EXPECT_EQ(collected.statistics.crcErrors + collected.statistics.cobsErrors, 1u);
}

TEST(UsbStream, OversizedInputIsSkippedUntilNextDelimiter)
{
    Bytes noise(5000, 0x41);
    noise.push_back(0);
    const Collected collected = decodeStream(concat({ noise, encodeUsbRecord(sampleFrame(1)) }));
    EXPECT_EQ(collected.records.size(), 1u);
    EXPECT_EQ(collected.statistics.oversized, 1u);

    // Ein Frame über der Obergrenze wird gar nicht erst zugestellt
    UsbFrameRecord huge = sampleFrame(2);
    huge.frame.assign(maximumDot11FrameSize + 1, 0x22);
    EXPECT_EQ(decodeStream(encodeUsbRecord(huge)).statistics.oversized, 1u);
}

TEST(UsbStream, CountsUnknownAndMalformedRecords)
{
    const Bytes gnss = encodeUsbRecord(0x10, Bytes { 1, 2, 3 });
    const Bytes shortFrame = encodeUsbRecord(static_cast<std::uint8_t>(UsbRecordType::frame), Bytes(5, 1));
    const Bytes shortStatus = encodeUsbRecord(static_cast<std::uint8_t>(UsbRecordType::status), Bytes(10, 1));
    const Collected collected = decodeStream(concat({ gnss, shortFrame, shortStatus, Bytes { 0, 0, 0 } }));
    EXPECT_TRUE(collected.records.empty());
    EXPECT_EQ(collected.statistics.unknownType, 1u);
    EXPECT_EQ(collected.statistics.malformed, 2u);
    EXPECT_EQ(collected.statistics.cobsErrors + collected.statistics.crcErrors, 0u);
}

TEST(UsbStream, LongerStatusOfNewerFirmwareIsAccepted)
{
    const UsbStatusRecord status = readyStatus();
    const Bytes encoded = encodeUsbRecord(status);
    // Nutzlast eines Status plus 3 Byte, die eine spätere Version anhängt
    const Bytes record = *cobsDecode(std::span(encoded).first(encoded.size() - 1));
    Bytes payload(record.begin() + 1, record.end() - 4);
    payload.insert(payload.end(), { 9, 9, 9 });
    const Collected collected = decodeStream(encodeUsbRecord(static_cast<std::uint8_t>(UsbRecordType::status), payload));
    ASSERT_EQ(collected.records.size(), 1u);
    EXPECT_EQ(std::get<UsbStatusRecord>(collected.records.front()), status);
}
