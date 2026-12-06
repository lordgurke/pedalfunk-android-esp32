// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "ble_peripheral.hpp"
#include "ble_uuids.hpp"
#include <iostream>
#include <map>
#include <optional>
#include <vector>

namespace citsbike
{

namespace
{

const sdbus::ServiceName bluezService { "org.bluez" };
const sdbus::InterfaceName adapterInterface { "org.bluez.Adapter1" };
const sdbus::InterfaceName deviceInterface { "org.bluez.Device1" };
const sdbus::InterfaceName agentInterface { "org.bluez.Agent1" };
const sdbus::InterfaceName advertisementInterface { "org.bluez.LEAdvertisement1" };

using PropertyMap = std::map<std::string, sdbus::Variant>;
using InterfaceMap = std::map<std::string, PropertyMap>;
using ManagedObjects = std::map<sdbus::ObjectPath, InterfaceMap>;

void logResult(const char* action, const std::optional<sdbus::Error>& error)
{
    if (error) {
        std::cerr << "BLE: " << action << " fehlgeschlagen: " << error->getName() << " – " << error->getMessage() << "\n";
    } else {
        std::cout << "BLE: " << action << " ok\n";
    }
}

[[noreturn]] void rejectAgentRequest()
{
    throw sdbus::Error(sdbus::Error::Name { "org.bluez.Error.Rejected" }, "Kopplung nicht erlaubt");
}

bool flagSet(const PropertyMap& properties, const std::string& key)
{
    const auto entry = properties.find(key);
    return entry != properties.end() && entry->second.containsValueOfType<bool>() && entry->second.get<bool>();
}

} // namespace

BlePeripheral::BlePeripheral(boost::asio::io_context& ioContext, sdbus::IConnection& connection,
                             const sdbus::ObjectPath& applicationPath, const BleParameters& parameters,
                             DeviceCallback deviceDisconnected) :
    connection_(connection),
    applicationPath_(applicationPath),
    agentPath_(applicationPath + "/agent"),
    advertisementPath_(applicationPath + "/advertisement0"),
    parameters_(parameters),
    deviceDisconnected_(std::move(deviceDisconnected)),
    pairingTimer_(ioContext)
{
    const sdbus::ObjectPath adapterPath { "/org/bluez/" + parameters_.adapter };
    devicePrefix_ = adapterPath + "/dev_";
    adapter_ = sdbus::createProxy(connection_, bluezService, adapterPath);
    bluezRoot_ = sdbus::createProxy(connection_, bluezService, sdbus::ObjectPath { "/" });
    agentManager_ = sdbus::createProxy(connection_, bluezService, sdbus::ObjectPath { "/org/bluez" });

    // Kopplungs-Agent: ohne Ein-/Ausgabe, entscheidet nur über das Kopplungsfenster
    agent_ = sdbus::createObject(connection_, agentPath_);
    agent_->addVTable(agentInterface,
        sdbus::registerMethod("Release").implementedAs([] {}),
        sdbus::registerMethod("RequestPinCode").withInputParamNames("device").withOutputParamNames("pincode")
            .implementedAs([](const sdbus::ObjectPath&) -> std::string { rejectAgentRequest(); }),
        sdbus::registerMethod("DisplayPinCode").withInputParamNames("device", "pincode")
            .implementedAs([](const sdbus::ObjectPath&, const std::string&) { rejectAgentRequest(); }),
        sdbus::registerMethod("RequestPasskey").withInputParamNames("device").withOutputParamNames("passkey")
            .implementedAs([](const sdbus::ObjectPath&) -> std::uint32_t { rejectAgentRequest(); }),
        sdbus::registerMethod("DisplayPasskey").withInputParamNames("device", "passkey", "entered")
            .implementedAs([](const sdbus::ObjectPath&, std::uint32_t, std::uint16_t) {}),
        sdbus::registerMethod("RequestConfirmation").withInputParamNames("device", "passkey")
            .implementedAs([this](const sdbus::ObjectPath& device, std::uint32_t) {
                if (!acceptPairing(device)) {
                    rejectAgentRequest();
                }
            }),
        sdbus::registerMethod("RequestAuthorization").withInputParamNames("device")
            .implementedAs([this](const sdbus::ObjectPath& device) {
                if (!acceptPairing(device)) {
                    rejectAgentRequest();
                }
            }),
        sdbus::registerMethod("AuthorizeService").withInputParamNames("device", "uuid")
            .implementedAs([](const sdbus::ObjectPath&, const std::string&) {}),
        sdbus::registerMethod("Cancel").implementedAs([] {}));

    advertisement_ = sdbus::createObject(connection_, advertisementPath_);
    advertisement_->addVTable(advertisementInterface,
        sdbus::registerProperty("Type").withGetter([] { return std::string("peripheral"); }),
        sdbus::registerProperty("ServiceUUIDs").withGetter([] { return std::vector<std::string> { ble::serviceUuid }; }),
        sdbus::registerProperty("LocalName").withGetter([this] { return parameters_.localName; }),
        sdbus::registerProperty("Discoverable").withGetter([] { return true; }),
        sdbus::registerMethod("Release").implementedAs([] {}));
}

BlePeripheral::~BlePeripheral()
{
    pairingTimer_.cancel();
}

void BlePeripheral::start()
{
    adapter_->setPropertyAsync("Powered").onInterface(adapterInterface).toValue(true)
        .uponReplyInvoke([](std::optional<sdbus::Error> error) { logResult("Adapter einschalten", error); });
    registerAgent();
    registerApplication();
    registerAdvertisement();
    decidePairingWindow();
    watchDevices();
}

void BlePeripheral::registerAgent()
{
    agentManager_->callMethodAsync("RegisterAgent").onInterface("org.bluez.AgentManager1")
        .withArguments(agentPath_, std::string("NoInputNoOutput"))
        .uponReplyInvoke([this](std::optional<sdbus::Error> error) {
            logResult("Agent registrieren", error);
            if (!error) {
                agentManager_->callMethodAsync("RequestDefaultAgent").onInterface("org.bluez.AgentManager1")
                    .withArguments(agentPath_)
                    .uponReplyInvoke([](std::optional<sdbus::Error> defaultError) { logResult("Standard-Agent", defaultError); });
            }
        });
}

void BlePeripheral::registerApplication()
{
    adapter_->callMethodAsync("RegisterApplication").onInterface("org.bluez.GattManager1")
        .withArguments(applicationPath_, PropertyMap {})
        .uponReplyInvoke([](std::optional<sdbus::Error> error) { logResult("GATT-Anwendung registrieren", error); });
}

void BlePeripheral::registerAdvertisement()
{
    adapter_->callMethodAsync("RegisterAdvertisement").onInterface("org.bluez.LEAdvertisingManager1")
        .withArguments(advertisementPath_, PropertyMap {})
        .uponReplyInvoke([](std::optional<sdbus::Error> error) { logResult("Advertising registrieren", error); });
}

void BlePeripheral::refreshDevices(std::function<void()> done)
{
    bluezRoot_->callMethodAsync("GetManagedObjects").onInterface("org.freedesktop.DBus.ObjectManager")
        .uponReplyInvoke([this, done = std::move(done)](std::optional<sdbus::Error> error, ManagedObjects objects) {
            if (error) {
                logResult("Geräteliste lesen", error);
            } else {
                std::map<std::string, DeviceState> devices;
                for (const auto& [path, interfaces] : objects) {
                    const auto device = interfaces.find(deviceInterface);
                    if (device == interfaces.end() || !std::string(path).starts_with(devicePrefix_)) {
                        continue;
                    }
                    devices[path] = DeviceState {
                        flagSet(device->second, "Bonded") || flagSet(device->second, "Paired"),
                        flagSet(device->second, "Connected"),
                    };
                }
                devices_ = std::move(devices);
            }
            if (done) {
                done();
            }
            notifyState();
        });
}

void BlePeripheral::decidePairingWindow()
{
    refreshDevices([this] {
        const bool open = bondedCount() == 0 || parameters_.forcePairing;
        std::cout << "BLE: " << bondedCount() << " gekoppelte(s) Gerät(e), Kopplungsfenster "
                  << (open ? "offen für " + std::to_string(parameters_.pairingWindow.count()) + " s" : "geschlossen") << "\n";
        if (open) {
            openPairing();
        } else {
            setPairable(false);
        }
    });
}

void BlePeripheral::openPairing()
{
    setPairable(true);
    pairingOpenUntil_ = std::chrono::steady_clock::now() + parameters_.pairingWindow;
    pairingTimer_.expires_after(parameters_.pairingWindow);
    pairingTimer_.async_wait([this](const boost::system::error_code& timerError) {
        if (!timerError) {
            closePairing();
        }
    });
    notifyState();
}

void BlePeripheral::closePairing()
{
    std::cout << "BLE: Kopplungsfenster geschlossen\n";
    pairingOpenUntil_ = {};
    setPairable(false);
    notifyState();
}

void BlePeripheral::forgetDevices()
{
    for (const auto& [path, state] : devices_) {
        if (!state.bonded) {
            continue;
        }
        std::cout << "BLE: Kopplung mit " << path << " wird entfernt\n";
        adapter_->callMethodAsync("RemoveDevice").onInterface(adapterInterface)
            .withArguments(sdbus::ObjectPath { path })
            .uponReplyInvoke([this](std::optional<sdbus::Error> error) {
                if (error) {
                    logResult("Kopplung entfernen", error);
                }
                refreshDevices();
            });
    }
    std::cout << "BLE: Kopplungsfenster offen für " << parameters_.pairingWindow.count() << " s\n";
    openPairing();
}

std::size_t BlePeripheral::bondedCount() const
{
    std::size_t count = 0;
    for (const auto& [path, state] : devices_) {
        count += state.bonded ? 1 : 0;
    }
    return count;
}

std::size_t BlePeripheral::connectedCount() const
{
    std::size_t count = 0;
    for (const auto& [path, state] : devices_) {
        count += state.connected ? 1 : 0;
    }
    return count;
}

unsigned BlePeripheral::pairingSecondsLeft() const
{
    const auto left = std::chrono::ceil<std::chrono::seconds>(pairingOpenUntil_ - std::chrono::steady_clock::now());
    return left.count() > 0 ? static_cast<unsigned>(left.count()) : 0;
}

void BlePeripheral::notifyState()
{
    if (stateListener_) {
        stateListener_();
    }
}

void BlePeripheral::setPairable(bool pairable)
{
    if (pairable) {
        adapter_->setPropertyAsync("PairableTimeout").onInterface(adapterInterface)
            .toValue(static_cast<std::uint32_t>(parameters_.pairingWindow.count()))
            .uponReplyInvoke([](std::optional<sdbus::Error> error) {
                if (error) {
                    logResult("PairableTimeout setzen", error);
                }
            });
    }
    adapter_->setPropertyAsync("Pairable").onInterface(adapterInterface).toValue(pairable)
        .uponReplyInvoke([](std::optional<sdbus::Error> error) {
            if (error) {
                logResult("Pairable setzen", error);
            }
        });
}

bool BlePeripheral::pairingOpen() const
{
    return std::chrono::steady_clock::now() < pairingOpenUntil_;
}

bool BlePeripheral::acceptPairing(const sdbus::ObjectPath& device)
{
    const bool accepted = pairingOpen();
    std::cout << "BLE: Kopplungsanfrage von " << device << (accepted ? " angenommen" : " abgelehnt") << "\n";
    return accepted;
}

void BlePeripheral::watchDevices()
{
    // Verbindung getrennt -> Anmeldung dieses Geräts verfällt
    connection_.addMatch(
        "type='signal',sender='org.bluez',interface='org.freedesktop.DBus.Properties',"
        "member='PropertiesChanged',arg0='org.bluez.Device1'",
        [this](sdbus::Message message) {
            std::string interfaceName;
            PropertyMap changed;
            message >> interfaceName >> changed;
            const auto connected = changed.find("Connected");
            if (connected != changed.end() && connected->second.containsValueOfType<bool>() && !connected->second.get<bool>()) {
                deviceDisconnected_(message.getPath());
            }
            if (connected != changed.end() || changed.contains("Bonded") || changed.contains("Paired")) {
                refreshDevices();
            }
        });
    connection_.addMatch(
        "type='signal',sender='org.bluez',interface='org.freedesktop.DBus.ObjectManager',member='InterfacesRemoved'",
        [this](sdbus::Message message) {
            sdbus::ObjectPath path;
            message >> path;
            deviceDisconnected_(path);
            refreshDevices();
        });
}

} // namespace citsbike
