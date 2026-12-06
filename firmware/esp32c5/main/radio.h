// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "esp_err.h"
#include "usb_record.h"
#include <stdbool.h>
#include <stdint.h>

/**
 * Betriebsart des Funks. Umgeschaltet wird zur Laufzeit über den USB-Rückkanal, damit unterwegs
 * zwischen echtem Verkehr und Sendeversuch gewechselt werden kann (docs/senden.md).
 *
 * RADIO_MODE_NORMAL liegt auf dem ITS-Kanal und hört echte Fahrzeuge; dort wird nie gesendet.
 * RADIO_MODE_TX_TEST liegt im SRD-Band, wo das Senden erlaubt ist.
 */
typedef enum {
    RADIO_MODE_NORMAL = 0,
    RADIO_MODE_TX_TEST = 1,
} radio_mode_t;

/**
 * WLAN als reiner Empfänger auf 802.11p: kein STA, kein AP, nur Promiscuous. Datenframes an Broadcast,
 * fehlerfrei empfangen, gehen an usb_link.
 *
 * Startet im Normalmodus. Die Frequenzen beider Modi stehen in der Konfiguration.
 */
esp_err_t radio_start(void);

/**
 * Wechselt die Betriebsart und damit die Frequenz.
 *
 * Der Weg auf die Frequenz richtet sich nach ihr selbst: Kennt der Treiber sie als WLAN-Kanal
 * (5825 MHz ist Kanal 165), geht es direkt; sonst über einen Kanal, den er annimmt, und
 * phy_change_channel. Der ITS-Kanal 5900 MHz liegt außerhalb des Kanalrasters und braucht den
 * Umweg.
 *
 * @return ESP_OK, wenn der Funk danach auf der neuen Frequenz hört
 */
esp_err_t radio_set_mode(radio_mode_t mode);

// Die gerade eingestellte Betriebsart
radio_mode_t radio_mode(void);

// Die Frequenz einer Betriebsart, ohne sie zu wechseln
uint16_t radio_mode_frequency(radio_mode_t mode);

// Die Frequenz, auf der der Funk gerade steht
uint16_t radio_frequency(void);

// Auf 802.11p umgeschaltet und im Empfang
bool radio_ready(void);

// Angenommene Frames seit Start
uint32_t radio_received_frames(void);

/**
 * Setzt die 802.11p-Einstellung erneut – Vorsorge gegen einen tauben Funk, wie er im Labortest
 * einmal bis zum Neustart auftrat (docs/rf-test.md)
 */
void radio_reapply(void);

/**
 * Promiscuous und 802.11p erneut setzen, nachdem am WLAN-Treiber etwas geändert wurde.
 *
 * Wird vom Sendeteil gebraucht: esp_wifi_start() stellt den Kanal zurück, und ohne diesen Aufruf
 * hört der ESP danach auf der falschen Frequenz.
 */
esp_err_t radio_restore_receive(void);

/**
 * Geschätzte Kanalauslastung in Promille über das letzte abgeschlossene Fenster von 100 ms.
 *
 * Die Norm (EN 302 571, 4.2.10) will den Zeitanteil, in dem der Empfangspegel −85 dBm
 * überschreitet. Der ESP meldet nur erfolgreich demodulierte Rahmen, deshalb ist das hier die
 * Summe ihrer Luftzeiten – eine **Untergrenze** der echten Auslastung und kein
 * Konformitätsnachweis (docs/senden.md).
 */
uint16_t radio_channel_busy_permille(void);

/**
 * Zähler für den Status (ohne Firmware-Version und USB)
 */
void radio_diagnostics(usb_status_diagnostics_t* diagnostics);
