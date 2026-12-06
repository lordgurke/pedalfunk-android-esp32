// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

namespace citsbike::ble
{

/*
 * GATT-Dienst von its-rx (eigene 128-Bit-UUIDs). Gegenstück: Android-App.
 *
 *   event      Indicate               Lageänderungen (CBOR, fragmentiert)
 *   situation  Notify                 Lagebild, nur solange abonniert (CBOR, fragmentiert)
 *   status     Read, Notify           Zustand/Lebenszeichen (CBOR, beim Notify fragmentiert, beim Read am Stück)
 *   ego        Write without response Smartphone-Position (CBOR, fragmentiert)
 *   auth       Read, Write            Read: 16-Byte-Challenge, Write: HMAC-SHA256(PSK, Challenge)
 *
 * Alle Zugriffe erfordern eine verschlüsselte (gekoppelte) Verbindung; alles außer
 * auth zusätzlich eine erfolgreiche Challenge-Response-Anmeldung.
 */
constexpr const char* serviceUuid = "76040100-5e24-48c6-9608-7e8b6c1628bf";
constexpr const char* eventUuid = "76040101-5e24-48c6-9608-7e8b6c1628bf";
constexpr const char* situationUuid = "76040102-5e24-48c6-9608-7e8b6c1628bf";
constexpr const char* statusUuid = "76040103-5e24-48c6-9608-7e8b6c1628bf";
constexpr const char* egoUuid = "76040104-5e24-48c6-9608-7e8b6c1628bf";
constexpr const char* authUuid = "76040105-5e24-48c6-9608-7e8b6c1628bf";

} // namespace citsbike::ble
