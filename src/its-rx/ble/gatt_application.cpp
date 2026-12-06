// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "gatt_application.hpp"
#include "ble_uuids.hpp"
#include <algorithm>

namespace citsbike
{

namespace
{

const sdbus::InterfaceName serviceInterface { "org.bluez.GattService1" };
const sdbus::InterfaceName characteristicInterface { "org.bluez.GattCharacteristic1" };

[[noreturn]] void throwBluezError(const char* name, const char* message)
{
    throw sdbus::Error(sdbus::Error::Name { std::string("org.bluez.Error.") + name }, message);
}

template<typename T>
std::optional<T> option(const std::map<std::string, sdbus::Variant>& options, const std::string& key)
{
    const auto entry = options.find(key);
    if (entry == options.end() || !entry->second.containsValueOfType<T>()) {
        return std::nullopt;
    }
    return entry->second.get<T>();
}

std::size_t index(GattCharacteristic characteristic)
{
    return static_cast<std::size_t>(characteristic);
}

} // namespace

GattApplication::GattApplication(sdbus::IConnection& connection, const std::string& rootPath, GattHandlers handlers) :
    connection_(connection),
    rootPath_(rootPath),
    servicePath_(rootPath + "/service0"),
    handlers_(std::move(handlers))
{
    root_ = sdbus::createObject(connection_, rootPath_);
    root_->addObjectManager();

    service_ = sdbus::createObject(connection_, servicePath_);
    service_->addVTable(serviceInterface,
        sdbus::registerProperty("UUID").withGetter([] { return std::string(ble::serviceUuid); }),
        sdbus::registerProperty("Primary").withGetter([] { return true; }));

    // "encrypt-*" erzwingt eine gekoppelte, verschlüsselte Verbindung
    addCharacteristic(GattCharacteristic::event, ble::eventUuid, { "indicate", "encrypt-indicate" });
    addCharacteristic(GattCharacteristic::situation, ble::situationUuid, { "notify", "encrypt-notify" });
    addCharacteristic(GattCharacteristic::status, ble::statusUuid, { "read", "encrypt-read", "notify", "encrypt-notify" });
    addCharacteristic(GattCharacteristic::ego, ble::egoUuid, { "write-without-response", "encrypt-write" });
    addCharacteristic(GattCharacteristic::auth, ble::authUuid, { "read", "encrypt-read", "write", "encrypt-write" });
}

GattApplication::~GattApplication() = default;

void GattApplication::addCharacteristic(GattCharacteristic characteristic, const char* uuid, std::vector<std::string> flags)
{
    CharacteristicState& state = characteristics_[index(characteristic)];
    const std::string path = servicePath_ + "/char" + std::to_string(index(characteristic));
    state.object = sdbus::createObject(connection_, sdbus::ObjectPath { path });

    const bool notifiable = std::ranges::any_of(flags, [](const std::string& flag) {
        return flag == "notify" || flag == "indicate";
    });

    state.object->addVTable(characteristicInterface,
        sdbus::registerProperty("UUID").withGetter([uuid] { return std::string(uuid); }),
        sdbus::registerProperty("Service").withGetter([this] { return servicePath_; }),
        sdbus::registerProperty("Flags").withGetter([flags] { return flags; }),
        sdbus::registerProperty("Value").withGetter([this, characteristic] { return characteristics_[index(characteristic)].value; }),
        sdbus::registerMethod("ReadValue").withInputParamNames("options").withOutputParamNames("value")
            .implementedAs([this, characteristic](const std::map<std::string, sdbus::Variant>& options) {
                return readValue(characteristic, options);
            }),
        sdbus::registerMethod("WriteValue").withInputParamNames("value", "options")
            .implementedAs([this, characteristic](const std::vector<std::uint8_t>& value, const std::map<std::string, sdbus::Variant>& options) {
                writeValue(characteristic, value, options);
            }));

    if (notifiable) {
        state.object->addVTable(characteristicInterface,
            sdbus::registerProperty("Notifying").withGetter([this, characteristic] { return characteristics_[index(characteristic)].notifying; }),
            sdbus::registerMethod("StartNotify").implementedAs([this, characteristic] {
                characteristics_[index(characteristic)].notifying = true;
                if (handlers_.notifyChanged) {
                    handlers_.notifyChanged(characteristic, true);
                }
            }),
            sdbus::registerMethod("StopNotify").implementedAs([this, characteristic] {
                characteristics_[index(characteristic)].notifying = false;
                if (handlers_.notifyChanged) {
                    handlers_.notifyChanged(characteristic, false);
                }
            }),
            // Quittung einer Indication – nichts zu tun
            sdbus::registerMethod("Confirm").implementedAs([] {}));
    }
}

std::string GattApplication::deviceFrom(const std::map<std::string, sdbus::Variant>& options)
{
    const auto device = option<sdbus::ObjectPath>(options, "device");
    if (!device) {
        throwBluezError("NotPermitted", "Gerät unbekannt");
    }
    if (const auto mtu = option<std::uint16_t>(options, "mtu"); mtu && handlers_.mtuSeen) {
        handlers_.mtuSeen(*device, *mtu);
    }
    return *device;
}

std::vector<std::uint8_t> GattApplication::readValue(GattCharacteristic characteristic, const std::map<std::string, sdbus::Variant>& options)
{
    const std::string device = deviceFrom(options);
    const std::size_t offset = option<std::uint16_t>(options, "offset").value_or(0);

    std::vector<std::uint8_t> value;
    switch (characteristic) {
        case GattCharacteristic::auth:
            // Challenge passt in jedes ATT-Paket; Folge-Reads (offset > 0) gibt es nicht
            if (offset > 0) {
                return {};
            }
            value = handlers_.readChallenge(device);
            if (value.empty()) {
                throwBluezError("NotAuthorized", "vorübergehend gesperrt");
            }
            return value;
        case GattCharacteristic::status:
            if (!handlers_.isAuthenticated(device)) {
                throwBluezError("NotAuthorized", "nicht angemeldet");
            }
            value = handlers_.readStatus();
            break;
        default:
            throwBluezError("NotPermitted", "nicht lesbar");
    }

    if (offset > value.size()) {
        throwBluezError("InvalidOffset", "Offset hinter Wertende");
    }
    return std::vector<std::uint8_t>(value.begin() + static_cast<std::ptrdiff_t>(offset), value.end());
}

void GattApplication::writeValue(GattCharacteristic characteristic, const std::vector<std::uint8_t>& value,
                                 const std::map<std::string, sdbus::Variant>& options)
{
    const std::string device = deviceFrom(options);
    switch (characteristic) {
        case GattCharacteristic::auth:
            if (!handlers_.writeAuthResponse(device, value)) {
                throwBluezError("NotAuthorized", "Anmeldung fehlgeschlagen");
            }
            return;
        case GattCharacteristic::ego:
            if (!handlers_.isAuthenticated(device)) {
                throwBluezError("NotAuthorized", "nicht angemeldet");
            }
            handlers_.writeEgo(device, value);
            return;
        default:
            throwBluezError("NotPermitted", "nicht schreibbar");
    }
}

bool GattApplication::isNotifying(GattCharacteristic characteristic) const
{
    return characteristics_[index(characteristic)].notifying;
}

void GattApplication::notify(GattCharacteristic characteristic, std::vector<std::uint8_t> value)
{
    CharacteristicState& state = characteristics_[index(characteristic)];
    state.value = std::move(value);
    state.object->emitPropertiesChangedSignal(characteristicInterface, { sdbus::PropertyName { "Value" } });
}

} // namespace citsbike
