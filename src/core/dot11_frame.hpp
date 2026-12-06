// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <variant>
#include <vector>

namespace citsbike
{

/**
 * Warum ein 802.11-Frame kein verwertbarer ITS-G5-Datenframe ist.
 * Dieselben Gründe wie in der MQTT-Brücke (tools/mqtt-bridge/its_mqtt_bridge.py).
 */
enum class Dot11Rejection
{
    tooLarge,
    tooShort,
    protocolVersion,
    notData,
    noPayload,
    encrypted,
    fourAddress,
    noLlc,
    notSnap,
    otherEthertype,
};

/**
 * Kurzname wie in der MQTT-Brücke ("too-short", "not-data" …) für Zähler und Log
 */
const char* dot11RejectionKey(Dot11Rejection rejection);

constexpr std::uint16_t etherTypeGeoNetworking = 0x8947;
// 802.11-MSDU-Obergrenze plus Header – alles darüber ist kein gültiger Frame
constexpr std::size_t maximumDot11FrameSize = 2400;

/**
 * Entfernt die FCS, falls der Frame mit einer gültigen endet (je nach Empfänger enthalten oder nicht)
 */
std::span<const std::uint8_t> stripFcs(std::span<const std::uint8_t> frame);

using Dot11Conversion = std::variant<std::vector<std::uint8_t>, Dot11Rejection>;

/**
 * Wandelt einen rohen 802.11-Datenframe (mit oder ohne FCS) in einen Ethernet-II-Frame mit
 * EtherType GeoNetworking, wie ihn ItsReceiver erwartet: Ziel, Quelle, EtherType, Nutzlast.
 *
 * Angenommen werden nur unverschlüsselte Datenframes mit LLC/SNAP; die Adressen richten sich
 * nach To-DS/From-DS (ITS-G5 sendet ohne beide, wie OCB/IBSS).
 */
Dot11Conversion dot11ToEthernet(std::span<const std::uint8_t> frame);

/**
 * Rahmenart für ethernetToDot11().
 *
 * ITS-G5 schreibt QoS-Data vor (EN 302 663), und so entstehen die Rahmen auch – mit einer
 * Ausnahme: `esp_wifi_80211_tx()` ist laut ESP-IDF auf „beacon/probe request/probe response/action
 * and non-QoS" beschränkt und lehnt QoS-Data ab. Gemessen am 2026-11-09: 0 von 250 QoS-Rahmen
 * gingen über die Luft, 195 von 195 ohne QoS (docs/senden.md).
 *
 * `nonQos` ist deshalb nur für den Sendeweg über den ESP im TX-Testmodus gedacht, wo ohnehin nicht
 * konform gesendet wird – im SRD-Band, unsigniert, ohne gültiges Zertifikat. Ein konformer
 * Empfänger darf solche Rahmen verwerfen; der eigene nimmt beide an, weil dot11ToEthernet() den
 * QoS-Versatz nur rechnet, wenn das Bit steht.
 */
enum class Dot11DataFrame
{
    qos,
    nonQos,
};

/**
 * Gegenrichtung für Tests, Simulation und den Sendeweg, wie ethernet_to_dot11() der MQTT-Brücke:
 * Ethernet-II-Rahmen als 802.11-Datenframe im OCB-Stil (ohne DS-Flags, BSSID Wildcard).
 *
 * @param kind QoS-Data wie in ITS-G5, oder ohne QoS für den Sendeweg über den ESP
 * @return leer, wenn der Rahmen kürzer als ein Ethernet-Kopf ist
 */
std::vector<std::uint8_t> ethernetToDot11(std::span<const std::uint8_t> ethernet, bool withFcs,
                                          Dot11DataFrame kind = Dot11DataFrame::qos);

} // namespace citsbike
