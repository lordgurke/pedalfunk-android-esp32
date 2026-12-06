// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "event_generator.hpp"
#include <gtest/gtest.h>

using namespace citsbike;
using namespace std::chrono_literals;

namespace
{

ObjectReport object(std::uint32_t stationId, ThreatLevel level, double relativeBearing)
{
    ObjectReport report;
    report.stationId = stationId;
    report.stationType = StationType::passengerCar;
    report.level = level;
    report.relativeBearingDeg = relativeBearing;
    report.bearingDeg = relativeBearing;
    report.distanceMeters = 30.0;
    return report;
}

SituationSnapshot snapshotWith(std::vector<ObjectReport> objects, std::vector<EventReport> hazards = {})
{
    SituationSnapshot snapshot;
    snapshot.ego.hasFix = true;
    snapshot.objects = std::move(objects);
    snapshot.events = std::move(hazards);
    return snapshot;
}

std::vector<SituationEventKind> kinds(const std::vector<SituationEvent>& events)
{
    std::vector<SituationEventKind> result;
    for (const auto& event : events) {
        result.push_back(event.kind);
    }
    return result;
}

} // namespace

TEST(EventGenerator, DirectionSectors)
{
    EXPECT_EQ(directionSector(0.0), 0);
    EXPECT_EQ(directionSector(44.0), 1);
    EXPECT_EQ(directionSector(90.0), 2);
    EXPECT_EQ(directionSector(-90.0), 6);
    EXPECT_EQ(directionSector(350.0), 0);
    EXPECT_EQ(directionSector(-170.0), 4);
}

TEST(EventGenerator, WarningLifecycle)
{
    EventGenerator generator;
    const TimePoint start {};

    auto events = generator.update(snapshotWith({ object(1, ThreatLevel::caution, -90.0) }), start);
    ASSERT_EQ(kinds(events), std::vector { SituationEventKind::warningStart });
    EXPECT_EQ(events.front().level, ThreatLevel::caution);
    EXPECT_EQ(events.front().sector, 6);
    EXPECT_TRUE(events.front().relativeSector);
    EXPECT_EQ(events.front().clock, 9);

    // Gleicher Zustand -> keine Events (Entprellung)
    EXPECT_TRUE(generator.update(snapshotWith({ object(1, ThreatLevel::caution, -88.0) }), start + 200ms).empty());

    // Stufenwechsel -> sofort Update
    events = generator.update(snapshotWith({ object(1, ThreatLevel::danger, -88.0) }), start + 400ms);
    ASSERT_EQ(kinds(events), std::vector { SituationEventKind::warningUpdate });
    EXPECT_EQ(events.front().level, ThreatLevel::danger);

    // Sektorwechsel -> Update, aber erst nach der Mindestpause
    EXPECT_TRUE(generator.update(snapshotWith({ object(1, ThreatLevel::danger, 10.0) }), start + 600ms).empty());
    events = generator.update(snapshotWith({ object(1, ThreatLevel::danger, 10.0) }), start + 2500ms);
    ASSERT_EQ(kinds(events), std::vector { SituationEventKind::warningUpdate });
    EXPECT_EQ(events.front().sector, 0);

    // Keine Gefahr mehr -> Ende
    events = generator.update(snapshotWith({ object(1, ThreatLevel::none, 10.0) }), start + 2700ms);
    ASSERT_EQ(kinds(events), std::vector { SituationEventKind::warningEnd });
    EXPECT_EQ(events.front().stationId, 1u);
}

TEST(EventGenerator, PassingVehicleDoesNotChatter)
{
    EventGenerator generator;
    const TimePoint start {};
    generator.update(snapshotWith({ object(1, ThreatLevel::danger, -60.0) }), start);

    // Fahrzeug zieht vor dem Rad vorbei: Sektor 7 -> 0 -> 2 innerhalb von 0,4 s
    std::size_t updateCount = 0;
    const double bearings[] = { -30.0, 0.0, 60.0, 90.0 };
    for (int iFor1 = 0; iFor1 < 4; ++iFor1) {
        updateCount += generator.update(snapshotWith({ object(1, ThreatLevel::danger, bearings[iFor1]) }), start + (iFor1 + 1) * 100ms).size();
    }
    EXPECT_EQ(updateCount, 0u);
}

TEST(EventGenerator, MostCriticalObjectIsPrimary)
{
    EventGenerator generator;
    generator.update(snapshotWith({ object(1, ThreatLevel::caution, -90.0) }), TimePoint {});

    // Tracker liefert sortiert: danger zuerst
    const auto events = generator.update(snapshotWith({ object(2, ThreatLevel::danger, 90.0), object(1, ThreatLevel::caution, -90.0) }), TimePoint {});
    ASSERT_EQ(kinds(events), std::vector { SituationEventKind::warningUpdate });
    EXPECT_EQ(events.front().stationId, 2u);
}

TEST(EventGenerator, EmergencyVehicleStartAndEnd)
{
    EventGenerator generator;
    ObjectReport ambulance = object(7, ThreatLevel::none, 180.0);
    ambulance.lightBarActive = true;

    auto events = generator.update(snapshotWith({ ambulance }), TimePoint {});
    ASSERT_EQ(kinds(events), std::vector { SituationEventKind::emergencyStart });
    EXPECT_EQ(events.front().sector, 4);

    EXPECT_TRUE(generator.update(snapshotWith({ ambulance }), TimePoint {}).empty());

    ambulance.lightBarActive = false;
    events = generator.update(snapshotWith({ ambulance }), TimePoint {});
    ASSERT_EQ(kinds(events), std::vector { SituationEventKind::emergencyEnd });
    EXPECT_EQ(events.front().stationId, 7u);
}

TEST(EventGenerator, HazardStartAndEnd)
{
    EventGenerator generator;
    EventReport roadworks;
    roadworks.originatingStationId = 99;
    roadworks.sequenceNumber = 3;
    roadworks.causeCode = 3;
    roadworks.distanceMeters = 150.0;
    roadworks.relativeBearingDeg = 0.0;

    auto events = generator.update(snapshotWith({}, { roadworks }), TimePoint {});
    ASSERT_EQ(kinds(events), std::vector { SituationEventKind::hazardStart });
    EXPECT_EQ(events.front().causeCode, 3);
    EXPECT_EQ(events.front().sequenceNumber, 3);

    EXPECT_TRUE(generator.update(snapshotWith({}, { roadworks }), TimePoint {}).empty());

    events = generator.update(snapshotWith({}, {}), TimePoint {});
    ASSERT_EQ(kinds(events), std::vector { SituationEventKind::hazardEnd });
}

TEST(EventGenerator, CurrentStateForNewClients)
{
    EventGenerator generator;
    ObjectReport ambulance = object(7, ThreatLevel::none, 180.0);
    ambulance.sirenActive = true;
    generator.update(snapshotWith({ object(1, ThreatLevel::danger, -90.0), ambulance }), TimePoint {});

    const auto state = generator.currentState();
    ASSERT_EQ(state.size(), 2u);
    EXPECT_EQ(state[0].kind, SituationEventKind::warningStart);
    EXPECT_EQ(state[1].kind, SituationEventKind::emergencyStart);
}

TEST(EventGenerator, ClockDirection)
{
    EXPECT_EQ(directionClock(0.0), 12);
    EXPECT_EQ(directionClock(14.0), 12);
    EXPECT_EQ(directionClock(16.0), 1);
    EXPECT_EQ(directionClock(90.0), 3);
    EXPECT_EQ(directionClock(180.0), 6);
    EXPECT_EQ(directionClock(-150.0), 7);
    EXPECT_EQ(directionClock(-90.0), 9);
    EXPECT_EQ(directionClock(-10.0), 12);
    EXPECT_EQ(directionClock(350.0 + 360.0), 12);
}

TEST(EventGenerator, YieldingIsReportedAndItsChangeIsAnUpdate)
{
    EventGenerator generator;
    const TimePoint start {};
    ObjectReport car = object(1, ThreatLevel::danger, -90.0);
    auto events = generator.update(snapshotWith({ car }), start);
    ASSERT_EQ(kinds(events), std::vector { SituationEventKind::warningStart });
    EXPECT_FALSE(events[0].yielding);

    // Das Auto bremst für das Rad: Stufe sinkt auf Vorsicht mit Kennzeichen
    car.level = ThreatLevel::caution;
    car.yielding = true;
    events = generator.update(snapshotWith({ car }), start + 200ms);
    ASSERT_EQ(kinds(events), std::vector { SituationEventKind::warningUpdate });
    EXPECT_TRUE(events[0].yielding);

    // Bremse gelöst, Stufe bleibt zufällig Vorsicht: auch das ist eine Meldung wert
    car.yielding = false;
    events = generator.update(snapshotWith({ car }), start + 400ms);
    ASSERT_EQ(kinds(events), std::vector { SituationEventKind::warningUpdate });
    EXPECT_FALSE(events[0].yielding);
    EXPECT_TRUE(generator.update(snapshotWith({ car }), start + 600ms).empty());
}

TEST(EventGenerator, WideOncomingVehicleIsAnnouncedOncePerPass)
{
    EventGenerator generator;
    const TimePoint start {};
    ObjectReport van = object(7, ThreatLevel::none, 5.0);
    van.wideOncoming = true;
    van.widthMeters = 2.4;

    const auto first = generator.update(snapshotWith({ van }), start);
    ASSERT_EQ(first.size(), 1u);
    EXPECT_EQ(first.front().kind, SituationEventKind::wideOncoming);
    EXPECT_EQ(first.front().stationId, 7u);
    EXPECT_EQ(first.front().level, ThreatLevel::none);
    ASSERT_TRUE(first.front().widthMeters.has_value());
    EXPECT_DOUBLE_EQ(*first.front().widthMeters, 2.4);
    ASSERT_TRUE(first.front().clock.has_value());
    EXPECT_EQ(*first.front().clock, 12);

    // Solange es entgegenkommt: kein zweiter Hinweis, und kein Ende
    EXPECT_TRUE(generator.update(snapshotWith({ van }), start + 1s).empty());
    van.wideOncoming = false;
    EXPECT_TRUE(generator.update(snapshotWith({ van }), start + 2s).empty());
    // Kein Zustand für neu verbundene Clients – ein Hinweis, der vorbei ist, bleibt vorbei
    EXPECT_TRUE(generator.currentState().empty());

    // Ein Fahrzeug, das gleichzeitig warnt: Warnung und Hinweis kommen getrennt
    ObjectReport warning = object(8, ThreatLevel::caution, 0.0);
    warning.wideOncoming = true;
    EXPECT_EQ(kinds(generator.update(snapshotWith({ warning }), start + 3s)),
              (std::vector<SituationEventKind> { SituationEventKind::warningStart, SituationEventKind::wideOncoming }));
}
