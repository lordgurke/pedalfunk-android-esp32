// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

/*
 * ItsTransmitter von der eigenen Position bis zum fertigen 802.11-Rahmen, und zurück:
 * Der eigene Empfangspfad muss den Rahmen wieder auseinandernehmen können.
 */

#include "its_transmitter.hpp"
#include "cam_sender.hpp"
#include "dot11_frame.hpp"
#include "message_decoder.hpp"
#include "time_trigger.hpp"
#include <boost/asio/io_context.hpp>
#include <gtest/gtest.h>
#include <vanetza/common/manual_runtime.hpp>
#include <boost/date_time/posix_time/posix_time.hpp>
#include <cmath>
#include <ctime>
#include <variant>
#include <vector>

using namespace citsbike;

namespace
{

/**
 * Runtime, die der Test von Hand weiterstellt
 */
class TestRuntimeDriver : public RuntimeDriver
{
public:
    explicit TestRuntimeDriver(double startSeconds) :
        runtime_(clockAt(startSeconds))
    {
    }

    vanetza::Runtime& runtime() override { return runtime_; }
    void schedule() override {}

    void advanceTo(double seconds) { runtime_.trigger(clockAt(seconds)); }

    static vanetza::Clock::time_point clockAt(double utcSeconds)
    {
        const auto whole = static_cast<std::time_t>(std::floor(utcSeconds));
        const auto microseconds = std::lround((utcSeconds - static_cast<double>(whole)) * 1e6);
        return vanetza::Clock::at(boost::posix_time::from_time_t(whole)
                                  + boost::posix_time::microseconds(microseconds));
    }

private:
    vanetza::ManualRuntime runtime_;
};

CamState cyclistAt(const GeoPosition& position)
{
    CamState state = cyclistCamState();
    state.stationId = 0x50EDA1FC;
    state.position = position;
    state.headingDeg = 90.0;
    state.speedMps = 5.0;
    state.positionConfidenceMeters = 4.0;
    state.yawRateDegPerSec = 0.0;
    return state;
}

constexpr double startTime = 1762000000.0;

} // namespace

/**
 * Die Hauptsache: Was der Sender erzeugt, versteht der eigene Empfangspfad wieder –
 * 802.11 auseinandernehmen, EtherType prüfen, und die CAM ist die, die reingegeben wurde.
 */
TEST(ItsTransmitter, FrameCarriesTheCamThroughTheReceivePath)
{
    TestRuntimeDriver driver(startTime);
    std::vector<std::vector<std::uint8_t>> frames;
    ItsTransmitterSettings settings;
    settings.stationId = 0x50EDA1FC;
    ItsTransmitter transmitter(driver, [&frames](std::vector<std::uint8_t>&& frame) {
        frames.push_back(std::move(frame));
    }, settings);

    const GeoPosition position { 52.5163, 13.3777 };
    ASSERT_TRUE(transmitter.sendCam(cyclistAt(position)));
    ASSERT_EQ(frames.size(), 1u);

    const auto conversion = dot11ToEthernet(frames.front());
    ASSERT_TRUE(std::holds_alternative<std::vector<std::uint8_t>>(conversion))
        << "Verwerfungsgrund: " << dot11RejectionKey(std::get<Dot11Rejection>(conversion));
    const auto& ethernet = std::get<std::vector<std::uint8_t>>(conversion);

    // Ethernet-II: nach den beiden MAC-Adressen steht der EtherType
    ASSERT_GE(ethernet.size(), 14u);
    const std::uint16_t etherType = static_cast<std::uint16_t>(ethernet[12] << 8 | ethernet[13]);
    EXPECT_EQ(etherType, etherTypeGeoNetworking);

    // Und dahinter muss die CAM stehen, die hineingegeben wurde
    const std::vector<std::uint8_t> payload(ethernet.begin() + 14, ethernet.end());
    bool foundCam = false;
    for (std::size_t iFor1 = 0; iFor1 + 2 <= payload.size() && !foundCam; ++iFor1) {
        const auto observation = decodeCam(payload.data() + iFor1, payload.size() - iFor1);
        if (observation && observation->stationId == 0x50EDA1FCu) {
            foundCam = true;
            EXPECT_EQ(observation->stationType, citsbike::StationType::cyclist);
            EXPECT_NEAR(observation->position.latitudeDeg, position.latitudeDeg, 1e-6);
            EXPECT_NEAR(observation->position.longitudeDeg, position.longitudeDeg, 1e-6);
        }
    }
    EXPECT_TRUE(foundCam) << "die CAM steckt nicht im Rahmen";

    const auto statistics = transmitter.statistics();
    EXPECT_EQ(statistics.accepted, 1u);
    EXPECT_EQ(statistics.framesOut, 1u);
    EXPECT_EQ(statistics.droppedByDcc, 0u);
}

/**
 * Der 802.11-Rahmen muss wie ITS-G5 aussehen: Broadcast, damit die Firmware ihn überhaupt
 * annimmt (radio.c prüft Adresse 1), und Wildcard-BSSID wie im OCB-Betrieb.
 */
TEST(ItsTransmitter, FrameIsBroadcastLikeItsG5)
{
    TestRuntimeDriver driver(startTime);
    std::vector<std::vector<std::uint8_t>> frames;
    ItsTransmitter transmitter(driver, [&frames](std::vector<std::uint8_t>&& frame) {
        frames.push_back(std::move(frame));
    }, ItsTransmitterSettings {});

    ASSERT_TRUE(transmitter.sendCam(cyclistAt({ 52.5163, 13.3777 })));
    ASSERT_EQ(frames.size(), 1u);
    const auto& frame = frames.front();
    ASSERT_GE(frame.size(), 24u);

    // Adresse 1 ab Offset 4 ist Broadcast
    for (std::size_t iFor1 = 4; iFor1 < 10; ++iFor1) {
        EXPECT_EQ(frame[iFor1], 0xFF) << "Adresse 1, Oktett " << (iFor1 - 4);
    }
    // Adresse 3 (BSSID) ab Offset 16 ist die Wildcard
    for (std::size_t iFor1 = 16; iFor1 < 22; ++iFor1) {
        EXPECT_EQ(frame[iFor1], 0xFF) << "BSSID, Oktett " << (iFor1 - 16);
    }
}

/**
 * Der Sendeweg führt über esp_wifi_80211_tx(), und die nimmt kein QoS-Data: gemessen 0 von 250
 * Rahmen gegen 195 von 195 ohne QoS (docs/senden.md). Dass der Rahmen hier ohne QoS entsteht, ist
 * deshalb die Voraussetzung dafür, dass überhaupt etwas über die Luft geht – und es ist an einem
 * einzigen Byte zu erkennen, also leicht zu verlieren.
 */
TEST(ItsTransmitter, FrameIsSentWithoutQosSoTheEspAcceptsIt)
{
    TestRuntimeDriver driver(startTime);
    std::vector<std::vector<std::uint8_t>> frames;
    ItsTransmitter transmitter(driver, [&frames](std::vector<std::uint8_t>&& frame) {
        frames.push_back(std::move(frame));
    }, ItsTransmitterSettings {});

    ASSERT_TRUE(transmitter.sendCam(cyclistAt({ 52.5163, 13.3777 })));
    ASSERT_EQ(frames.size(), 1u);
    // Subtype 0 (Data), nicht 8 (QoS Data)
    EXPECT_EQ(frames.front().at(0), 0x08);
}

/**
 * Die eigene MAC gehört in Adresse 2 – sie ist lokal verwaltet, also mit gesetztem zweiten Bit
 */
TEST(ItsTransmitter, SourceAddressIsTheConfiguredOne)
{
    TestRuntimeDriver driver(startTime);
    std::vector<std::vector<std::uint8_t>> frames;
    ItsTransmitterSettings settings;
    settings.macAddress = vanetza::MacAddress { 0x02, 0xAB, 0xCD, 0xEF, 0x12, 0x34 };
    ItsTransmitter transmitter(driver, [&frames](std::vector<std::uint8_t>&& frame) {
        frames.push_back(std::move(frame));
    }, settings);

    ASSERT_TRUE(transmitter.sendCam(cyclistAt({ 52.5163, 13.3777 })));
    ASSERT_EQ(frames.size(), 1u);
    const std::vector<std::uint8_t> expected { 0x02, 0xAB, 0xCD, 0xEF, 0x12, 0x34 };
    const std::vector<std::uint8_t> actual(frames.front().begin() + 10, frames.front().begin() + 16);
    EXPECT_EQ(actual, expected);
    // Lokal verwaltet: zweites Bit im ersten Oktett
    EXPECT_EQ(actual[0] & 0x02, 0x02);
}

/**
 * Ohne eigene Position lehnt der Router ab, statt eine Nachricht ohne Ortsangabe zu senden
 */
TEST(ItsTransmitter, RejectsCamWithoutUsablePosition)
{
    TestRuntimeDriver driver(startTime);
    std::vector<std::vector<std::uint8_t>> frames;
    ItsTransmitter transmitter(driver, [&frames](std::vector<std::uint8_t>&& frame) {
        frames.push_back(std::move(frame));
    }, ItsTransmitterSettings {});

    CamState state = cyclistAt({ 52.5163, 13.3777 });
    // Jenseits des erlaubten Bereichs der CAM
    state.position = { 123.0, 13.3777 };
    EXPECT_FALSE(transmitter.sendCam(state));
    EXPECT_TRUE(frames.empty());
    EXPECT_EQ(transmitter.statistics().rejected, 1u);
}

/**
 * DCC muss angeschlossen sein: Bei belegtem Kanal wird der Sendeabstand größer,
 * und der gemeldete Zustand wechselt aus Relaxed heraus.
 */
TEST(ItsTransmitter, ChannelLoadChangesTheDccInterval)
{
    TestRuntimeDriver driver(startTime);
    ItsTransmitter transmitter(driver, nullptr, ItsTransmitterSettings {});

    const auto relaxed = transmitter.statistics();
    EXPECT_STREQ(relaxed.dccState, "Relaxed");

    // Voller Kanal, über mehrere Messfenster von je 100 ms
    for (int iFor1 = 1; iFor1 <= 20; ++iFor1) {
        driver.advanceTo(startTime + iFor1 * 0.1);
        transmitter.updateChannelLoad(95, 100);
    }

    const auto loaded = transmitter.statistics();
    EXPECT_GT(loaded.dccIntervalMs, relaxed.dccIntervalMs);
    EXPECT_STRNE(loaded.dccState, "Relaxed");
}

/**
 * Ein leeres Messfenster darf die Zustandsmaschine nicht verstellen
 */
TEST(ItsTransmitter, EmptyChannelLoadWindowIsIgnored)
{
    TestRuntimeDriver driver(startTime);
    ItsTransmitter transmitter(driver, nullptr, ItsTransmitterSettings {});
    const auto before = transmitter.statistics();

    transmitter.updateChannelLoad(0, 0);

    const auto after = transmitter.statistics();
    EXPECT_EQ(after.dccIntervalMs, before.dccIntervalMs);
    EXPECT_STREQ(after.dccState, before.dccState);
}

/**
 * Zusammenspiel mit CamSender: aus Positionsmeldungen werden Rahmen, und zwar nicht mehr
 * als die Erzeugungsregeln erlauben
 */
TEST(ItsTransmitter, WorksTogetherWithCamSender)
{
    TestRuntimeDriver driver(startTime);
    std::vector<std::vector<std::uint8_t>> frames;
    ItsTransmitter transmitter(driver, [&frames](std::vector<std::uint8_t>&& frame) {
        frames.push_back(std::move(frame));
    }, ItsTransmitterSettings {});

    CamSender sender(0x50EDA1FC);
    EgoReport report;
    report.position = { 52.5163, 13.3777 };
    report.speedMps = 5.0;
    report.headingDeg = 90.0;
    report.accuracyMeters = 4.0;
    report.ageSeconds = 0.1;

    // 1 s lang 20 Positionsmeldungen bei zügiger Fahrt
    for (int iFor1 = 0; iFor1 < 20; ++iFor1) {
        const double seconds = iFor1 * 0.05;
        driver.advanceTo(startTime + seconds);
        report.position.latitudeDeg = 52.5163 + iFor1 * 0.0001;
        if (const auto state = sender.update(report, TimePoint {} + std::chrono::milliseconds(std::llround(seconds * 1000.0)))) {
            transmitter.sendCam(*state);
        }
    }

    EXPECT_GE(frames.size(), 8u);
    EXPECT_LE(frames.size(), 11u) << "höchstens 10 je Sekunde, plus die erste";
    EXPECT_EQ(transmitter.statistics().accepted, frames.size());
}
