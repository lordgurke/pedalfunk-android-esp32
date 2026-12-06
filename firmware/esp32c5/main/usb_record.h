// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

/*
 * USB-Protokoll Version 1 (docs/esp32.md): Datensätze aus Typ, Nutzlast und CRC-32 (LE), einzeln
 * COBS-kodiert und mit 0x00 abgeschlossen. Reines C ohne ESP-IDF, damit die gtest-Suite es gegen
 * dieselben Testvektoren prüfen kann wie its-rx und esp-sim.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define USB_PROTOCOL_VERSION 1
#define USB_RECORD_FRAME 0x01
#define USB_RECORD_STATUS 0x02
/*
 * Ab 0x80 läuft es in die andere Richtung, vom Smartphone zum ESP: ein roher 802.11-Rahmen zum Senden,
 * ohne Kopf. Die FCS ergänzt der Funk selbst.
 */
#define USB_RECORD_TX_FRAME 0x81
// Ein Byte: 1 gibt das Senden frei, 0 sperrt es. Nach dem Start ist es gesperrt.
#define USB_RECORD_TX_CONTROL 0x82
/*
 * Ein Byte: 0 schaltet in den Normalbetrieb auf dem ITS-Kanal, 1 in den TX-Testmodus im SRD-Band
 * (docs/senden.md). Nach dem Start läuft der Normalbetrieb.
 *
 * Im TX-Testmodus gibt eine Sendefirmware das Senden gleich mit frei – der Modus *ist* der
 * Schalter. Eine reine Empfangsfirmware wechselt nur die Frequenz; was sie kann, steht im
 * Modusblock des Status.
 */
#define USB_RECORD_MODE 0x83

// Kopf eines Frames: ESP-Zeit (u64), RSSI (i8), Flags (u8)
#define USB_FRAME_HEADER_SIZE 10
#define USB_STATUS_SIZE 27
// Angehängte Diagnosezähler (ab Firmware 0.2), Protokoll bleibt Version 1
#define USB_STATUS_DIAGNOSTICS_SIZE 20
// Angehängte Verträglichkeitsangabe (ab Firmware 0.3), Protokoll bleibt Version 1
#define USB_STATUS_COMPATIBILITY_SIZE 4
// Angehängter Sendeteil (ab Firmware 0.5), Protokoll bleibt Version 1
#define USB_STATUS_TRANSMIT_SIZE 32
// Angehängte Betriebsart (ab Firmware 0.6), Protokoll bleibt Version 1
#define USB_STATUS_MODE_SIZE 6
// Angehängte Sendefehler (ab Firmware 0.6.1), Protokoll bleibt Version 1
#define USB_STATUS_SEND_ERROR_SIZE 4
// Angehängte Sendebestätigungen (ab Firmware 0.6.2), Protokoll bleibt Version 1
#define USB_STATUS_TX_DONE_SIZE 8
// Die Firmware kann die Betriebsart zur Laufzeit wechseln
#define USB_MODE_FLAG_SWITCHABLE 0x01
// Im TX-Testmodus kann sie auch senden
#define USB_MODE_FLAG_CAN_TRANSMIT 0x02
#define USB_MAX_FRAME_SIZE 2400
#define USB_MAX_RECORD_SIZE (1 + USB_FRAME_HEADER_SIZE + USB_MAX_FRAME_SIZE + 4)
// Je 254 Byte ein Codebyte von COBS, dazu das abschließende 0x00
#define USB_MAX_ENCODED_SIZE (USB_MAX_RECORD_SIZE + USB_MAX_RECORD_SIZE / 254 + 2)

/**
 * Was der Funk sieht – unterscheidet "taub" von "niemand sendet"
 */
typedef struct {
    // Alle Datenframes, die der Funk meldet, vor jeder Prüfung
    uint32_t frames_seen;
    // Davon gestört empfangen (rx_state != 0)
    uint32_t rx_errors;
    // Fehlerfrei, aber nicht an Broadcast
    uint32_t not_broadcast;
    // Zu kurz oder zu lang
    uint32_t bad_length;
    // Wie oft die 802.11p-Einstellung erneut gesetzt wurde
    uint32_t phy_reapplied;
} usb_status_diagnostics_t;

/**
 * Was der Sendeteil tut. Die Ablehnungszähler sind der Beleg, dass die Grenzen hier greifen
 * und nicht bloß im Smartphone: Was gezählt wird, ist nicht über die Luft gegangen.
 */
typedef struct {
    // Diese Firmware ist überhaupt zum Senden gebaut
    bool capable;
    // Senden ist gerade freigegeben
    bool enabled;
    // Geschätzte Kanalauslastung in Promille (0..1000); eine Schätzung, kein Konformitätsnachweis
    uint16_t channel_busy_permille;
    uint32_t frames_sent;
    // Der Treiber hat die Sendeanforderung abgelehnt
    uint32_t send_errors;
    uint32_t rejected_disabled;
    // Der Mindestabstand (Toff) war noch nicht um
    uint32_t rejected_too_soon;
    // Der Duty Cycle wäre überschritten worden
    uint32_t rejected_duty_cycle;
    // Der Rahmen war zu lang (Ton über der Grenze)
    uint32_t rejected_length;
    /*
     * Was der Treiber bei der Bandumstellung angenommen hat (docs/senden.md). Ohne diese Angaben
     * war nicht zu unterscheiden, ob er den Wunsch ablehnt oder annimmt und der Sender aus einem
     * anderen Grund schweigt – UART0 ist am Board nicht herausgeführt.
     *
     * band_mode: 1 = nur 2,4 GHz, 2 = nur 5 GHz, 3 = gemischt, 0 = nicht abgefragt.
     * band_protocol: Bitmaske wie WIFI_PROTOCOL_11A (0x10) und so weiter.
     * band_errors: Bit 0 Bandmodus, Bit 1 Protokoll, Bit 2 Bandbreite abgelehnt.
     */
    uint8_t band_mode;
    uint8_t band_protocol;
    uint8_t band_errors;
    /*
     * Die unteren acht Bit von esp_err_t des abgelehnten Aufrufs – mehr Platz ist im Block nicht,
     * und sie genügen: ESP_ERR_INVALID_STATE (0x103) wird zu 0x03, ESP_ERR_NOT_SUPPORTED (0x106)
     * zu 0x06, ESP_ERR_INVALID_ARG (0x102) zu 0x02.
     */
    uint8_t band_error_code;
    /*
     * esp_err_t des ersten und des letzten Rahmens, den der Treiber abgelehnt hat, 0 = keiner. Geht in
     * einem eigenen Block hinter der Betriebsart raus (USB_STATUS_SEND_ERROR_SIZE), weil der
     * Sendeteil voll ist. Die unteren 16 Bit genügen: Die WLAN-Fehler liegen ab ESP_ERR_WIFI_BASE
     * 0x3000, die allgemeinen darunter.
     *
     * Der erste sagt, warum es losging, der letzte, was gerade los ist.
     */
    uint16_t first_send_error;
    uint16_t last_send_error;
    /*
     * Was der Treiber nach dem Sendeversuch zurückmeldet (Rückruf des Treibers je Rahmen). frames_sent
     * zählt nur, dass er den Rahmen angenommen hat; erst hier steht, ob die MAC ihn als gesendet
     * führt oder aufgegeben hat. Damit lässt sich "die MAC sendet nicht" von "die MAC sendet, aber
     * es kommt keine HF" trennen (docs/senden.md). Eigener Block hinter den Sendefehlern
     * (USB_STATUS_TX_DONE_SIZE).
     */
    uint32_t tx_done_success;
    uint32_t tx_done_failed;
} usb_status_transmit_t;

/**
 * Welche Betriebsart der Funk gerade fährt und was die Firmware davon kann.
 *
 * Die Frequenzen gehen mit, damit die App sie anzeigen kann, ohne sie zu kennen – sie stehen in
 * der Firmware-Konfiguration und dürfen sich dort ändern, ohne die App anzufassen.
 */
typedef struct {
    // 0 = Normalbetrieb auf dem ITS-Kanal, 1 = TX-Testmodus im SRD-Band
    uint8_t mode;
    // USB_MODE_FLAG_SWITCHABLE und USB_MODE_FLAG_CAN_TRANSMIT
    uint8_t flags;
    uint16_t normal_mhz;
    uint16_t test_mhz;
} usb_status_mode_t;

typedef struct {
    uint8_t firmware_major;
    uint8_t firmware_minor;
    uint8_t firmware_patch;
    // Kleinster versionCode der App, der mit dieser Firmware zusammenarbeitet (version.h)
    uint32_t min_app_version_code;
    uint16_t channel_mhz;
    // Funk auf 802.11p umgeschaltet und im Empfang
    bool radio_ready;
    uint32_t received_frames;
    uint32_t queue_full;
    uint32_t usb_full;
    uint64_t esp_time_us;
    usb_status_diagnostics_t diagnostics;
    usb_status_transmit_t transmit;
    usb_status_mode_t mode;
} usb_status_t;

/**
 * CRC-32 wie IEEE 802.3 und zlib
 */
uint32_t usb_crc32(const uint8_t* data, size_t length);

/**
 * COBS ohne abschließendes 0x00
 *
 * @param output mindestens length + length / 254 + 1 Byte
 * @return Länge der Kodierung
 */
size_t usb_cobs_encode(const uint8_t* data, size_t length, uint8_t* output);

/**
 * Kopf eines Frame-Datensatzes (USB_FRAME_HEADER_SIZE Byte)
 */
void usb_frame_header(uint8_t* header, uint64_t esp_time_us, int8_t rssi_dbm, bool has_fcs);

/**
 * Nutzlast eines Status (USB_STATUS_SIZE Byte)
 */
void usb_status_payload(const usb_status_t* status, uint8_t* payload);

/**
 * Angehängter Modusblock (USB_STATUS_MODE_SIZE Byte)
 */
void usb_status_mode(const usb_status_t* status, uint8_t* payload);

/**
 * Diagnosezähler, angehängt hinter die Nutzlast des Status (USB_STATUS_DIAGNOSTICS_SIZE Byte)
 */
void usb_status_diagnostics(const usb_status_t* status, uint8_t* payload);

/**
 * Verträglichkeitsangabe, angehängt hinter die Diagnosezähler (USB_STATUS_COMPATIBILITY_SIZE Byte)
 */
void usb_status_compatibility(const usb_status_t* status, uint8_t* payload);

/**
 * Sendeteil, angehängt hinter die Verträglichkeitsangabe (USB_STATUS_TRANSMIT_SIZE Byte)
 */
void usb_status_transmit(const usb_status_t* status, uint8_t* payload);

/**
 * Sendefehler, angehängt hinter die Betriebsart (USB_STATUS_SEND_ERROR_SIZE Byte)
 */
void usb_status_send_error(const usb_status_t* status, uint8_t* payload);

/**
 * Sendebestätigungen, angehängt hinter die Sendefehler (USB_STATUS_TX_DONE_SIZE Byte)
 */
void usb_status_tx_done(const usb_status_t* status, uint8_t* payload);

/**
 * COBS zurück, ohne abschließendes 0x00
 *
 * @param output mindestens `length` Byte
 * @param decoded nimmt die Länge der Ausgabe auf
 * @return true bei gültiger Kodierung
 */
bool usb_cobs_decode(const uint8_t* encoded, size_t length, uint8_t* output, size_t* decoded);

/**
 * Zerlegt einen Datensatz von der Leitung: COBS zurück, CRC prüfen, Typ und Nutzlast liefern.
 *
 * @param encoded ein Abschnitt zwischen zwei 0x00, ohne diese
 * @param scratch für den dekodierten Datensatz, mindestens `length` Byte
 * @param type nimmt den Typ auf
 * @param payload zeigt danach in `scratch`
 * @param payload_length nimmt die Länge der Nutzlast auf
 * @return true wenn Kodierung und CRC stimmen
 */
bool usb_decode_record(const uint8_t* encoded, size_t length, uint8_t* scratch, uint8_t* type,
                       const uint8_t** payload, size_t* payload_length);

/**
 * Datensatz für die Leitung: COBS(Typ | Nutzlast | CRC-32) und 0x00
 *
 * @param scratch für den unkodierten Datensatz, mindestens length + 5 Byte
 * @param output mindestens USB_MAX_ENCODED_SIZE Byte
 * @return Länge auf der Leitung, 0 bei zu langer Nutzlast
 */
size_t usb_encode_record(uint8_t type, const uint8_t* payload, size_t length, uint8_t* scratch, uint8_t* output);

#ifdef __cplusplus
}
#endif
