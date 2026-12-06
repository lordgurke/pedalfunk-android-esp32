// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "usb_record.h"
#include "esp_err.h"
#include <stddef.h>
#include <stdint.h>

/**
 * USB-Serial/JTAG (Buchse "USB") als Ausgang: Warteschlange und eine Sende-Task, die kodiert und
 * schreibt. Nichts davon blockiert den Empfang – was nicht passt, wird verworfen und gezählt.
 */
esp_err_t usb_link_start(void);

/**
 * Aus dem Empfangsrückruf des WLAN: kopiert den Frame und stellt ihn an
 */
void usb_link_submit_frame(uint64_t esp_time_us, int8_t rssi_dbm, const uint8_t* frame, size_t length);

/**
 * Stellt den Status vor alle wartenden Frames
 */
void usb_link_submit_status(const usb_status_t* status);

// Verworfen, weil die Warteschlange voll war
uint32_t usb_link_queue_full(void);

// Verworfen, weil USB nicht abgenommen hat (Smartphone liest nicht)
uint32_t usb_link_usb_full(void);

/**
 * Nimmt einen Datensatz, den das Smartphone geschickt hat.
 *
 * Die Gegenrichtung gibt es nur mit dem Sendeteil; ohne ihn wird nichts gelesen. Der Rückruf läuft
 * in der Lese-Task und darf nicht blockieren.
 *
 * @param type Datensatztyp, siehe die USB_RECORD_*-Konstanten
 */
typedef void (*usb_link_record_handler_t)(uint8_t type, const uint8_t* payload, size_t length);

/**
 * Startet die Lese-Task. Ohne Aufruf liest die Firmware nichts vom USB.
 */
esp_err_t usb_link_start_reader(usb_link_record_handler_t handler);

// Datensätze vom Smartphone, die wegen Kodierung oder CRC verworfen wurden
uint32_t usb_link_input_errors(void);
