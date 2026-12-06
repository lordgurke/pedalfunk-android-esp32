// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

/*
 * Echte CAM eines Pkw (UPER, ohne GeoNetworking/BTP/Signatur), mitgeschnitten und anonymisiert:
 * Station und Position wurden ersetzt, alle übrigen Felder sind original.
 * Inhalt: ca. 30 km/h, Gaspedal betätigt, Tagfahrlicht, kein Blinker, vorwärts.
 */
namespace citsbike::fixtures
{

inline constexpr const char* realCarCamHex =
    "0202000f4a1204d2405a9e485f0e68630d1ffdec02a9b77436585746019f8302d68a933415a204de104120145980101e043b7e9dd9000030b03203f0"
    "f6c670024581b3dfa0961a8012c0";

} // namespace citsbike::fixtures
