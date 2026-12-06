// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

/*
 * Sendeteil der Testfirmware. Liegt bewusst außerhalb von main/, damit check_no_tx.sh die
 * Betriebsfirmware unverändert weiter prüfen kann: Der Quellen-grep läuft über main/, und die
 * Symbolprüfung über das ELF greift ohnehin.
 *
 * Gebaut wird diese Datei nur, wenn CONFIG_PEDALFUNK_TX_ENABLED gesetzt ist – und das lässt sich
 * nur mit einer Frequenz im SRD-Band setzen (siehe Kconfig.projbuild und check_tx_limits.sh).
 *
 * Gesendet wird ausschließlich, was das Smartphone über USB schickt. Der ESP erzeugt nichts von sich aus.
 */

#include "esp_err.h"
#include "usb_record.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * Schaltet den WLAN-Treiber sendefähig und stellt den Empfang wieder her.
 *
 * Danach steht die Sendeleistung auf dem konfigurierten Wert und Senden ist **gesperrt**;
 * freigeben muss es das Smartphone.
 */
esp_err_t radio_tx_start(void);

/**
 * Sendeerlaubnis setzen. Ohne sie wird jeder Auftrag abgelehnt und gezählt.
 */
void radio_tx_set_enabled(bool enabled);

/**
 * Einen Rahmen senden, wenn die Grenzen es zulassen.
 *
 * Geprüft werden Freigabe, Ton, Toff und Duty Cycle (tx_limits.c). Ein abgelehnter Rahmen wird
 * verworfen und gezählt – er geht nicht über die Luft.
 *
 * @param frame roher 802.11-Rahmen ohne FCS, wie ihn das Smartphone schickt
 */
void radio_tx_submit(const uint8_t* frame, size_t length);

/**
 * Sendeteil für den Status
 */
void radio_tx_status(usb_status_transmit_t* status);

#if CONFIG_PEDALFUNK_TX_BAND_MODE_5G
/**
 * Meldet, ob esp_wifi_set_band_mode() fehlgeschlagen ist.
 *
 * Der Aufruf steht in radio_start(), noch vor phy_11p_set – gezählt wird er aber hier, damit der
 * Fehler im Sendeteil des Status erscheint (docs/senden.md).
 *
 * @param error Rückgabewert des Aufrufs; die unteren acht Bit gehen in den Status
 */
void radio_tx_note_band_mode(esp_err_t error);
#endif
