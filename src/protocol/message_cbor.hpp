// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "cbor.hpp"
#include "ego_report.hpp"
#include "event_generator.hpp"
#include "map_order.hpp"
#include "message_json.hpp"
#include "situation_tracker.hpp"
#include <optional>
#include <span>
#include <variant>

namespace citsbike
{

/*
 * Kompaktes BLE-Protokoll (CBOR, Integer-Schlüssel, skalierte Integer).
 * Gegenstück: Android-App. Änderungen hier immer dort nachziehen.
 *
 * Jede Nachricht ist eine Map, Schlüssel 0 = Nachrichtentyp.
 * Skalierungen: Winkel in 1/10 Grad, Distanz in 1/10 m, Zeit in 1/10 s,
 * Geschwindigkeit in cm/s, Position in 1e-7 Grad.
 *
 * status (1):   1 version, 2 egoSource, 3 egoFix,
 *               4 stats[frames, cam, denm, undecodable, routerDrops, suppressedTx, egoRejected, spatem, mapem],
 *               5 radioUp (false: Funk-Interface fehlt),
 *               6 features (Bitmaske; Bit 0: ego versteht yawRate/headingTrusted, Bit 1: config wird verstanden,
 *                 Bit 2: ego versteht simulated, Bit 3: Kreuzungssicht per config bestellbar,
 *                 Bit 4: Karten-Bestellung (maps) wird angenommen),
 *               7 role (Rolle, nach der die Ampeln ausgewählt werden),
 *               8 simulation (1: ein Szenario des Simulators läuft oder das Smartphone liefert eine fest
 *                 eingestellte Position; fehlt sonst),
 *               9 maps (geladene Regionskarten als Text ohne ".cbrm", z.B. "DE-NW-5ca3a173d3796543"; fehlt ohne),
 *               10 espFirmware[major, minor, patch, protokollVersion, minAppVersionCode] (Firmware des ESP32
 *                 am USB; fehlt ohne gemeldeten Status, der fünfte Wert fehlt bei Firmware vor 0.3),
 *               11 espTransmitCapable (1: Der ESP ist zum Senden gebaut; fehlt sonst – auch bei
 *                 Firmware vor 0.5. Ohne das darf der Client das Senden nicht anbieten.)
 * event (2):    1 kind, 2 level, 3 stationId, 4 stationType, 5 sequenceNumber, 6 causeCode,
 *               7 distance, 8 timeToConflict, 9 sector, 10 relativeSector,
 *               11 clock (Richtung als Uhrzeit 1..12, nur relativ zur Fahrtrichtung),
 *               12 junction (1: an der nächsten Einmündung, 2: an der nächsten Kreuzung; fehlt sonst),
 *               13 yielding (1: Fahrzeug bremst für das Rad – Hinweis statt Warnung; fehlt sonst),
 *               nur kind 7 (signalChange, Ampel der eigenen Zufahrt wechselt gleich):
 *               14 to (1: Grün, 2: Rot), 15 maneuvers (Bit 0 geradeaus, 1 links, 2 rechts; fehlt = alle),
 *               16 seconds (1/10 s)
 *               nur kind 8 (crossing, eigene Ampel ist auf Grün gesprungen und auf dem eigenen Weg hat noch jemand Grün):
 *               15 maneuvers (wie oben; fehlt = auf allen Fahrtrichtungen), 17 who (Bit 0: Fußgänger)
 * situation (3): 1 level, 2 ego{1 fix, 2 moving, 3 speed, 4 heading, 5 lat, 6 lon (nur mit Fix)},
 *               3 objects[{1 id, 2 stationType, 3 distance, 4 bearing, 5 relativeBearing, 6 speed, 7 heading,
 *                          8 level, 9 timeToConflict, 10 lightBar, 11 siren,
 *                          12 flags (fehlt bei 0), 13 acceleration (1/10 m/s², fehlt wenn unbekannt),
 *                          14 path[east, north, east, north, …] (1/10 m ab der Position des Fahrzeugs, erster
 *                            Punkt also 0/0; der von der Karte vorhergesagte Weg, den die Bewertung benutzt hat.
 *                            Nur bei level > 0 und nur, wenn die Karte den Weg kennt – fehlt sonst)}],
 *               4 hazards[{1 stationId, 2 causeCode, 3 distance, 4 bearing, 5 relativeBearing}],
 *               5 trafficLight{1 stationId, 2 distance,
 *                              3 signals[[maneuver, phase, remaining?, minimum?, pedestrians?], …],
 *                              4 crosswalk (1: Fußgängerfurt, fehlt bei einer Zufahrt)}
 *                 – fehlt ohne Ampel voraus; remaining (1/10 s) nur wenn die Anlage Restzeiten sendet,
 *                 minimum = 1 nur wenn remaining lediglich das früheste Ende ist;
 *                 pedestrians = 1, wenn auf diesem Weg eine Furt mit Fußgänger-Grün gekreuzt wird
 *                 (dann ist remaining -1, falls es keine Restzeit gibt)
 *               6 junction{1 geometryVersion (passt zur zuletzt gesendeten junction-Nachricht),
 *                          2 phases[phase] (je Element und Fahrtrichtung eine, in der Reihenfolge der Geometrie),
 *                          3 own[Index] (Elemente der eigenen Zufahrt bzw. Furt; fehlt, wenn keines)}
 *               – nur, wenn die App die Kreuzungssicht bestellt hat (config)
 * junction (4): Geometrie der nächsten Kreuzung, über dieselbe Characteristic wie situation. Kommt bei neuer
 *               Kreuzung oder Geometrie und zur Sicherheit alle 10 s.
 *               1 stationId, 2 geometryVersion, 3 lat, 4 lon (Referenzpunkt),
 *               5 elements[[kind, maneuvers[maneuver], points[east, north, east, north, …]]]
 *                 points in 1/10 m ab dem Referenzpunkt. Zufahrt: erster Punkt an der Haltlinie, je maneuver ein
 *                 Signal. Furt: von Bordstein zu Bordstein, ein Signal.
 * ego (16, App -> Pi): 1 lat, 2 lon, 3 speed, 4 heading, 5 accuracy, 6 ageMs,
 *               7 yawRate (1/10 °/s, positiv = nach links), 8 headingTrusted (1: Kurs gilt auch im Stand),
 *               9 simulated (1: fest eingestellte Position zum Testen, hat Vorrang vor dem GNSS am Pi; fehlt sonst)
 * config (17, App -> Pi, über dieselbe Characteristic wie ego): 1 role,
 *               2 junction (1: Kreuzungssicht mitschicken, 0: nicht; fehlt = keine Änderung)
 * maps (18, App -> Pi, über dieselbe Characteristic wie ego): Karten-Bestellung, ersetzt die vorige.
 *               1 regions[[id (Text, "DE-NW"), size (Byte), sha256 (Text, 64 Hex-Zeichen)]]
 *               Der Pi holt die Dateien selbst vom Kartenserver und löscht Regionen, die nicht mehr genannt sind.
 *
 * Fehlende optionale Werte werden weggelassen (nicht als null gesendet).
 *
 * Aufzählungen als Integer:
 *   egoSource:   0 none, 1 gpsd, 2 phone, 3 static
 *   level:       0 none, 1 caution, 2 danger
 *   kind:        0 warning-start, 1 warning-update, 2 warning-end, 3 emergency-start,
 *                4 emergency-end, 5 hazard-start, 6 hazard-end, 7 signal-change, 8 crossing
 *   stationType: ETSI StationType (0 unknown … 15 roadSideUnit)
 *   flags:       Bit 0 brake, 1 gas, 2 reversing, 3 indicatorLeft, 4 indicatorRight, 5 yielding
 *   role:        0 cyclist, 1 car, 2 pedestrian
 *   element kind: 0 motor, 1 cycle, 2 other, 3 crosswalk
 *   maneuver:    0 straight, 1 left, 2 right
 *   phase:       MovementPhaseState (0 unavailable, 1 dark, 2 flashing-red, 3 red, 4 red-amber,
 *                5 green-permissive, 6 green, 7 amber-permissive, 8 amber, 9 flashing-amber)
 *
 * Neue Felder kommen hinten dran bzw. als neue Schlüssel; Empfänger ignorieren Unbekanntes.
 */
namespace cborprotocol
{

// Bitmaske in status.features
constexpr std::int64_t featureEgoExtensions = 1 << 0;
constexpr std::int64_t featureClientConfig = 1 << 1;
constexpr std::int64_t featureEgoSimulated = 1 << 2;
constexpr std::int64_t featureJunction = 1 << 3;
constexpr std::int64_t featureMapOrder = 1 << 4;
/*
 * Die Engine kann eigene CAMs erzeugen und erwartet, dass die App espWrite-Nachrichten an den ESP
 * durchschiebt. Ohne dieses Bit darf die App das Senden nicht anbieten.
 */
constexpr std::int64_t featureTransmit = 1 << 5;

// Bitmaske in event.who (kind crossing)
constexpr std::int64_t crossingPedestrians = 1 << 0;

enum MessageType : std::int64_t
{
    status = 1,
    event = 2,
    situation = 3,
    junction = 4,
    /*
     * Bytes, die die App unverändert an den ESP schreiben soll – fertige Datensätze des
     * USB-Protokolls (docs/esp32.md). Die App ist dabei nur der Draht: Alles Protokollwissen
     * bleibt hier, wie in der Gegenrichtung auch.
     */
    espWrite = 5,
    ego = 16,
    config = 17,
    maps = 18,
};

} // namespace cborprotocol

cbor::Bytes statusToCbor(const ReceiverStatus& status);

/**
 * Bytes für den ESP (type espWrite): Schlüssel 1 trägt sie als Byte-String
 */
cbor::Bytes espWriteToCbor(std::span<const std::uint8_t> bytes);
cbor::Bytes eventToCbor(const SituationEvent& event);
/**
 * @param withJunction false: Signale der Kreuzungssicht weglassen (App hat sie nicht bestellt)
 */
cbor::Bytes situationToCbor(const SituationSnapshot& snapshot, bool withJunction = true);

/**
 * Geometrie der Kreuzungssicht (type junction). Die Signale dazu stehen im Lagebild.
 */
cbor::Bytes junctionToCbor(const JunctionReport& junction);

/**
 * Dekodiert eine ego-Nachricht der App. Wertebereiche prüft validateEgoReport().
 * @return nullopt bei Format-/Typfehlern
 */
std::optional<EgoReport> parseEgoCbor(std::span<const std::uint8_t> message);

using ClientCborMessage = std::variant<EgoReport, ClientConfig, MapOrder>;

/**
 * Dekodiert eine Nachricht der App (ego, config oder maps).
 * @return nullopt bei Format-/Typfehlern oder unbekanntem Nachrichtentyp
 */
std::optional<ClientCborMessage> parseClientCbor(std::span<const std::uint8_t> message);

} // namespace citsbike
