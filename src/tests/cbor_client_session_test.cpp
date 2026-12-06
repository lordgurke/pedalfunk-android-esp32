// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "cbor_client_session.hpp"
#include "message_cbor.hpp"
#include <gtest/gtest.h>

using namespace citsbike;

namespace
{

/**
 * Hält fest, was die Sitzung an den Hub weiterreicht
 */
class RecordingHub : public ClientHub
{
public:
    ReceiverStatus currentStatus() const override { return status; }
    std::vector<SituationEvent> currentEvents() const override { return events; }

    bool submitEgo(const EgoReport& report, EgoOrigin origin) override
    {
        egoReports.push_back(report);
        egoOrigins.push_back(origin);
        return true;
    }

    void countRejectedEgo() override { ++rejected; }
    void applyConfig(const ClientConfig& config) override { configs.push_back(config); }
    void applyMapOrder(const MapOrder& order) override { orders.push_back(order); }

    ReceiverStatus status;
    std::vector<SituationEvent> events;
    std::vector<EgoReport> egoReports;
    std::vector<EgoOrigin> egoOrigins;
    std::vector<ClientConfig> configs;
    std::vector<MapOrder> orders;
    int rejected = 0;
};

cbor::Bytes egoMessage()
{
    cbor::Writer writer;
    writer.beginMap(4);
    writer.signedInteger(0); writer.signedInteger(cborprotocol::ego);
    writer.signedInteger(1); writer.signedInteger(525163000);
    writer.signedInteger(2); writer.signedInteger(133777000);
    writer.signedInteger(6); writer.signedInteger(0);
    return writer.release();
}

cbor::Bytes configMessage(bool junctionView)
{
    cbor::Writer writer;
    writer.beginMap(3);
    writer.signedInteger(0); writer.signedInteger(cborprotocol::config);
    writer.signedInteger(1); writer.signedInteger(static_cast<std::int64_t>(RoadUserRole::cyclist));
    writer.signedInteger(2); writer.signedInteger(junctionView ? 1 : 0);
    return writer.release();
}

SituationSnapshot snapshotWithJunction(std::uint32_t geometryVersion)
{
    SituationSnapshot snapshot;
    JunctionReport junction;
    junction.stationId = 4711;
    junction.geometryVersion = geometryVersion;
    snapshot.junction = junction;
    return snapshot;
}

} // namespace

TEST(CborClientSession, PassesClientMessagesToHub)
{
    RecordingHub hub;
    CborClientSession session(hub);

    EXPECT_TRUE(session.receive(egoMessage()));
    EXPECT_TRUE(session.receive(configMessage(false)));
    ASSERT_EQ(hub.egoReports.size(), 1u);
    EXPECT_DOUBLE_EQ(hub.egoReports.front().position.latitudeDeg, 52.5163);
    EXPECT_EQ(hub.egoOrigins.front(), EgoOrigin::remote);
    ASSERT_EQ(hub.configs.size(), 1u);
    EXPECT_EQ(hub.configs.front().role, RoadUserRole::cyclist);

    EXPECT_FALSE(session.receive(cbor::Bytes { 0xFF, 0x00 }));
    EXPECT_EQ(hub.rejected, 1);
}

TEST(CborClientSession, KeepsLatestStatus)
{
    RecordingHub hub;
    hub.status.egoFix = true;
    CborClientSession session(hub);
    EXPECT_EQ(session.statusMessage(), statusToCbor(hub.status));

    ReceiverStatus changed;
    changed.radioUp = true;
    EXPECT_EQ(session.updateStatus(changed), statusToCbor(changed));
    EXPECT_EQ(session.statusMessage(), statusToCbor(changed));
}

TEST(CborClientSession, SendsCurrentEvents)
{
    RecordingHub hub;
    SituationEvent warning;
    warning.kind = SituationEventKind::warningStart;
    warning.stationId = 42;
    hub.events = { warning, warning };
    CborClientSession session(hub);

    const auto messages = session.currentEventMessages();
    ASSERT_EQ(messages.size(), 2u);
    EXPECT_EQ(messages.front(), eventToCbor(warning));
}

TEST(CborClientSession, JunctionGeometryOnlyOnRequest)
{
    RecordingHub hub;
    CborClientSession session(hub);
    const TimePoint start = SteadyClock::now();

    // Nicht bestellt: nur das Lagebild, ohne Signale der Kreuzungssicht
    const SituationSnapshot snapshot = snapshotWithJunction(1);
    auto messages = session.situationMessages(snapshot, start);
    ASSERT_EQ(messages.size(), 1u);
    EXPECT_EQ(messages.front(), situationToCbor(snapshot, false));

    session.receive(configMessage(true));
    messages = session.situationMessages(snapshot, start);
    ASSERT_EQ(messages.size(), 2u);
    EXPECT_EQ(messages[0], junctionToCbor(*snapshot.junction));
    EXPECT_EQ(messages[1], situationToCbor(snapshot, true));

    // Abbestellt: wieder nur das Lagebild
    session.receive(configMessage(false));
    EXPECT_EQ(session.situationMessages(snapshot, start).size(), 1u);
}

TEST(CborClientSession, JunctionGeometryOnChangeAndAsRefresh)
{
    RecordingHub hub;
    CborClientSession session(hub);
    const TimePoint start = SteadyClock::now();
    session.receive(configMessage(true));

    EXPECT_EQ(session.situationMessages(snapshotWithJunction(1), start).size(), 2u);
    // Gleiche Geometrie: nicht wiederholen …
    EXPECT_EQ(session.situationMessages(snapshotWithJunction(1), start + std::chrono::seconds(9)).size(), 1u);
    // … außer als Auffrischung nach 10 s
    EXPECT_EQ(session.situationMessages(snapshotWithJunction(1), start + std::chrono::seconds(10)).size(), 2u);
    // Neue Geometrie sofort
    EXPECT_EQ(session.situationMessages(snapshotWithJunction(2), start + std::chrono::seconds(11)).size(), 2u);

    // Erneute Bestellung (App wieder verbunden): Geometrie sofort, auch wenn unverändert
    session.receive(configMessage(true));
    EXPECT_EQ(session.situationMessages(snapshotWithJunction(2), start + std::chrono::seconds(12)).size(), 2u);
}
