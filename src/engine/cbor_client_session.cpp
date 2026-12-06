// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "cbor_client_session.hpp"
#include "message_cbor.hpp"
#include <chrono>
#include <variant>

namespace citsbike
{

namespace
{

// Die Geometrie der Kreuzungssicht ändert sich fast nie; die Wiederholung fängt eine verlorene Nachricht auf
constexpr auto junctionRefreshInterval = std::chrono::seconds(10);

} // namespace

CborClientSession::CborClientSession(ClientHub& hub) :
    hub_(hub),
    statusBytes_(statusToCbor(hub.currentStatus()))
{
}

bool CborClientSession::receive(std::span<const std::uint8_t> message)
{
    const auto parsed = parseClientCbor(message);
    if (!parsed) {
        hub_.countRejectedEgo();
        return false;
    }
    if (const auto* report = std::get_if<EgoReport>(&*parsed)) {
        hub_.submitEgo(*report, EgoOrigin::remote);
    } else if (const auto* order = std::get_if<MapOrder>(&*parsed)) {
        hub_.applyMapOrder(*order);
    } else {
        const ClientConfig& config = std::get<ClientConfig>(*parsed);
        if (config.junctionView) {
            junctionWanted_ = *config.junctionView;
            // Der Client fängt (wieder) an: Geometrie mit dem nächsten Lagebild schicken
            junctionSentAt_.reset();
        }
        hub_.applyConfig(config);
    }
    return true;
}

const cbor::Bytes& CborClientSession::updateStatus(const ReceiverStatus& status)
{
    statusBytes_ = statusToCbor(status);
    return statusBytes_;
}

std::vector<cbor::Bytes> CborClientSession::situationMessages(const SituationSnapshot& snapshot, TimePoint now)
{
    std::vector<cbor::Bytes> messages;
    if (junctionWanted_ && snapshot.junction) {
        // Die Geometrie vor dem Lagebild, das sich auf sie bezieht
        const bool refreshDue = !junctionSentAt_ || now - *junctionSentAt_ >= junctionRefreshInterval;
        if (refreshDue || snapshot.junction->geometryVersion != sentJunctionVersion_) {
            messages.push_back(junctionToCbor(*snapshot.junction));
            sentJunctionVersion_ = snapshot.junction->geometryVersion;
            junctionSentAt_ = now;
        }
    }
    messages.push_back(situationToCbor(snapshot, junctionWanted_));
    return messages;
}

std::vector<cbor::Bytes> CborClientSession::currentEventMessages() const
{
    std::vector<cbor::Bytes> messages;
    for (const SituationEvent& event : hub_.currentEvents()) {
        messages.push_back(eventToCbor(event));
    }
    return messages;
}

} // namespace citsbike
