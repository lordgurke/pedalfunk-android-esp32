// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "cam_state.hpp"
#include "traffic_light.hpp"
#include "runtime_driver.hpp"
#include <vanetza/dcc/flow_control.hpp>
#include <vanetza/dcc/fully_meshed_state_machine.hpp>
#include <vanetza/dcc/single_reactive_transmit_rate_control.hpp>
#include <vanetza/geonet/mib.hpp>
#include <vanetza/geonet/router.hpp>
#include <vanetza/net/mac_address.hpp>
#include <vanetza/security/security_entity.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace citsbike
{

struct ItsTransmitterSettings
{
    // Pseudonym der eigenen Station; gehört zur stationID der CAM
    std::uint32_t stationId = 0;
    // Lokal verwaltete MAC (zweites Bit im ersten Oktett), passend zum Pseudonym
    vanetza::MacAddress macAddress { 0x02, 0x00, 0x00, 0x00, 0x00, 0x00 };
    StationType stationType = StationType::cyclist;
    // Länge der Warteschlange von DCC je Zugangsklasse; 0 = unbegrenzt
    std::size_t queueLength = 4;
};

/**
 * MAC aus dem Pseudonym: lokal verwaltet (zweites Bit im ersten Oktett), damit sie keiner
 * Herstellerkennung gleicht und mit dem Pseudonym zusammen wechselt.
 */
vanetza::MacAddress macFromStationId(std::uint32_t stationId);

/**
 * Stationstyp zur Rolle, die der Client eingestellt hat
 */
StationType stationTypeForRole(RoadUserRole role);

struct ItsTransmitterStatistics
{
    // vom GeoNetworking-Router angenommen
    std::uint64_t accepted = 0;
    // vom Router abgelehnt (z.B. keine Position)
    std::uint64_t rejected = 0;
    // von DCC verworfen, weil die Lebensdauer vor dem Senden ablief
    std::uint64_t droppedByDcc = 0;
    // fertige Rahmen an die Funkschnittstelle
    std::uint64_t framesOut = 0;
    // aktuell von DCC erlaubter Abstand zwischen zwei Sendungen, in Millisekunden
    std::int64_t dccIntervalMs = 0;
    // Name des DCC-Zustands (Relaxed, Active, Restrictive)
    const char* dccState = "";
};

/**
 * Verpackt eine CAM so, wie eine echte Station es täte: ASN.1, BTP-B, GeoNetworking-SHB,
 * Secured-Hülle, DCC und zuletzt ein 802.11-Rahmen im OCB-Stil.
 *
 * Gegenstück zu ItsReceiver. Gefunkt wird hier nichts – was fertig ist, geht an die
 * übergebene Senke. Wer sie bedient, entscheidet, ob und wohin gesendet wird.
 *
 * **Die Nachrichten sind nicht gültig signiert.** Die Secured-Hülle entsteht mit Vanetzas
 * Dummy-Signatur, damit sie aufgebaut ist wie eine echte. Serienfahrzeuge verwerfen sie,
 * der eigene Empfänger nimmt sie an (siehe its_receiver.hpp).
 */
class ItsTransmitter
{
public:
    /**
     * @param sink nimmt den fertigen 802.11-Rahmen ohne FCS entgegen
     */
    using FrameSink = std::function<void(std::vector<std::uint8_t>&&)>;

    ItsTransmitter(RuntimeDriver& trigger, FrameSink sink, const ItsTransmitterSettings& settings);
    ~ItsTransmitter();

    /**
     * Kodiert den Zustand als CAM und gibt sie an GeoNetworking weiter.
     *
     * Ob tatsächlich ein Rahmen entsteht, entscheidet danach DCC: Die Nachricht kann
     * in der Warteschlange warten oder verworfen werden.
     *
     * @return false wenn der Router die Anforderung abgelehnt hat
     */
    bool sendCam(const CamState& state);

    /**
     * Kanalauslastung für DCC nachführen. Erwartet wird ein Aufruf je 100 ms – so lang ist
     * das Messfenster der Norm (TCBR) und das Abtastintervall der Zustandsmaschine.
     *
     * @param busyProbes Anteil des Fensters, in dem der Kanal belegt war
     * @param totalProbes Größe des Fensters in denselben Einheiten
     */
    void updateChannelLoad(unsigned busyProbes, unsigned totalProbes);

    ItsTransmitterStatistics statistics() const;

private:
    class Dot11Link;

    RuntimeDriver& trigger_;
    ItsTransmitterSettings settings_;
    std::unique_ptr<Dot11Link> link_;
    vanetza::dcc::FullyMeshedStateMachine stateMachine_;
    vanetza::dcc::SingleReactiveTransmitRateControl rateControl_;
    std::unique_ptr<vanetza::dcc::FlowControl> flowControl_;
    vanetza::geonet::MIB mib_;
    std::unique_ptr<vanetza::security::SecurityEntity> securityEntity_;
    std::unique_ptr<vanetza::geonet::Router> router_;
    ItsTransmitterStatistics statistics_;
};

} // namespace citsbike
