// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "cam_state.hpp"
#include <vanetza/asn1/cam.hpp>
#include <cstdint>
#include <string>

namespace citsbike
{

/**
 * Kodiert den eigenen Zustand als CAM nach EN 302 637-2, Release 1.
 *
 * Gegenstück zu decodeCam() in message_decoder.hpp. Der Simulator und der echte Sender
 * benutzen denselben Weg, damit es nur eine Kodierung im Projekt gibt.
 *
 * @param state Was gemeldet wird
 * @param itsTimestampMs Zeit in ITS-Millisekunden seit 2004 (für generationDeltaTime)
 * @return gefüllte Nachricht; der Aufrufer prüft sie mit validate() und kodiert mit encode()
 */
vanetza::asn1::r1::Cam encodeCam(const CamState& state, std::int64_t itsTimestampMs);

/**
 * Kodiert die CAM als UPER-Oktette.
 *
 * @param error nimmt den Grund auf, wenn die Nachricht ungültig ist
 * @return UPER-Oktette, oder leer bei einem Fehler
 */
std::string encodeCamToUper(const CamState& state, std::int64_t itsTimestampMs, std::string& error);

} // namespace citsbike
