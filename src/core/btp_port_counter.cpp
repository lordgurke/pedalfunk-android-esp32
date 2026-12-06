// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "btp_port_counter.hpp"
#include <algorithm>
#include <iterator>
#include <utility>

namespace citsbike
{

namespace
{

constexpr std::pair<std::uint16_t, std::string_view> portNames[] = {
    { 2001, "CAM" },
    { 2002, "DENM" },
    { 2003, "MAPEM" },
    { 2004, "SPATEM" },
    { 2005, "SAEM" },
    { 2006, "IVIM" },
    { 2007, "SREM" },
    { 2008, "SSEM" },
    { 2009, "CPM" },
    { 2010, "EVCSN" },
    { 2011, "TPG" },
    { 2012, "EV-RSR" },
    { 2013, "RTCMEM" },
    { 2014, "CTLM" },
    { 2015, "CRLM" },
    { 2016, "EC/AT" },
    { 2017, "MCDM" },
    { 2018, "VAM" },
    { 2019, "IMZM" },
    { 2020, "DSM" },
    { 2023, "MRM" },
};

} // namespace

std::string_view btpPortName(std::uint16_t port)
{
    const auto found = std::find_if(std::begin(portNames), std::end(portNames),
                                    [port](const auto& entry) { return entry.first == port; });
    return found != std::end(portNames) ? found->second : std::string_view {};
}

std::string btpPortSummary(const std::map<std::uint16_t, std::uint64_t>& counts, std::uint64_t otherPorts)
{
    std::string summary;
    const auto append = [&summary](const std::string& entry) {
        if (!summary.empty()) {
            summary += ", ";
        }
        summary += entry;
    };
    for (const auto& [port, count] : counts) {
        const std::string_view name = btpPortName(port);
        append(std::to_string(port) + (name.empty() ? "" : " " + std::string(name)) + "=" + std::to_string(count));
    }
    if (otherPorts > 0) {
        append("weitere Ports=" + std::to_string(otherPorts));
    }
    return summary;
}

BtpPortCounter::BtpPortCounter(std::size_t maximumPorts) :
    maximumPorts_(maximumPorts)
{
}

bool BtpPortCounter::count(std::uint16_t port)
{
    if (const auto known = counts_.find(port); known != counts_.end()) {
        ++known->second;
        return false;
    }
    if (counts_.size() >= maximumPorts_) {
        ++otherPorts_;
        return false;
    }
    counts_[port] = 1;
    return true;
}

} // namespace citsbike
