// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "observations.hpp"
#include "traffic_light.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>

namespace citsbike
{

/**
 * Message-IDs aus dem ItsPduHeader (identisch in r1 und r2)
 */
enum class ItsMessageId : int
{
    denm = 1,
    cam = 2,
    spatem = 4,
    mapem = 5,
    vam = 16,
};

struct ItsPduHeaderPeek
{
    int protocolVersion = 0;
    int messageId = 0;
};

/**
 * Liest die ersten beiden UPER-Bytes des ItsPduHeader, ohne zu dekodieren
 */
std::optional<ItsPduHeaderPeek> peekItsPduHeader(const std::uint8_t* data, std::size_t size);

/**
 * Dekodiert eine CAM (EN 302 637-2 v1.4.1 bzw. TS 103 900 v2.x)
 *
 * @return nullopt bei Dekodierfehler oder ungültiger Position
 */
std::optional<CamObservation> decodeCam(const std::uint8_t* data, std::size_t size);

/**
 * Dekodiert eine DENM (EN 302 637-3 v1.3.1 bzw. TS 103 831 v2.x)
 *
 * @return nullopt bei Dekodierfehler oder ungültiger Position
 */
std::optional<DenmObservation> decodeDenm(const std::uint8_t* data, std::size_t size);

/**
 * Dekodiert eine SPATEM (TS 103 301, SAE-J2735-Strukturen): aktueller Zustand je Signalgruppe,
 * dazu die Restzeit, wenn die Anlage sie samt eigenem Zeitstempel (moy, timeStamp) mitsendet.
 *
 * @return nullopt bei Dekodierfehler
 */
std::optional<SpatObservation> decodeSpatem(const std::uint8_t* data, std::size_t size);

/**
 * Dekodiert eine MAPEM (TS 103 301): Zufahrts-Fahrstreifen für Kfz und Rad sowie Fußgängerfurten,
 * jeweils mit ihren Signalgruppen. Ausfahrten und Kreuzungen ohne gültigen Referenzpunkt werden übergangen.
 *
 * @return nullopt bei Dekodierfehler
 */
std::optional<MapObservation> decodeMapem(const std::uint8_t* data, std::size_t size);

} // namespace citsbike
