// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

/*
 * CAM eines Rades, wie Pedalfunk sie selbst erzeugt (UPER, ohne GeoNetworking/BTP/Signatur).
 * Erzeugt von cam_encoder, nicht mitgeschnitten – es gibt bisher keine echte Quelle dafür.
 *
 * Inhalt: stationType cyclist, 1,8 x 0,7 m, 18 km/h mit Kurs 305,9 Grad, Positionsgüte 4 m,
 * Kursgüte 5 Grad, Geschwindigkeitsgüte 0,5 m/s, Drehrate 0, generationDeltaTime 0xABCD.
 * Die stationID ist ein Beispiel-Pseudonym; im Betrieb ist sie je Sitzung zufällig.
 *
 * Nachziehen, wenn sich die Kodierung ändert:
 *   citsbike-tests --gtest_also_run_disabled_tests --gtest_filter='*PrintCyclistFixture'
 * Die Parameter stehen in demselben Test (cam_encoder_test.cpp).
 */
namespace citsbike::fixtures
{

inline constexpr const char* cyclistCamHex =
    "020250eda1fcabcd002a86489acdf1b05ec320320001b7743e00bf3620fa310110350737fee1fff8c0";

} // namespace citsbike::fixtures
