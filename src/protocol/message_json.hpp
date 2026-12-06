// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "ego_report.hpp"
#include "event_generator.hpp"
#include "receiver_statistics.hpp"
#include "situation_tracker.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace citsbike
{

constexpr int protocolVersion = 2;

/**
 * Was der ESP32-Empfänger über sich meldet (docs/esp32.md, Typ 0x02), weitergegeben an den Client.
 * Fehlt, solange sich kein ESP gemeldet hat – oder wenn der Empfänger keiner ist (Funkkarte am Pi).
 */
struct EspFirmware
{
    std::uint8_t major = 0;
    std::uint8_t minor = 0;
    std::uint8_t patch = 0;
    std::uint8_t protocolVersion = 0;
    // Kleinster versionCode der App, der zu dieser Firmware passt; nullopt bei Firmware vor 0.3
    std::optional<std::uint32_t> minimumAppVersionCode;
    /*
     * Dieser ESP ist zum Senden gebaut (docs/senden.md). Eine Betriebsfirmware ist es nicht, und
     * eine Firmware vor 0.5 meldet dazu nichts – dann gilt sie als reine Empfangsfirmware.
     * Ohne das darf der Client das Senden nicht anbieten: Einschalten hätte keine Wirkung.
     */
    bool transmitCapable = false;
    /*
     * Betriebsart (docs/senden.md): Diese Firmware kann zur Laufzeit zwischen dem ITS-Kanal und
     * dem TX-Testmodus im SRD-Band umschalten, und sie läuft gerade im Testmodus. Eine Firmware
     * vor 0.6 meldet dazu nichts – dann bleibt es bei der gebauten Frequenz.
     *
     * Die Frequenzen gehen mit, damit der Client sie anzeigen kann, ohne sie zu kennen.
     */
    bool modeSwitchable = false;
    bool txTestMode = false;
    std::uint16_t normalMhz = 0;
    std::uint16_t testMhz = 0;

    bool operator==(const EspFirmware&) const = default;
};

struct ReceiverStatus
{
    EgoSourceKind egoSource = EgoSourceKind::none;
    bool egoFix = false;
    // false: Funk-Interface fehlt (Karte nicht gesteckt o.ä.) – es kann nichts empfangen werden
    bool radioUp = true;
    ReceiverStatistics statistics;
    // Als was der Nutzer unterwegs ist (bestimmt die Ampelauswahl); vom Client per "config" einstellbar
    RoadUserRole role = RoadUserRole::cyclist;
    // Ein Szenario des Simulators läuft: Position und Fahrzeuge sind nicht echt
    bool simulation = false;
    // its-rx nimmt Karten-Bestellungen an (ein Lade-Dienst ist eingerichtet)
    bool mapOrderSupported = false;
    /*
     * Die Engine kann eigene CAMs erzeugen und erwartet, dass der Client espWrite-Nachrichten an
     * den ESP durchschiebt (docs/senden.md). Ohne das darf der Client das Senden nicht anbieten.
     */
    bool transmitSupported = false;
    // Geladene Regionskarten, Namen ohne ".cbrm" ("DE-NW-5ca3a173d3796543"), sortiert
    std::vector<std::string> loadedMaps;
    // Firmware des ESP32 am USB; fehlt ohne gemeldeten Status
    std::optional<EspFirmware> espFirmware;
};

/**
 * Lagebild (type "situation", Format wie Protokoll v1 – src/public/app.js)
 */
std::string situationToJson(const SituationSnapshot& snapshot, const ReceiverStatistics& statistics);

/**
 * Lageänderung (type "event")
 */
std::string eventToJson(const SituationEvent& event);

/**
 * Lebenszeichen/Zustand (type "status")
 */
std::string statusToJson(const ReceiverStatus& status);

/**
 * Begrüßung beim Verbinden (type "hello")
 */
std::string helloToJson(const ReceiverStatus& status);

struct SubscribeRequest
{
    bool live = true;
};

struct ClientMessageError
{
    std::string reason;
};

/**
 * Einstellungen des Clients für die Bewertung auf dem Pi
 */
struct ClientConfig
{
    RoadUserRole role = RoadUserRole::cyclist;
    // Kreuzungssicht über BLE mitschicken (kostet Bandbreite); nullopt = keine Angabe, es bleibt wie es ist.
    // Der lokale WebSocket bekommt sie immer.
    std::optional<bool> junctionView = std::nullopt;
    /*
     * TX-Testmodus (docs/senden.md): Der Funk geht auf die Testfrequenz im SRD-Band, und eigene
     * CAMs werden gesendet. Das ist ein Schalter für beides – auf dem ITS-Kanal des Normalbetriebs
     * darf ohne Zulassung nicht gesendet werden, und im SRD-Band hört man keine echten Fahrzeuge.
     *
     * nullopt = keine Angabe, es bleibt wie es ist; nach dem Start läuft der Normalbetrieb. Eine
     * reine Empfangsfirmware wechselt nur die Frequenz und sendet nichts.
     */
    std::optional<bool> transmit = std::nullopt;
};

/**
 * Kopplungsverwaltung von der Anzeige am Pi (nur WebSocket, nur lokale Verbindungen)
 */
struct PairingRequest
{
    enum class Action
    {
        open,
        forget,
    };

    Action action = Action::open;
};

/**
 * Zustand der Bluetooth-Kopplung für die Anzeige am Pi
 */
struct PairingState
{
    std::size_t bondedDevices = 0;
    std::size_t connectedDevices = 0;
    // Restzeit des Kopplungsfensters, 0 = geschlossen
    unsigned openSeconds = 0;

    bool operator==(const PairingState&) const = default;
};

std::string pairingToJson(const PairingState& state);

/**
 * Szenario des Simulators starten oder anhalten (nur WebSocket, nur lokale Verbindungen)
 */
struct SimulationRequest
{
    enum class Action
    {
        start,
        stop,
    };

    Action action = Action::stop;
    // Nur bei start; Zeichenvorrat ist geprüft (Buchstaben, Ziffern, "-", "_")
    std::string id;
};

using ClientMessage = std::variant<EgoReport, SubscribeRequest, ClientConfig, PairingRequest, SimulationRequest, ClientMessageError>;

/**
 * Parst eine Client-Nachricht ("ego", "subscribe", "config", "pairing" oder "simulation").
 * Wertebereiche von "ego" prüft validateEgoReport() – hier nur Syntax/Typen.
 */
ClientMessage parseClientMessage(std::string_view text);

} // namespace citsbike
