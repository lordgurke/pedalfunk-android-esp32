// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "ble_peripheral.hpp"
#include "cbor_client_session.hpp"
#include "challenge_auth.hpp"
#include "dbus_asio_loop.hpp"
#include "fragmentation.hpp"
#include "gatt_application.hpp"
#include "situation_sink.hpp"
#include <boost/asio/io_context.hpp>
#include <sdbus-c++/sdbus-c++.h>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace citsbike
{

/**
 * BLE-Transport: GATT-Dienst mit CBOR-Nachrichten (CborClientSession), Paketaufteilung und
 * Challenge-Response-Anmeldung. Läuft vollständig im asio-Thread.
 */
class BleTransport : public SituationSink, public PairingControl
{
public:
    /**
     * @param connection D-Bus-Verbindung (System-Bus; im Test ein privater Bus)
     * @param registerWithBluez false im Test: nur GATT-Objekte, keine BlueZ-Registrierung
     */
    BleTransport(boost::asio::io_context& ioContext, std::unique_ptr<sdbus::IConnection> connection,
                 ClientHub& hub, const BleParameters& parameters, std::vector<std::uint8_t> psk,
                 bool registerWithBluez = true, bool verbose = false);
    ~BleTransport() override;

    void publishEvent(const SituationEvent& event) override;
    void publishStatus(const ReceiverStatus& status) override;
    void publishSituation(const SituationSnapshot& snapshot, const ReceiverStatistics& statistics) override;

    PairingState pairingState() const override;
    void openPairing() override;
    void forgetDevices() override;
    void setPairingListener(std::function<void()> listener) override;

    static constexpr const char* applicationPath = "/org/citsbike/itsrx";

private:
    GattHandlers createHandlers();
    std::vector<std::uint8_t> issueChallenge(const std::string& device);
    bool verifyResponse(const std::string& device, std::span<const std::uint8_t> response);
    void receiveEgoPacket(const std::string& device, std::span<const std::uint8_t> packet);
    void deviceGone(const std::string& device);
    void sendFragmented(GattCharacteristic characteristic, Fragmenter& fragmenter, const std::vector<std::uint8_t>& message);
    void sendCurrentState();
    std::size_t packetSize() const;
    void flush();

    std::unique_ptr<sdbus::IConnection> connection_;
    CborClientSession session_;
    bool verbose_;
    ChallengeAuthenticator authenticator_;
    std::unique_ptr<GattApplication> application_;
    std::unique_ptr<BlePeripheral> peripheral_;
    std::unique_ptr<DbusAsioLoop> loop_;

    Fragmenter eventFragmenter_;
    Fragmenter situationFragmenter_;
    Fragmenter statusFragmenter_;
    std::map<std::string, Reassembler> egoReassemblers_;
    std::map<std::string, std::uint16_t> mtus_;
};

} // namespace citsbike
