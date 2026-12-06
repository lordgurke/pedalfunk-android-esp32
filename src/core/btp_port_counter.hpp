// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace citsbike
{

/**
 * @return gebräuchlicher Name der Nachricht auf einem BTP-Zielport (ETSI TS 103 248), leer wenn unbekannt
 */
std::string_view btpPortName(std::uint16_t port);

/**
 * "2001 CAM=12, 2004 SPATEM=340, 4711=1" – aufsteigend nach Port; leer ohne Pakete
 *
 * @param otherPorts Pakete auf Ports, die nicht mehr einzeln gezählt wurden
 */
std::string btpPortSummary(const std::map<std::uint16_t, std::uint64_t>& counts, std::uint64_t otherPorts = 0);

/**
 * Zählt empfangene BTP-Pakete je Zielport – auch auf Ports, die its-rx nicht auswertet (VAM, CPM, IVIM …).
 * So zeigt sich, was im Empfangsbereich überhaupt gesendet wird.
 *
 * Die Zahl der einzeln gezählten Ports ist begrenzt: Der Port kommt aus dem Funkempfang, und wer beliebige
 * Portnummern sendet, soll den Speicher nicht füllen können.
 */
class BtpPortCounter
{
public:
    explicit BtpPortCounter(std::size_t maximumPorts = 32);

    /**
     * @return true, wenn auf diesem Port zum ersten Mal etwas ankam (und er noch einzeln gezählt wird)
     */
    bool count(std::uint16_t port);

    const std::map<std::uint16_t, std::uint64_t>& counts() const { return counts_; }

    // Pakete auf Ports jenseits der Grenze
    std::uint64_t otherPorts() const { return otherPorts_; }

private:
    std::size_t maximumPorts_;
    std::map<std::uint16_t, std::uint64_t> counts_;
    std::uint64_t otherPorts_ = 0;
};

} // namespace citsbike
