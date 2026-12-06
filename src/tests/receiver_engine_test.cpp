// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

/*
 * ReceiverEngine von den Bytes des ESP bis zu den CBOR-Nachrichten an die App: ein echter
 * GeoNetworking-Rahmen mit der CAM aus den Fixtures, als 802.11-Frame im USB-Strom.
 */

#include "receiver_engine.hpp"
#include "cam_encoder.hpp"
#include "cam_state.hpp"
#include "dot11_frame.hpp"
#include "message_cbor.hpp"
#include "message_decoder.hpp"
#include "usb_stream.hpp"
#include "fixtures/cam_messages.hpp"
#include "fixtures/gn_frame_factory.hpp"
#include "fixtures/hex.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <ctime>
#include <functional>
#include <mutex>
#include <optional>
#include <vector>

using namespace citsbike;
using citsbike::fixtures::FrameFactory;
using citsbike::fixtures::fromHex;

namespace
{

/**
 * Sammelt die Nachrichten aus dem Thread der Engine
 */
class MessageCollector
{
public:
    void add(const cbor::Bytes& message)
    {
        const std::lock_guard lock(mutex_);
        messages_.push_back(message);
        changed_.notify_all();
    }

    /**
     * Wartet, bis eine Nachricht die Bedingung erfüllt
     */
    bool waitFor(const std::function<bool(const cbor::Map&)>& condition, std::chrono::milliseconds timeout)
    {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, timeout, [&] {
            for (const cbor::Bytes& message : messages_) {
                const auto value = cbor::decode(message, { .maxItems = 4096 });
                if (value && value->map() && condition(*value->map())) {
                    return true;
                }
            }
            return false;
        });
    }

    /**
     * Ruft `visitor` für jede bisher gesammelte Nachricht auf
     */
    void forEach(const std::function<void(const cbor::Map&)>& visitor)
    {
        const std::lock_guard lock(mutex_);
        for (const cbor::Bytes& message : messages_) {
            const auto value = cbor::decode(message, { .maxItems = 4096 });
            if (value && value->map()) {
                visitor(*value->map());
            }
        }
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<cbor::Bytes> messages_;
};

std::int64_t messageType(const cbor::Map& message)
{
    const cbor::Value* type = cbor::find(message, 0);
    return type ? type->integer().value_or(-1) : -1;
}

bool radioUp(const cbor::Map& message)
{
    const cbor::Value* value = cbor::find(message, 5);
    return messageType(message) == cborprotocol::status && value && value->boolean().value_or(false);
}

bool showsStation(const cbor::Map& message, std::int64_t stationId)
{
    const cbor::Value* objects = cbor::find(message, 3);
    if (messageType(message) != cborprotocol::situation || !objects || !objects->array()) {
        return false;
    }
    for (const cbor::Value& object : *objects->array()) {
        const cbor::Value* id = object.map() ? cbor::find(*object.map(), 1) : nullptr;
        if (id && id->integer() == stationId) {
            return true;
        }
    }
    return false;
}

/**
 * @param stationType Wert wie in observations.hpp, im Objekt unter Schlüssel 2
 */
bool showsStationOfType(const cbor::Map& message, std::int64_t stationId, std::int64_t stationType)
{
    const cbor::Value* objects = cbor::find(message, 3);
    if (messageType(message) != cborprotocol::situation || !objects || !objects->array()) {
        return false;
    }
    for (const cbor::Value& object : *objects->array()) {
        if (!object.map()) {
            continue;
        }
        const cbor::Value* id = cbor::find(*object.map(), 1);
        const cbor::Value* type = cbor::find(*object.map(), 2);
        if (id && id->integer() == stationId && type && type->integer() == stationType) {
            return true;
        }
    }
    return false;
}

cbor::Bytes egoMessage(const GeoPosition& position)
{
    cbor::Writer writer;
    writer.beginMap(4);
    writer.signedInteger(0); writer.signedInteger(cborprotocol::ego);
    writer.signedInteger(1); writer.signedInteger(std::llround(position.latitudeDeg * 1e7));
    writer.signedInteger(2); writer.signedInteger(std::llround(position.longitudeDeg * 1e7));
    writer.signedInteger(6); writer.signedInteger(0);
    return writer.release();
}

std::vector<std::uint8_t> readyStatus()
{
    UsbStatusRecord status;
    status.channelMhz = 5900;
    status.radioReady = true;
    return encodeUsbRecord(status);
}

/**
 * Firmware-Angabe der status-Nachricht (Schlüssel 10), wie die App sie liest
 */
std::optional<std::vector<std::int64_t>> espFirmwareValues(const cbor::Map& message)
{
    const cbor::Value* values = cbor::find(message, 10);
    if (messageType(message) != cborprotocol::status || !values || !values->array()) {
        return std::nullopt;
    }
    std::vector<std::int64_t> numbers;
    for (const cbor::Value& value : *values->array()) {
        numbers.push_back(value.integer().value_or(-1));
    }
    return numbers;
}

} // namespace

TEST(ReceiverEngine, FromUsbBytesToSituationForTheApp)
{
    const auto camBytes = fromHex(fixtures::realCarCamHex);
    const CamObservation cam = decodeCam(camBytes.data(), camBytes.size()).value();

    MessageCollector collector;
    ReceiverEngineSettings settings;
    settings.publisher.publishInterval = std::chrono::milliseconds(50);
    ReceiverEngine engine(settings, [&collector](const cbor::Bytes& message) { collector.add(message); });

    // Ohne Status des ESP gilt der Funk als aus
    EXPECT_FALSE(collector.waitFor(radioUp, std::chrono::milliseconds(200)));

    // Position vom Smartphone: 20 m neben dem Pkw
    engine.receiveClientMessage(egoMessage({ cam.position.latitudeDeg + 0.00018, cam.position.longitudeDeg }));

    // Wie vom ESP: erst das Trennzeichen, dann Status und der Frame, in kleinen Stücken über USB
    const double now = static_cast<double>(std::time(nullptr));
    FrameFactory factory(now);
    const std::string ethernet = factory.frame(now, cam.position, camBytes, vanetza::btp::ports::CAM, vanetza::aid::CA);
    UsbFrameRecord frame;
    frame.rssiDbm = -70;
    frame.hasFcs = true;
    frame.frame = ethernetToDot11(std::vector<std::uint8_t>(ethernet.begin(), ethernet.end()), true);

    std::vector<std::uint8_t> stream { 0x00 };
    for (const auto& record : { readyStatus(), encodeUsbRecord(frame) }) {
        stream.insert(stream.end(), record.begin(), record.end());
    }
    for (std::size_t iFor1 = 0; iFor1 < stream.size(); iFor1 += 64) {
        engine.feedUsb(std::span(stream).subspan(iFor1, std::min<std::size_t>(64, stream.size() - iFor1)));
    }

    EXPECT_TRUE(collector.waitFor(radioUp, std::chrono::seconds(2)));
    EXPECT_TRUE(collector.waitFor([&cam](const cbor::Map& message) { return showsStation(message, cam.stationId); },
                                  std::chrono::seconds(2)));

    // Zähler für die Debug-Seite der App
    const auto diagnostics = engine.diagnostics();
    ASSERT_TRUE(diagnostics.has_value());
    EXPECT_TRUE(diagnostics->radioUp);
    EXPECT_EQ(diagnostics->espStatus->channelMhz, 5900);
    EXPECT_EQ(diagnostics->link.stream.records, 2u);
    EXPECT_EQ(diagnostics->receiver.camCount, 1u);
}

TEST(ReceiverEngine, ReportsEspFirmwareToTheApp)
{
    MessageCollector collector;
    ReceiverEngineSettings settings;
    settings.publisher.publishInterval = std::chrono::milliseconds(50);
    ReceiverEngine engine(settings, [&collector](const cbor::Bytes& message) { collector.add(message); });

    // Solange sich kein ESP gemeldet hat, steht im Status keine Firmware
    EXPECT_TRUE(collector.waitFor([](const cbor::Map& message) {
        return messageType(message) == cborprotocol::status && !cbor::find(message, 10);
    }, std::chrono::seconds(2)));

    UsbStatusRecord status;
    status.firmwareMajor = 0;
    status.firmwareMinor = 3;
    status.firmwarePatch = 0;
    status.channelMhz = 5900;
    status.radioReady = true;
    // Wie die echte Firmware ab 0.3: Zähler und dahinter die Mindest-App-Version
    status.diagnostics = UsbStatusDiagnostics {};
    status.minimumAppVersionCode = 42;
    engine.feedUsb(encodeUsbRecord(status));

    EXPECT_TRUE(collector.waitFor([](const cbor::Map& message) {
        const auto values = espFirmwareValues(message);
        return values == std::vector<std::int64_t> { 0, 3, 0, usbProtocolVersion, 42 };
    }, std::chrono::seconds(2)));
}

TEST(ReceiverEngine, ReportsEspFirmwareWithoutMinimumAppVersion)
{
    MessageCollector collector;
    ReceiverEngineSettings settings;
    settings.publisher.publishInterval = std::chrono::milliseconds(50);
    ReceiverEngine engine(settings, [&collector](const cbor::Bytes& message) { collector.add(message); });

    // Firmware vor 0.3: vier Werte, die Mindest-App-Version fehlt
    engine.feedUsb(readyStatus());
    EXPECT_TRUE(collector.waitFor([](const cbor::Map& message) {
        const auto values = espFirmwareValues(message);
        return values == std::vector<std::int64_t> { 0, 0, 0, usbProtocolVersion };
    }, std::chrono::seconds(2)));
}

TEST(ReceiverEngine, StopsCleanlyWithPendingWork)
{
    MessageCollector collector;
    {
        ReceiverEngine engine({}, [&collector](const cbor::Bytes& message) { collector.add(message); });
        const auto status = readyStatus();
        for (int iFor1 = 0; iFor1 < 1000; ++iFor1) {
            engine.feedUsb(status);
        }
    }
    SUCCEED();
}

/**
 * Gegenprobe für den Sendepfad: eine selbst erzeugte CAM eines Rades muss den ganzen Weg bis ins
 * Lagebild gehen und dort als Radfahrer ankommen – über GeoNetworking, BTP, 802.11 und den USB-Strom,
 * genau wie eine fremde Nachricht. Siehe docs/plan-senden.md, Stufe 1.
 */
TEST(ReceiverEngine, OwnCyclistCamArrivesAsCyclist)
{
    CamState state = cyclistCamState();
    state.stationId = 0x5EED;
    state.position = { 52.5163, 13.3777 };
    state.headingDeg = 90.0;
    state.speedMps = 5.0;
    // Was ein Smartphone-GNSS realistisch meldet
    state.positionConfidenceMeters = 4.0;
    state.yawRateDegPerSec = 0.0;

    const double now = static_cast<double>(std::time(nullptr));
    std::string error;
    const std::string uper = encodeCamToUper(state, std::llround(now * 1000.0), error);
    ASSERT_TRUE(error.empty()) << error;
    ASSERT_FALSE(uper.empty());
    const std::vector<std::uint8_t> camBytes(uper.begin(), uper.end());

    MessageCollector collector;
    ReceiverEngineSettings settings;
    settings.publisher.publishInterval = std::chrono::milliseconds(50);
    ReceiverEngine engine(settings, [&collector](const cbor::Bytes& message) { collector.add(message); });

    // Ein zweites Rad 20 m weiter nördlich
    engine.receiveClientMessage(egoMessage({ state.position.latitudeDeg + 0.00018, state.position.longitudeDeg }));

    FrameFactory factory(now);
    const std::string ethernet = factory.frame(now, state.position, camBytes, vanetza::btp::ports::CAM, vanetza::aid::CA);
    UsbFrameRecord frame;
    frame.rssiDbm = -70;
    frame.hasFcs = true;
    frame.frame = ethernetToDot11(std::vector<std::uint8_t>(ethernet.begin(), ethernet.end()), true);

    std::vector<std::uint8_t> stream { 0x00 };
    for (const auto& record : { readyStatus(), encodeUsbRecord(frame) }) {
        stream.insert(stream.end(), record.begin(), record.end());
    }
    for (std::size_t iFor1 = 0; iFor1 < stream.size(); iFor1 += 64) {
        engine.feedUsb(std::span(stream).subspan(iFor1, std::min<std::size_t>(64, stream.size() - iFor1)));
    }

    EXPECT_TRUE(collector.waitFor(radioUp, std::chrono::seconds(2)));
    EXPECT_TRUE(collector.waitFor(
        [&state](const cbor::Map& message) {
            return showsStationOfType(message, state.stationId, static_cast<std::int64_t>(citsbike::StationType::cyclist));
        },
        std::chrono::seconds(2)));

    const auto diagnostics = engine.diagnostics();
    ASSERT_TRUE(diagnostics.has_value());
    EXPECT_EQ(diagnostics->receiver.camCount, 1u);
    EXPECT_EQ(diagnostics->receiver.undecodableCount, 0u);
}

namespace
{

/**
 * Bytes aus einer espWrite-Nachricht (type 5, Schlüssel 1) – das, was die App an den ESP schreibt
 */
std::optional<std::vector<std::uint8_t>> espWriteBytes(const cbor::Map& message)
{
    if (messageType(message) != cborprotocol::espWrite) {
        return std::nullopt;
    }
    const cbor::Value* value = cbor::find(message, 1);
    if (!value || !value->byteString()) {
        return std::nullopt;
    }
    return *value->byteString();
}

/**
 * Sammelt alle espWrite-Datensätze, die bisher aufgelaufen sind
 */
std::vector<UsbRecord> collectedEspRecords(MessageCollector& collector)
{
    std::vector<UsbRecord> records;
    collector.forEach([&records](const cbor::Map& message) {
        if (const auto bytes = espWriteBytes(message)) {
            UsbStreamDecoder decoder([&records](const UsbRecord& record) { records.push_back(record); });
            decoder.feed(*bytes);
        }
    });
    return records;
}

cbor::Bytes configMessage(bool transmit)
{
    cbor::Writer writer;
    writer.beginMap(3);
    writer.signedInteger(0); writer.signedInteger(cborprotocol::config);
    writer.signedInteger(1); writer.signedInteger(static_cast<std::int64_t>(RoadUserRole::cyclist));
    writer.signedInteger(3); writer.signedInteger(transmit ? 1 : 0);
    return writer.release();
}

cbor::Bytes egoMessageWithAccuracy(const GeoPosition& position, double speedMps, double headingDeg)
{
    cbor::Writer writer;
    writer.beginMap(8);
    writer.signedInteger(0); writer.signedInteger(cborprotocol::ego);
    writer.signedInteger(1); writer.signedInteger(std::llround(position.latitudeDeg * 1e7));
    writer.signedInteger(2); writer.signedInteger(std::llround(position.longitudeDeg * 1e7));
    writer.signedInteger(3); writer.signedInteger(std::llround(speedMps * 100.0));
    writer.signedInteger(4); writer.signedInteger(std::llround(headingDeg * 10.0));
    writer.signedInteger(5); writer.signedInteger(40);   // 4,0 m Genauigkeit
    writer.signedInteger(6); writer.signedInteger(0);    // Alter
    writer.signedInteger(8); writer.boolean(true);       // Kurs verlässlich
    return writer.release();
}

ReceiverEngineSettings transmittingSettings()
{
    ReceiverEngineSettings settings;
    settings.publisher.publishInterval = std::chrono::milliseconds(50);
    settings.transmitAvailable = true;
    return settings;
}

} // namespace

/**
 * Ohne ausdrückliche Einstellung entsteht kein einziger Rahmen – auch wenn Positionen kommen
 * und die Engine zum Senden eingerichtet ist.
 */
TEST(ReceiverEngine, SendsNothingUntilTheClientAsksForIt)
{
    MessageCollector collector;
    ReceiverEngine engine(transmittingSettings(), [&collector](const cbor::Bytes& message) { collector.add(message); });

    for (int iFor1 = 0; iFor1 < 20; ++iFor1) {
        engine.receiveClientMessage(egoMessageWithAccuracy({ 52.5163 + iFor1 * 0.0002, 13.3777 }, 5.0, 90.0));
    }
    EXPECT_FALSE(collector.waitFor([](const cbor::Map& message) {
        return espWriteBytes(message).has_value();
    }, std::chrono::milliseconds(300)));

    const auto diagnostics = engine.diagnostics();
    ASSERT_TRUE(diagnostics.has_value());
    EXPECT_FALSE(diagnostics->transmitRequested);
    ASSERT_TRUE(diagnostics->camSender.has_value());
    EXPECT_EQ(diagnostics->camSender->sent, 0u);
}

/**
 * Vor der Sendeerlaubnis muss die Betriebsart beim ESP sein: Im Normalbetrieb liegt der Funk auf
 * dem ITS-Kanal, und dort lehnt die Firmware jeden Rahmen ab (docs/senden.md).
 *
 * Der Wechsel hing zeitweise am aufgebauten Sendeweg, obwohl er auch ohne Senden gedacht ist –
 * eine reine Empfangsfirmware wechselt nur die Frequenz.
 */
TEST(ReceiverEngine, SwitchesTheRadioModeBeforeAllowingTransmission)
{
    MessageCollector collector;
    ReceiverEngine engine(transmittingSettings(), [&collector](const cbor::Bytes& message) { collector.add(message); });

    engine.receiveClientMessage(configMessage(true));

    std::vector<UsbRecord> ordered;
    ASSERT_TRUE(collector.waitFor([&ordered](const cbor::Map& message) {
        const auto bytes = espWriteBytes(message);
        if (!bytes) {
            return false;
        }
        UsbStreamDecoder decoder([&ordered](const UsbRecord& record) { ordered.push_back(record); });
        decoder.feed(*bytes);
        // Beide müssen da sein, und die Betriebsart zuerst
        const auto mode = std::find_if(ordered.begin(), ordered.end(), [](const UsbRecord& record) {
            return std::holds_alternative<UsbModeRecord>(record);
        });
        const auto control = std::find_if(ordered.begin(), ordered.end(), [](const UsbRecord& record) {
            return std::holds_alternative<UsbTxControlRecord>(record);
        });
        return mode != ordered.end() && control != ordered.end() && mode < control;
    }, std::chrono::seconds(2)));

    const auto mode = std::find_if(ordered.begin(), ordered.end(), [](const UsbRecord& record) {
        return std::holds_alternative<UsbModeRecord>(record);
    });
    EXPECT_EQ(std::get<UsbModeRecord>(*mode).mode, UsbRadioMode::TxTest);
}

/**
 * Und zurück: erst sperren, dann auf den ITS-Kanal. So liegt der Funk nie mit offener
 * Sendeerlaubnis dort.
 */
TEST(ReceiverEngine, LocksTransmissionBeforeReturningToTheItsChannel)
{
    MessageCollector collector;
    ReceiverEngine engine(transmittingSettings(), [&collector](const cbor::Bytes& message) { collector.add(message); });

    engine.receiveClientMessage(configMessage(true));
    engine.receiveClientMessage(configMessage(false));

    std::vector<UsbRecord> ordered;
    ASSERT_TRUE(collector.waitFor([&ordered](const cbor::Map& message) {
        const auto bytes = espWriteBytes(message);
        if (!bytes) {
            return false;
        }
        UsbStreamDecoder decoder([&ordered](const UsbRecord& record) { ordered.push_back(record); });
        decoder.feed(*bytes);
        // Das Sperren steht vor der Rückkehr in den Normalbetrieb
        for (std::size_t iFor1 = 0; iFor1 + 1 < ordered.size(); ++iFor1) {
            const auto* control = std::get_if<UsbTxControlRecord>(&ordered[iFor1]);
            const auto* back = std::get_if<UsbModeRecord>(&ordered[iFor1 + 1]);
            if (control != nullptr && !control->enabled && back != nullptr
                && back->mode == UsbRadioMode::Normal) {
                return true;
            }
        }
        return false;
    }, std::chrono::seconds(2)));
}

/**
 * Mit Einstellung entstehen Rahmen – und zwar als fertige USB-Datensätze, die die App nur
 * durchschieben muss. Die Sendeerlaubnis geht als eigener Datensatz voraus.
 */
TEST(ReceiverEngine, TransmitsCamsAfterTheClientEnablesIt)
{
    MessageCollector collector;
    ReceiverEngine engine(transmittingSettings(), [&collector](const cbor::Bytes& message) { collector.add(message); });

    engine.receiveClientMessage(configMessage(true));
    // Die Erlaubnis muss vor dem ersten Rahmen beim ESP sein
    ASSERT_TRUE(collector.waitFor([](const cbor::Map& message) {
        const auto bytes = espWriteBytes(message);
        if (!bytes) {
            return false;
        }
        bool found = false;
        UsbStreamDecoder decoder([&found](const UsbRecord& record) {
            if (const auto* control = std::get_if<UsbTxControlRecord>(&record)) {
                found = control->enabled;
            }
        });
        decoder.feed(*bytes);
        return found;
    }, std::chrono::seconds(2)));

    for (int iFor1 = 0; iFor1 < 10; ++iFor1) {
        engine.receiveClientMessage(egoMessageWithAccuracy({ 52.5163 + iFor1 * 0.0002, 13.3777 }, 5.0, 90.0));
    }

    ASSERT_TRUE(collector.waitFor([](const cbor::Map& message) {
        const auto bytes = espWriteBytes(message);
        if (!bytes) {
            return false;
        }
        bool found = false;
        UsbStreamDecoder decoder([&found](const UsbRecord& record) {
            found = found || std::holds_alternative<UsbTxFrameRecord>(record);
        });
        decoder.feed(*bytes);
        return found;
    }, std::chrono::seconds(2)));

    // Die Rahmen müssen aussehen wie ITS-G5 und unsere CAM tragen
    const auto records = collectedEspRecords(collector);
    std::size_t frames = 0;
    for (const UsbRecord& record : records) {
        if (const auto* frame = std::get_if<UsbTxFrameRecord>(&record)) {
            ++frames;
            const auto conversion = dot11ToEthernet(frame->frame);
            ASSERT_TRUE(std::holds_alternative<std::vector<std::uint8_t>>(conversion))
                << "Verwerfungsgrund: " << dot11RejectionKey(std::get<Dot11Rejection>(conversion));
        }
    }
    EXPECT_GT(frames, 0u);

    const auto diagnostics = engine.diagnostics();
    ASSERT_TRUE(diagnostics.has_value());
    EXPECT_TRUE(diagnostics->transmitRequested);
    ASSERT_TRUE(diagnostics->transmitter.has_value());
    EXPECT_EQ(diagnostics->transmitter->framesOut, frames);
    EXPECT_EQ(diagnostics->transmitter->rejected, 0u);
}

/**
 * Abschalten muss beim ESP ankommen, nicht nur in der Engine
 */
TEST(ReceiverEngine, DisablingTransmitReachesTheEsp)
{
    MessageCollector collector;
    ReceiverEngine engine(transmittingSettings(), [&collector](const cbor::Bytes& message) { collector.add(message); });

    engine.receiveClientMessage(configMessage(true));
    engine.receiveClientMessage(configMessage(false));

    ASSERT_TRUE(collector.waitFor([](const cbor::Map& message) {
        const auto bytes = espWriteBytes(message);
        if (!bytes) {
            return false;
        }
        bool disabled = false;
        UsbStreamDecoder decoder([&disabled](const UsbRecord& record) {
            if (const auto* control = std::get_if<UsbTxControlRecord>(&record)) {
                disabled = disabled || !control->enabled;
            }
        });
        decoder.feed(*bytes);
        return disabled;
    }, std::chrono::seconds(2)));

    const auto diagnostics = engine.diagnostics();
    ASSERT_TRUE(diagnostics.has_value());
    EXPECT_FALSE(diagnostics->transmitRequested);
}

/**
 * Ohne transmitAvailable gibt es weder Sender noch das Feature-Bit im Status –
 * die App darf das Senden dann nicht anbieten.
 */
TEST(ReceiverEngine, WithoutTransmitSupportNothingIsOffered)
{
    MessageCollector collector;
    ReceiverEngineSettings settings;
    settings.publisher.publishInterval = std::chrono::milliseconds(50);
    ReceiverEngine engine(settings, [&collector](const cbor::Bytes& message) { collector.add(message); });

    engine.receiveClientMessage(configMessage(true));
    engine.receiveClientMessage(egoMessageWithAccuracy({ 52.5163, 13.3777 }, 5.0, 90.0));

    EXPECT_FALSE(collector.waitFor([](const cbor::Map& message) {
        return espWriteBytes(message).has_value();
    }, std::chrono::milliseconds(300)));

    EXPECT_TRUE(collector.waitFor([](const cbor::Map& message) {
        const cbor::Value* features = cbor::find(message, 6);
        return messageType(message) == cborprotocol::status && features
            && (*features->integer() & cborprotocol::featureTransmit) == 0;
    }, std::chrono::seconds(2)));

    const auto diagnostics = engine.diagnostics();
    ASSERT_TRUE(diagnostics.has_value());
    EXPECT_FALSE(diagnostics->camSender.has_value());
    EXPECT_FALSE(diagnostics->transmitter.has_value());
}
