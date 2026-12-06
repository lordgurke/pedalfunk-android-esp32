// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <sdbus-c++/sdbus-c++.h>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace citsbike
{

enum class GattCharacteristic : int
{
    event = 0,
    situation,
    status,
    ego,
    auth,
};

/**
 * Anbindung der GATT-Objekte an die Anwendungslogik.
 * Kennung eines Clients ist der D-Bus-Pfad des BlueZ-Geräts (Option "device").
 */
struct GattHandlers
{
    // Neue Challenge; leerer Vektor = abgelehnt (gesperrt)
    std::function<std::vector<std::uint8_t>(const std::string& device)> readChallenge;
    std::function<bool(const std::string& device, std::span<const std::uint8_t> response)> writeAuthResponse;
    std::function<bool(const std::string& device)> isAuthenticated;
    std::function<std::vector<std::uint8_t>()> readStatus;
    std::function<void(const std::string& device, std::span<const std::uint8_t> packet)> writeEgo;
    std::function<void(GattCharacteristic characteristic, bool enabled)> notifyChanged;
    std::function<void(const std::string& device, std::uint16_t mtu)> mtuSeen;
};

/**
 * GATT-Anwendung nach BlueZ-D-Bus-API (org.bluez.GattService1/GattCharacteristic1)
 * mit ObjectManager an der Wurzel. Registrierung bei BlueZ macht BlePeripheral.
 */
class GattApplication
{
public:
    GattApplication(sdbus::IConnection& connection, const std::string& rootPath, GattHandlers handlers);
    ~GattApplication();

    const sdbus::ObjectPath& rootPath() const { return rootPath_; }
    bool isNotifying(GattCharacteristic characteristic) const;

    /**
     * Neuen Wert setzen und per PropertiesChanged melden (BlueZ macht daraus Notification/Indication)
     */
    void notify(GattCharacteristic characteristic, std::vector<std::uint8_t> value);

private:
    struct CharacteristicState
    {
        std::unique_ptr<sdbus::IObject> object;
        std::vector<std::uint8_t> value;
        bool notifying = false;
    };

    void addCharacteristic(GattCharacteristic characteristic, const char* uuid, std::vector<std::string> flags);
    std::vector<std::uint8_t> readValue(GattCharacteristic characteristic, const std::map<std::string, sdbus::Variant>& options);
    void writeValue(GattCharacteristic characteristic, const std::vector<std::uint8_t>& value,
                    const std::map<std::string, sdbus::Variant>& options);
    std::string deviceFrom(const std::map<std::string, sdbus::Variant>& options);

    sdbus::IConnection& connection_;
    sdbus::ObjectPath rootPath_;
    sdbus::ObjectPath servicePath_;
    GattHandlers handlers_;
    std::unique_ptr<sdbus::IObject> root_;
    std::unique_ptr<sdbus::IObject> service_;
    std::array<CharacteristicState, 5> characteristics_;
};

} // namespace citsbike
