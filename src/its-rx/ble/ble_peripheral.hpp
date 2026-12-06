// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <boost/asio/io_context.hpp>
#include <boost/asio/steady_timer.hpp>
#include <sdbus-c++/sdbus-c++.h>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <string>

namespace citsbike
{

struct BleParameters
{
    std::string adapter = "hci0";
    std::string localName = "pedalfunk";
    std::chrono::seconds pairingWindow { 120 };
    // Kopplungsfenster auch öffnen, wenn schon ein Gerät gekoppelt ist (neues Smartphone)
    bool forcePairing = false;
};

/**
 * Registriert die GATT-Anwendung, das Advertising und einen Kopplungs-Agenten bei BlueZ.
 *
 * Kopplung ("Just Works", ohne Code-Vergleich) ist nur im Kopplungsfenster möglich:
 * nach dem Start, wenn noch kein Gerät gekoppelt ist (oder forcePairing), und auf
 * Anforderung von der Anzeige am Pi (openPairing). Außerhalb ist der Adapter nicht
 * koppelbar und der Agent lehnt ab.
 */
class BlePeripheral
{
public:
    using DeviceCallback = std::function<void(const std::string& devicePath)>;

    BlePeripheral(boost::asio::io_context& ioContext, sdbus::IConnection& connection,
                  const sdbus::ObjectPath& applicationPath, const BleParameters& parameters,
                  DeviceCallback deviceDisconnected);
    ~BlePeripheral();

    /**
     * Alle Registrierungen asynchron anstoßen (BlueZ ruft währenddessen bei uns zurück)
     */
    void start();

    bool pairingOpen() const;

    // Restzeit des Kopplungsfensters in Sekunden, 0 = geschlossen
    unsigned pairingSecondsLeft() const;
    std::size_t bondedCount() const;
    std::size_t connectedCount() const;

    void openPairing();

    /**
     * Alle gekoppelten Geräte bei BlueZ entfernen (trennt sie auch) und das Kopplungsfenster öffnen
     */
    void forgetDevices();

    void setStateListener(std::function<void()> listener) { stateListener_ = std::move(listener); }

private:
    struct DeviceState
    {
        bool bonded = false;
        bool connected = false;
    };

    void registerAgent();
    void registerApplication();
    void registerAdvertisement();
    void decidePairingWindow();
    void refreshDevices(std::function<void()> done = {});
    void closePairing();
    void notifyState();
    void setPairable(bool pairable);
    void watchDevices();
    bool acceptPairing(const sdbus::ObjectPath& device);

    sdbus::IConnection& connection_;
    sdbus::ObjectPath applicationPath_;
    sdbus::ObjectPath agentPath_;
    sdbus::ObjectPath advertisementPath_;
    BleParameters parameters_;
    DeviceCallback deviceDisconnected_;

    std::unique_ptr<sdbus::IProxy> adapter_;
    std::unique_ptr<sdbus::IProxy> bluezRoot_;
    std::unique_ptr<sdbus::IProxy> agentManager_;
    std::unique_ptr<sdbus::IObject> agent_;
    std::unique_ptr<sdbus::IObject> advertisement_;
    boost::asio::steady_timer pairingTimer_;
    std::chrono::steady_clock::time_point pairingOpenUntil_;
    std::string devicePrefix_;
    std::map<std::string, DeviceState> devices_;
    std::function<void()> stateListener_;
};

} // namespace citsbike
