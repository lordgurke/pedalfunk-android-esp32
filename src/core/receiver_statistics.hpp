// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cstdint>
#include <map>

namespace citsbike
{

struct ReceiverStatistics
{
    std::uint64_t receivedFrames = 0;
    std::uint64_t camCount = 0;
    std::uint64_t denmCount = 0;
    std::uint64_t undecodableCount = 0;
    std::uint64_t routerDrops = 0;
    std::uint64_t suppressedTransmissions = 0;
    // Verworfene Positionsmeldungen vom Smartphone (ungültig oder zu häufig)
    std::uint64_t egoRejected = 0;
    std::uint64_t spatemCount = 0;
    std::uint64_t mapemCount = 0;
    // Empfangene BTP-Pakete je Zielport, auch auf nicht ausgewerteten Ports (VAM, CPM, IVIM …)
    std::map<std::uint16_t, std::uint64_t> btpPorts;
    // Pakete auf Ports, die nicht mehr einzeln gezählt werden (Grenze im BtpPortCounter)
    std::uint64_t btpOtherPorts = 0;
};

} // namespace citsbike
