// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "ble_transport.hpp"
#include "message_cbor.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>

namespace citsbike
{

namespace
{

// ATT-Default-MTU (23) minus 3 Byte ATT-Header, solange nichts Besseres ausgehandelt ist
constexpr std::uint16_t defaultAttMtu = 23;
constexpr std::size_t attHeaderSize = 3;
// Ego-Nachrichten sind klein; alles darüber wird verworfen
// Positionsmeldung und Einstellungen sind winzig; die Karten-Bestellung nennt bis zu 64 Regionen
constexpr std::size_t maximumClientMessageSize = 8192;

} // namespace

BleTransport::BleTransport(boost::asio::io_context& ioContext, std::unique_ptr<sdbus::IConnection> connection,
                           ClientHub& hub, const BleParameters& parameters, std::vector<std::uint8_t> psk,
                           bool registerWithBluez, bool verbose) :
    connection_(std::move(connection)),
    session_(hub),
    verbose_(verbose),
    authenticator_(std::move(psk))
{
    application_ = std::make_unique<GattApplication>(*connection_, applicationPath, createHandlers());

    if (registerWithBluez) {
        peripheral_ = std::make_unique<BlePeripheral>(ioContext, *connection_, application_->rootPath(), parameters,
                                                      [this](const std::string& device) { deviceGone(device); });
        peripheral_->start();
    }
    loop_ = std::make_unique<DbusAsioLoop>(ioContext, *connection_);
}

BleTransport::~BleTransport()
{
    // Loop zuerst, damit keine Callbacks mehr auf halb abgebaute Objekte treffen
    loop_.reset();
    peripheral_.reset();
    application_.reset();
}

PairingState BleTransport::pairingState() const
{
    if (!peripheral_) {
        return {};
    }
    return PairingState { peripheral_->bondedCount(), peripheral_->connectedCount(), peripheral_->pairingSecondsLeft() };
}

void BleTransport::openPairing()
{
    if (peripheral_) {
        std::cout << "BLE: Kopplungsfenster von der Anzeige geöffnet\n";
        peripheral_->openPairing();
    }
}

void BleTransport::forgetDevices()
{
    if (peripheral_) {
        peripheral_->forgetDevices();
    }
}

void BleTransport::setPairingListener(std::function<void()> listener)
{
    if (peripheral_) {
        peripheral_->setStateListener(std::move(listener));
    }
}

GattHandlers BleTransport::createHandlers()
{
    GattHandlers handlers;
    handlers.readChallenge = [this](const std::string& device) { return issueChallenge(device); };
    handlers.writeAuthResponse = [this](const std::string& device, std::span<const std::uint8_t> response) {
        return verifyResponse(device, response);
    };
    handlers.isAuthenticated = [this](const std::string& device) { return authenticator_.isAuthenticated(device); };
    handlers.readStatus = [this] { return session_.statusMessage(); };
    handlers.writeEgo = [this](const std::string& device, std::span<const std::uint8_t> packet) { receiveEgoPacket(device, packet); };
    handlers.notifyChanged = [this](GattCharacteristic characteristic, bool enabled) {
        if (verbose_) {
            std::cout << "BLE: Benachrichtigung " << static_cast<int>(characteristic) << (enabled ? " an" : " aus") << "\n";
        }
        if (enabled && characteristic == GattCharacteristic::event && authenticator_.anyAuthenticated()) {
            sendCurrentState();
        }
    };
    handlers.mtuSeen = [this](const std::string& device, std::uint16_t mtu) { mtus_[device] = mtu; };
    return handlers;
}

std::vector<std::uint8_t> BleTransport::issueChallenge(const std::string& device)
{
    auto challenge = authenticator_.issueChallenge(device, ChallengeAuthenticator::Clock::now());
    return challenge ? std::move(*challenge) : std::vector<std::uint8_t> {};
}

bool BleTransport::verifyResponse(const std::string& device, std::span<const std::uint8_t> response)
{
    const bool accepted = authenticator_.verifyResponse(device, response, ChallengeAuthenticator::Clock::now());
    std::cout << "BLE: Anmeldung von " << device << (accepted ? " erfolgreich" : " abgelehnt") << "\n";
    if (accepted && application_->isNotifying(GattCharacteristic::event)) {
        sendCurrentState();
    }
    return accepted;
}

void BleTransport::receiveEgoPacket(const std::string& device, std::span<const std::uint8_t> packet)
{
    auto [entry, inserted] = egoReassemblers_.try_emplace(device, maximumClientMessageSize);
    if (const auto message = entry->second.feed(packet)) {
        session_.receive(*message);
    }
}

void BleTransport::deviceGone(const std::string& device)
{
    if (authenticator_.isAuthenticated(device)) {
        std::cout << "BLE: " << device << " getrennt, Anmeldung verfällt\n";
    }
    authenticator_.revoke(device);
    egoReassemblers_.erase(device);
    mtus_.erase(device);
}

std::size_t BleTransport::packetSize() const
{
    // Benachrichtigungen gehen an alle Abonnenten – kleinste bekannte MTU zählt
    std::uint16_t mtu = 0;
    for (const auto& [device, deviceMtu] : mtus_) {
        if (authenticator_.isAuthenticated(device)) {
            mtu = mtu == 0 ? deviceMtu : std::min(mtu, deviceMtu);
        }
    }
    return std::max<std::size_t>(mtu == 0 ? defaultAttMtu : mtu, defaultAttMtu) - attHeaderSize;
}

void BleTransport::sendFragmented(GattCharacteristic characteristic, Fragmenter& fragmenter, const std::vector<std::uint8_t>& message)
{
    for (auto& packet : fragmenter.split(message, packetSize())) {
        application_->notify(characteristic, std::move(packet));
    }
    flush();
}

void BleTransport::sendCurrentState()
{
    for (const auto& message : session_.currentEventMessages()) {
        sendFragmented(GattCharacteristic::event, eventFragmenter_, message);
    }
    if (application_->isNotifying(GattCharacteristic::status)) {
        sendFragmented(GattCharacteristic::status, statusFragmenter_, session_.statusMessage());
    }
}

void BleTransport::flush()
{
    // Gesendete Signale liegen evtl. noch im Puffer – Loop neu bewaffnen (ggf. auf POLLOUT)
    if (loop_) {
        loop_->requestProcessing();
    }
}

void BleTransport::publishEvent(const SituationEvent& event)
{
    if (authenticator_.anyAuthenticated() && application_->isNotifying(GattCharacteristic::event)) {
        sendFragmented(GattCharacteristic::event, eventFragmenter_, eventToCbor(event));
    }
}

void BleTransport::publishStatus(const ReceiverStatus& status)
{
    const cbor::Bytes& message = session_.updateStatus(status);
    if (authenticator_.anyAuthenticated() && application_->isNotifying(GattCharacteristic::status)) {
        sendFragmented(GattCharacteristic::status, statusFragmenter_, message);
    }
}

void BleTransport::publishSituation(const SituationSnapshot& snapshot, const ReceiverStatistics&)
{
    if (!authenticator_.anyAuthenticated() || !application_->isNotifying(GattCharacteristic::situation)) {
        return;
    }
    for (const auto& message : session_.situationMessages(snapshot, SteadyClock::now())) {
        sendFragmented(GattCharacteristic::situation, situationFragmenter_, message);
    }
}

} // namespace citsbike
