// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "usb_link.h"
#include "driver/usb_serial_jtag.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

static const char* TAG = "usb";

// Wie lange ein Datensatz auf das USB warten darf, bevor er verworfen wird
#define USB_WRITE_TIMEOUT_MS 20
#define SENDER_STACK_SIZE 4096
#define SENDER_PRIORITY 5
#define READER_STACK_SIZE 4096
// Niedriger als die Sende-Task: Der Strom zum Smartphone ist wichtiger als ein Sendeauftrag
#define READER_PRIORITY 4
// Wie lange die Lese-Task auf Bytes wartet, bevor sie erneut nachsieht
#define USB_READ_TIMEOUT_MS 50

typedef struct {
    uint8_t type;
    uint16_t length;
    uint8_t* payload;
} outgoing_t;

static QueueHandle_t queue;
static atomic_uint_fast32_t queue_full;
static atomic_uint_fast32_t usb_full;
static atomic_uint_fast32_t input_errors;
// Nur in der Sende-Task benutzt
static uint8_t scratch[USB_MAX_RECORD_SIZE];
static uint8_t encoded[USB_MAX_ENCODED_SIZE];
// Nur in der Lese-Task benutzt
static usb_link_record_handler_t record_handler;
static uint8_t input_encoded[USB_MAX_ENCODED_SIZE];
static size_t input_length;
static bool input_overflow;
static uint8_t input_scratch[USB_MAX_ENCODED_SIZE];

static bool write_all(const uint8_t* data, size_t length)
{
    return usb_serial_jtag_write_bytes(data, length, pdMS_TO_TICKS(USB_WRITE_TIMEOUT_MS)) == (int)length;
}

static void sender_task(void* argument)
{
    (void)argument;
    // Trennzeichen vorweg: schließt Bootmeldungen und Reste ab, wie in docs/esp32.md beschrieben
    static const uint8_t delimiter = 0x00;
    bool resync = !write_all(&delimiter, 1);
    for (;;) {
        outgoing_t item;
        if (xQueueReceive(queue, &item, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        const size_t size = usb_encode_record(item.type, item.payload, item.length, scratch, encoded);
        free(item.payload);
        // Nach einem halb geschriebenen Datensatz erst ein Trennzeichen, sonst verdirbt der Rest auch den nächsten
        if (resync && write_all(&delimiter, 1)) {
            resync = false;
        }
        if (size == 0 || resync || !write_all(encoded, size)) {
            atomic_fetch_add(&usb_full, 1);
            resync = true;
        }
    }
}

esp_err_t usb_link_start(void)
{
    usb_serial_jtag_driver_config_t config = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    config.tx_buffer_size = CONFIG_PEDALFUNK_USB_TX_BUFFER;
    esp_err_t error = usb_serial_jtag_driver_install(&config);
    if (error != ESP_OK) {
        return error;
    }
    queue = xQueueCreate(CONFIG_PEDALFUNK_QUEUE_LENGTH, sizeof(outgoing_t));
    if (!queue) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(sender_task, "usb_sender", SENDER_STACK_SIZE, NULL, SENDER_PRIORITY, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "USB-Serial/JTAG bereit, Warteschlange %d", CONFIG_PEDALFUNK_QUEUE_LENGTH);
    return ESP_OK;
}

/**
 * Ein abgeschlossener Abschnitt zwischen zwei Trennzeichen: dekodieren, prüfen, weitergeben
 */
static void finish_input_record(void)
{
    if (input_overflow) {
        input_overflow = false;
        input_length = 0;
        return;
    }
    // Leere Abschnitte (mehrere Trennzeichen hintereinander) sind kein Fehler
    if (input_length == 0) {
        return;
    }
    uint8_t type = 0;
    const uint8_t* payload = NULL;
    size_t payload_length = 0;
    if (usb_decode_record(input_encoded, input_length, input_scratch, &type, &payload, &payload_length)) {
        if (record_handler != NULL) {
            record_handler(type, payload, payload_length);
        }
    } else {
        atomic_fetch_add(&input_errors, 1);
    }
    input_length = 0;
}

static void reader_task(void* argument)
{
    (void)argument;
    uint8_t chunk[256];
    for (;;) {
        const int read = usb_serial_jtag_read_bytes(chunk, sizeof(chunk), pdMS_TO_TICKS(USB_READ_TIMEOUT_MS));
        for (int iFor1 = 0; iFor1 < read; ++iFor1) {
            const uint8_t byte = chunk[iFor1];
            if (byte == 0) {
                finish_input_record();
                continue;
            }
            if (input_overflow) {
                continue;
            }
            if (input_length == sizeof(input_encoded)) {
                // Zu lang: alles bis zum nächsten Trennzeichen verwerfen
                atomic_fetch_add(&input_errors, 1);
                input_overflow = true;
                input_length = 0;
                continue;
            }
            input_encoded[input_length++] = byte;
        }
    }
}

esp_err_t usb_link_start_reader(usb_link_record_handler_t handler)
{
    if (handler == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    record_handler = handler;
    if (xTaskCreate(reader_task, "usb_reader", READER_STACK_SIZE, NULL, READER_PRIORITY, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "Lese-Task bereit");
    return ESP_OK;
}

uint32_t usb_link_input_errors(void)
{
    return (uint32_t)atomic_load(&input_errors);
}

static void submit(uint8_t type, uint8_t* payload, size_t length, bool to_front)
{
    const outgoing_t item = { .type = type, .length = (uint16_t)length, .payload = payload };
    const BaseType_t queued = to_front ? xQueueSendToFront(queue, &item, 0) : xQueueSendToBack(queue, &item, 0);
    if (queued != pdTRUE) {
        free(payload);
        atomic_fetch_add(&queue_full, 1);
    }
}

void usb_link_submit_frame(uint64_t esp_time_us, int8_t rssi_dbm, const uint8_t* frame, size_t length)
{
    if (length > USB_MAX_FRAME_SIZE) {
        return;
    }
    uint8_t* payload = malloc(USB_FRAME_HEADER_SIZE + length);
    if (!payload) {
        atomic_fetch_add(&queue_full, 1);
        return;
    }
    // Die FCS ist in dump_len nicht enthalten
    usb_frame_header(payload, esp_time_us, rssi_dbm, false);
    memcpy(payload + USB_FRAME_HEADER_SIZE, frame, length);
    submit(USB_RECORD_FRAME, payload, USB_FRAME_HEADER_SIZE + length, false);
}

void usb_link_submit_status(const usb_status_t* status)
{
    /*
     * Alle Blöcke in fester Reihenfolge, auch Sendeteil und Betriebsart. Er geht immer mit: Bei einer reinen
     * Empfangsfirmware steht darin capable = 0, und der Leser weiß damit, dass nicht gesendet
     * werden kann. Das ist eindeutiger als ein fehlender Block.
     */
    const size_t size = USB_STATUS_SIZE + USB_STATUS_DIAGNOSTICS_SIZE + USB_STATUS_COMPATIBILITY_SIZE
        + USB_STATUS_TRANSMIT_SIZE + USB_STATUS_MODE_SIZE + USB_STATUS_SEND_ERROR_SIZE + USB_STATUS_TX_DONE_SIZE;
    uint8_t* payload = malloc(size);
    if (!payload) {
        atomic_fetch_add(&queue_full, 1);
        return;
    }
    usb_status_payload(status, payload);
    usb_status_diagnostics(status, payload + USB_STATUS_SIZE);
    usb_status_compatibility(status, payload + USB_STATUS_SIZE + USB_STATUS_DIAGNOSTICS_SIZE);
    usb_status_transmit(status, payload + USB_STATUS_SIZE + USB_STATUS_DIAGNOSTICS_SIZE
                        + USB_STATUS_COMPATIBILITY_SIZE);
    usb_status_mode(status, payload + USB_STATUS_SIZE + USB_STATUS_DIAGNOSTICS_SIZE
                    + USB_STATUS_COMPATIBILITY_SIZE + USB_STATUS_TRANSMIT_SIZE);
    usb_status_send_error(status, payload + USB_STATUS_SIZE + USB_STATUS_DIAGNOSTICS_SIZE
                          + USB_STATUS_COMPATIBILITY_SIZE + USB_STATUS_TRANSMIT_SIZE
                          + USB_STATUS_MODE_SIZE);
    usb_status_tx_done(status, payload + USB_STATUS_SIZE + USB_STATUS_DIAGNOSTICS_SIZE
                       + USB_STATUS_COMPATIBILITY_SIZE + USB_STATUS_TRANSMIT_SIZE + USB_STATUS_MODE_SIZE
                       + USB_STATUS_SEND_ERROR_SIZE);
    submit(USB_RECORD_STATUS, payload, size, true);
}

uint32_t usb_link_queue_full(void)
{
    return (uint32_t)atomic_load(&queue_full);
}

uint32_t usb_link_usb_full(void)
{
    return (uint32_t)atomic_load(&usb_full);
}
