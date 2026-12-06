// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "btp_port_counter.hpp"
#include <gtest/gtest.h>

using namespace citsbike;

TEST(BtpPortCounter, KnowsCommonMessageNames)
{
    EXPECT_EQ(btpPortName(2001), "CAM");
    EXPECT_EQ(btpPortName(2006), "IVIM");
    EXPECT_EQ(btpPortName(2009), "CPM");
    EXPECT_EQ(btpPortName(2018), "VAM");
    EXPECT_TRUE(btpPortName(4711).empty());
}

TEST(BtpPortCounter, CountsPerPortAndReportsFirstSighting)
{
    BtpPortCounter counter;
    EXPECT_TRUE(counter.count(2018));
    EXPECT_FALSE(counter.count(2018));
    EXPECT_TRUE(counter.count(2001));
    EXPECT_FALSE(counter.count(2018));

    EXPECT_EQ(counter.counts().at(2018), 3u);
    EXPECT_EQ(counter.counts().at(2001), 1u);
    EXPECT_EQ(counter.otherPorts(), 0u);
}

TEST(BtpPortCounter, LimitsTheNumberOfPorts)
{
    BtpPortCounter counter(2);
    counter.count(2001);
    counter.count(2004);
    // Weitere Ports werden nur noch gemeinsam gezählt und nicht als neu gemeldet
    EXPECT_FALSE(counter.count(5000));
    EXPECT_FALSE(counter.count(5001));
    // Bekannte zählen weiter einzeln
    counter.count(2004);

    EXPECT_EQ(counter.counts().size(), 2u);
    EXPECT_EQ(counter.counts().at(2004), 2u);
    EXPECT_EQ(counter.otherPorts(), 2u);
}

TEST(BtpPortCounter, SummaryListsPortsWithNames)
{
    BtpPortCounter counter(3);
    EXPECT_EQ(btpPortSummary(counter.counts()), "");
    counter.count(2004);
    counter.count(2004);
    counter.count(2001);
    counter.count(4711);
    counter.count(4712);
    EXPECT_EQ(btpPortSummary(counter.counts(), counter.otherPorts()), "2001 CAM=1, 2004 SPATEM=2, 4711=1, weitere Ports=1");
}
