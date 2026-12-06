// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "its_receiver.hpp"
#include <gtest/gtest.h>
#include <vanetza/common/manual_runtime.hpp>
#include <vanetza/common/position_provider.hpp>
#include <boost/date_time/posix_time/posix_time.hpp>
#include <chrono>

using namespace citsbike;

namespace
{

class IdleLink : public FrameLink
{
public:
    void request(const vanetza::dcc::DataRequest&, std::unique_ptr<vanetza::ChunkPacket>) override {}
    void setIndicationCallback(IndicationCallback) override {}
    std::uint64_t receivedFrames() const override { return 0; }
    std::uint64_t suppressedTransmissions() const override { return 0; }
    bool isUp() const override { return true; }
};

class ManualClock : public RuntimeDriver
{
public:
    ManualClock() : runtime_(vanetza::Clock::at(boost::posix_time::time_from_string("2026-10-19 12:00:00"))) {}

    vanetza::Runtime& runtime() override { return runtime_; }
    void schedule() override {}

    vanetza::ManualRuntime& manual() { return runtime_; }

private:
    vanetza::ManualRuntime runtime_;
};

class NoPosition : public vanetza::PositionProvider
{
public:
    const vanetza::PositionFix& position_fix() override { return fix_; }

private:
    vanetza::PositionFix fix_;
};

} // namespace

/*
 * Die ReceiverEngine der App baut den Receiver neu auf, wenn das Funkmodul wieder angesteckt wird,
 * die Runtime bleibt. Ein übrig gebliebener Zeitgeber riefe dann den gelöschten Receiver auf.
 */
TEST(ItsReceiver, LeavesNoTimersInRuntimeThatOutlivesIt)
{
    ManualClock clock;
    IdleLink link;
    NoPosition position;
    {
        const ItsReceiver receiver(clock, link, position, false);
        EXPECT_NE(clock.manual().next(), vanetza::Clock::time_point::max());
    }
    // ASSERT: bei einem Rückfall nicht in den gelöschten Receiver springen
    ASSERT_EQ(clock.manual().next(), vanetza::Clock::time_point::max());
    clock.manual().trigger(std::chrono::seconds(5));
}
