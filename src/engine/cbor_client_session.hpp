// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "cbor.hpp"
#include "situation_sink.hpp"
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace citsbike
{

/**
 * CBOR-Nachrichten mit einem Client, ohne Transport: verteilt seine Nachrichten an den ClientHub
 * und kodiert, was zu ihm geht – samt der Kreuzungssicht, die er bestellt.
 *
 * BleTransport ergänzt Paketaufteilung und Anmeldung, die native Bibliothek der App reicht die
 * Nachrichten direkt durch.
 */
class CborClientSession
{
public:
    explicit CborClientSession(ClientHub& hub);

    /**
     * Eine vollständige Nachricht des Clients: Position, Einstellungen oder Karten-Bestellung
     *
     * @return false, wenn sie nicht dekodierbar war (zählt im Hub als verworfene Position)
     */
    bool receive(std::span<const std::uint8_t> message);

    /**
     * Status kodieren und für statusMessage() merken
     */
    const cbor::Bytes& updateStatus(const ReceiverStatus& status);

    /**
     * Zuletzt kodierter Status, zum Lesen und für einen neu angemeldeten Client
     */
    const cbor::Bytes& statusMessage() const { return statusBytes_; }

    /**
     * Nachrichten zu einem Lagebild in Sendereihenfolge: die Geometrie der Kreuzungssicht, wenn
     * bestellt und geändert oder als Auffrischung fällig, danach das Lagebild.
     * Nur aufrufen, wenn die Nachrichten auch gesendet werden – die Auffrischung zählt ab hier.
     */
    std::vector<cbor::Bytes> situationMessages(const SituationSnapshot& snapshot, TimePoint now);

    /**
     * Offene Ereignisse für einen neu angemeldeten Client
     */
    std::vector<cbor::Bytes> currentEventMessages() const;

private:
    ClientHub& hub_;
    cbor::Bytes statusBytes_;

    // Kreuzungssicht nur auf Bestellung des Clients. Bleibt über einen Verbindungsabbruch hinweg bestehen.
    bool junctionWanted_ = false;
    // Zuletzt gesendete Geometrie und wann – sie wird nur bei Änderung und als Auffrischung wiederholt
    std::uint32_t sentJunctionVersion_ = 0;
    std::optional<TimePoint> junctionSentAt_;
};

} // namespace citsbike
