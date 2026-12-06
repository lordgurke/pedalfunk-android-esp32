// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

/*
 * Integrationstest der GATT-Objekte auf einem privaten D-Bus (dbus-run-session).
 * Der Test-Client spielt BlueZ: ruft GetManagedObjects, ReadValue/WriteValue und
 * StartNotify auf und empfängt die Value-Änderungen als Benachrichtigungen.
 */
#include "ble_transport.hpp"
#include "ble_uuids.hpp"
#include "challenge_auth.hpp"
#include "fragmentation.hpp"
#include "message_cbor.hpp"
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/post.hpp>
#include <gtest/gtest.h>
#include <sdbus-c++/sdbus-c++.h>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

using namespace citsbike;
using namespace std::chrono_literals;

namespace
{

const std::vector<std::uint8_t> testPsk(32, 0x5A);
const sdbus::InterfaceName characteristicInterface { "org.bluez.GattCharacteristic1" };
using Options = std::map<std::string, sdbus::Variant>;
using ManagedObjects = std::map<sdbus::ObjectPath, std::map<std::string, std::map<std::string, sdbus::Variant>>>;

/**
 * Hub-Attrappe; wird aus dem Server-Thread aufgerufen
 */
class FakeHub : public ClientHub
{
public:
    ReceiverStatus currentStatus() const override
    {
        ReceiverStatus status;
        status.egoSource = EgoSourceKind::phone;
        status.egoFix = true;
        return status;
    }

    std::vector<SituationEvent> currentEvents() const override
    {
        SituationEvent event;
        event.kind = SituationEventKind::warningStart;
        event.level = ThreatLevel::danger;
        event.stationId = 1001;
        event.sector = 6;
        event.relativeSector = true;
        return { event };
    }

    bool submitEgo(const EgoReport& report, EgoOrigin) override
    {
        std::lock_guard lock(mutex_);
        reports_.push_back(report);
        condition_.notify_all();
        return true;
    }

    void countRejectedEgo() override
    {
        ++rejected_;
    }

    void applyConfig(const ClientConfig&) override {}
    void applyMapOrder(const MapOrder&) override {}

    std::optional<EgoReport> waitForReport()
    {
        std::unique_lock lock(mutex_);
        condition_.wait_for(lock, 3s, [this] { return !reports_.empty(); });
        return reports_.empty() ? std::nullopt : std::optional(reports_.back());
    }

    std::atomic<int> rejected_ { 0 };

private:
    std::mutex mutex_;
    std::condition_variable condition_;
    std::vector<EgoReport> reports_;
};

/**
 * Sammelt Value-Änderungen einer Characteristic und setzt Nachrichten zusammen
 */
class NotificationCollector
{
public:
    void onChanged(const std::map<std::string, sdbus::Variant>& changed)
    {
        const auto value = changed.find("Value");
        if (value == changed.end()) {
            return;
        }
        const auto packet = value->second.get<std::vector<std::uint8_t>>();
        std::lock_guard lock(mutex_);
        if (auto message = reassembler_.feed(packet)) {
            messages_.push_back(std::move(*message));
            condition_.notify_all();
        }
    }

    std::optional<std::vector<std::uint8_t>> waitForMessage()
    {
        std::unique_lock lock(mutex_);
        condition_.wait_for(lock, 3s, [this] { return !messages_.empty(); });
        if (messages_.empty()) {
            return std::nullopt;
        }
        auto message = messages_.front();
        messages_.erase(messages_.begin());
        return message;
    }

private:
    std::mutex mutex_;
    std::condition_variable condition_;
    Reassembler reassembler_;
    std::vector<std::vector<std::uint8_t>> messages_;
};

class GattDbusTest : public testing::Test
{
protected:
    void SetUp() override
    {
        auto serverConnection = sdbus::createSessionBusConnection();
        serverName_ = serverConnection->getUniqueName();
        transport_ = std::make_unique<BleTransport>(ioContext_, std::move(serverConnection), hub_, BleParameters {}, testPsk, false);
        serverThread_ = std::thread([this] { ioContext_.run(); });

        client_ = sdbus::createSessionBusConnection();
        client_->enterEventLoopAsync();
    }

    void TearDown() override
    {
        client_->leaveEventLoop();
        boost::asio::post(ioContext_, [this] { transport_.reset(); });
        work_.reset();
        serverThread_.join();
    }

    std::unique_ptr<sdbus::IProxy> proxy(const std::string& path)
    {
        return sdbus::createProxy(*client_, sdbus::ServiceName { serverName_ }, sdbus::ObjectPath { path });
    }

    std::string characteristicPath(GattCharacteristic characteristic)
    {
        return std::string(BleTransport::applicationPath) + "/service0/char" + std::to_string(static_cast<int>(characteristic));
    }

    Options deviceOptions(const std::string& device = "/org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF")
    {
        return Options {
            { "device", sdbus::Variant(sdbus::ObjectPath { device }) },
            { "mtu", sdbus::Variant(std::uint16_t { 64 }) },
        };
    }

    std::vector<std::uint8_t> readValue(GattCharacteristic characteristic, const Options& options)
    {
        std::vector<std::uint8_t> value;
        proxy(characteristicPath(characteristic))->callMethod("ReadValue").onInterface(characteristicInterface)
            .withArguments(options).storeResultsTo(value);
        return value;
    }

    void writeValue(GattCharacteristic characteristic, const std::vector<std::uint8_t>& value, const Options& options)
    {
        proxy(characteristicPath(characteristic))->callMethod("WriteValue").onInterface(characteristicInterface)
            .withArguments(value, options);
    }

    std::string errorName(const std::function<void()>& call)
    {
        try {
            call();
        } catch (const sdbus::Error& error) {
            return error.getName();
        }
        return "";
    }

    void authenticate(const Options& options)
    {
        const auto challenge = readValue(GattCharacteristic::auth, options);
        ASSERT_EQ(challenge.size(), ChallengeAuthenticator::challengeSize);
        writeValue(GattCharacteristic::auth, ChallengeAuthenticator::computeResponse(testPsk, challenge), options);
    }

    boost::asio::io_context ioContext_;
    std::optional<boost::asio::executor_work_guard<boost::asio::io_context::executor_type>> work_ { ioContext_.get_executor() };
    FakeHub hub_;
    std::string serverName_;
    std::unique_ptr<BleTransport> transport_;
    std::thread serverThread_;
    std::unique_ptr<sdbus::IConnection> client_;
};

} // namespace

TEST_F(GattDbusTest, ExposesServiceAndCharacteristicsViaObjectManager)
{
    ManagedObjects objects;
    proxy(BleTransport::applicationPath)->callMethod("GetManagedObjects")
        .onInterface("org.freedesktop.DBus.ObjectManager").storeResultsTo(objects);

    const std::string servicePath = std::string(BleTransport::applicationPath) + "/service0";
    ASSERT_TRUE(objects.contains(sdbus::ObjectPath { servicePath }));
    const auto& service = objects.at(sdbus::ObjectPath { servicePath }).at("org.bluez.GattService1");
    EXPECT_EQ(service.at("UUID").get<std::string>(), ble::serviceUuid);
    EXPECT_TRUE(service.at("Primary").get<bool>());

    const std::map<GattCharacteristic, std::pair<const char*, std::vector<std::string>>> expected {
        { GattCharacteristic::event, { ble::eventUuid, { "indicate", "encrypt-indicate" } } },
        { GattCharacteristic::situation, { ble::situationUuid, { "notify", "encrypt-notify" } } },
        { GattCharacteristic::status, { ble::statusUuid, { "read", "encrypt-read", "notify", "encrypt-notify" } } },
        { GattCharacteristic::ego, { ble::egoUuid, { "write-without-response", "encrypt-write" } } },
        { GattCharacteristic::auth, { ble::authUuid, { "read", "encrypt-read", "write", "encrypt-write" } } },
    };
    for (const auto& [characteristic, uuidAndFlags] : expected) {
        const sdbus::ObjectPath path { characteristicPath(characteristic) };
        ASSERT_TRUE(objects.contains(path)) << path;
        const auto& properties = objects.at(path).at("org.bluez.GattCharacteristic1");
        EXPECT_EQ(properties.at("UUID").get<std::string>(), uuidAndFlags.first);
        EXPECT_EQ(properties.at("Flags").get<std::vector<std::string>>(), uuidAndFlags.second);
        EXPECT_EQ(properties.at("Service").get<sdbus::ObjectPath>(), servicePath);
    }
}

TEST_F(GattDbusTest, StatusRequiresAuthentication)
{
    EXPECT_EQ(errorName([&] { readValue(GattCharacteristic::status, deviceOptions()); }), "org.bluez.Error.NotAuthorized");
    // Ohne Geräteangabe gar nichts
    EXPECT_EQ(errorName([&] { readValue(GattCharacteristic::auth, Options {}); }), "org.bluez.Error.NotPermitted");
}

TEST_F(GattDbusTest, ChallengeResponseUnlocksStatus)
{
    const Options options = deviceOptions();
    authenticate(options);

    const auto status = readValue(GattCharacteristic::status, options);
    const auto decoded = cbor::decode(status);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(cbor::find(*decoded->map(), 0)->integer(), cborprotocol::status);
    EXPECT_EQ(cbor::find(*decoded->map(), 2)->integer(), static_cast<int>(EgoSourceKind::phone));

    // Anmeldung gilt nur für dieses Gerät
    EXPECT_EQ(errorName([&] { readValue(GattCharacteristic::status, deviceOptions("/org/bluez/hci0/dev_11_22_33_44_55_66")); }),
              "org.bluez.Error.NotAuthorized");
}

TEST_F(GattDbusTest, WrongResponseIsRejected)
{
    const Options options = deviceOptions();
    readValue(GattCharacteristic::auth, options);
    const std::vector<std::uint8_t> wrong(32, 0x00);
    EXPECT_EQ(errorName([&] { writeValue(GattCharacteristic::auth, wrong, options); }), "org.bluez.Error.NotAuthorized");
    EXPECT_EQ(errorName([&] { readValue(GattCharacteristic::status, options); }), "org.bluez.Error.NotAuthorized");
}

TEST_F(GattDbusTest, EgoWritesAreReassembledAfterAuthentication)
{
    const Options options = deviceOptions();

    cbor::Writer writer;
    writer.beginMap(5);
    writer.signedInteger(0); writer.signedInteger(cborprotocol::ego);
    writer.signedInteger(1); writer.signedInteger(525163000);
    writer.signedInteger(2); writer.signedInteger(133777000);
    writer.signedInteger(3); writer.signedInteger(500);
    writer.signedInteger(6); writer.signedInteger(100);

    // Vor der Anmeldung abgelehnt
    Fragmenter fragmenter;
    const auto unauthorized = fragmenter.split(writer.bytes(), 20);
    EXPECT_EQ(errorName([&] { writeValue(GattCharacteristic::ego, unauthorized[0], options); }), "org.bluez.Error.NotAuthorized");

    authenticate(options);
    // Kleine Pakete erzwingen die Fragmentierung
    for (const auto& packet : fragmenter.split(writer.bytes(), 8)) {
        writeValue(GattCharacteristic::ego, packet, options);
    }
    const auto report = hub_.waitForReport();
    ASSERT_TRUE(report.has_value());
    EXPECT_DOUBLE_EQ(report->position.latitudeDeg, 52.5163);
    EXPECT_DOUBLE_EQ(*report->speedMps, 5.0);
    EXPECT_DOUBLE_EQ(report->ageSeconds, 0.1);
}

TEST_F(GattDbusTest, EventsAreNotifiedAfterAuthentication)
{
    NotificationCollector collector;
    auto eventProxy = proxy(characteristicPath(GattCharacteristic::event));
    eventProxy->uponSignal("PropertiesChanged").onInterface("org.freedesktop.DBus.Properties")
        .call([&collector](const std::string&, const std::map<std::string, sdbus::Variant>& changed, const std::vector<std::string>&) {
            collector.onChanged(changed);
        });
    eventProxy->callMethod("StartNotify").onInterface(characteristicInterface);

    // Anmeldung löst Versand des aktuellen Zustands aus
    authenticate(deviceOptions());
    const auto current = collector.waitForMessage();
    ASSERT_TRUE(current.has_value());
    const auto currentMap = cbor::decode(*current);
    ASSERT_TRUE(currentMap.has_value());
    EXPECT_EQ(cbor::find(*currentMap->map(), 0)->integer(), cborprotocol::event);
    EXPECT_EQ(cbor::find(*currentMap->map(), 3)->integer(), 1001);

    // Laufende Events
    SituationEvent event;
    event.kind = SituationEventKind::warningEnd;
    event.stationId = 1001;
    boost::asio::post(ioContext_, [this, event] { transport_->publishEvent(event); });
    const auto published = collector.waitForMessage();
    ASSERT_TRUE(published.has_value());
    EXPECT_EQ(cbor::find(*cbor::decode(*published)->map(), 1)->integer(), static_cast<int>(SituationEventKind::warningEnd));
}
