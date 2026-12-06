// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

/*
 * Pedalfunk-Empfänger auf dem ESP32-C5 (docs/esp32.md): empfängt ITS-G5 auf 5,9 GHz und reicht die rohen
 * 802.11-Frames über USB-Serial/JTAG weiter. Dekodiert wird beim Empfänger des Stroms (App, its-rx).
 *
 * Die Betriebsfirmware sendet nie etwas über Funk; check_no_tx.sh prüft bei jedem Bau, dass keine
 * Sendefunktion gelinkt ist. Vom USB liest sie nur den Wechsel der Betriebsart (Typ 0x83) – damit
 * unterwegs zwischen dem ITS-Kanal und dem TX-Testmodus im SRD-Band gewechselt werden kann. Die
 * Sendebefehle sind dort nicht übersetzt.
 *
 * Nur mit CONFIG_PEDALFUNK_TX_ENABLED kommt der Sendeteil aus firmware/esp32c5/tx hinzu, und
 * gesendet wird auch dann ausschließlich im TX-Testmodus auf einer Frequenz im SRD-Band
 * (docs/senden.md).
 */

#include "led.h"
#include "radio.h"
#include "usb_link.h"
#include "version.h"
#if CONFIG_PEDALFUNK_TX_ENABLED
#include "radio_tx.h"
#endif
#if CONFIG_PEDALFUNK_TX_DIAGNOSE_RFTEST
#include "rf_test.h"
#endif
#if CONFIG_PEDALFUNK_TONE_TEST
#include "tone_test.h"
#endif
#include "esp_event.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

static const char* TAG = "pedalfunk";

#define STATUS_INTERVAL_MS 1000
#define STATUS_STACK_SIZE 3072
#define STATUS_PRIORITY 4

/**
 * Wechselt die Betriebsart und zieht den Sendeteil mit.
 *
 * Die Reihenfolge ist Absicht: Beim Weg in den Normalbetrieb wird zuerst das Senden gesperrt und
 * dann umgeschaltet, beim Weg in den Testmodus zuerst umgeschaltet und dann freigegeben. So liegt
 * der Funk nie mit offener Sendeerlaubnis auf dem ITS-Kanal.
 *
 * Im TX-Testmodus gibt eine Sendefirmware das Senden gleich mit frei – der Modus ist der Schalter.
 */
static void apply_mode(radio_mode_t wanted)
{
#if CONFIG_PEDALFUNK_TX_ENABLED
    if (wanted != RADIO_MODE_TX_TEST) {
        radio_tx_set_enabled(false);
    }
#endif
    if (radio_set_mode(wanted) != ESP_OK) {
        ESP_LOGW(TAG, "Betriebsart nicht gewechselt – der Status meldet die alte");
#if CONFIG_PEDALFUNK_TX_ENABLED
        radio_tx_set_enabled(false);
#endif
        return;
    }
#if CONFIG_PEDALFUNK_TX_ENABLED
    if (wanted == RADIO_MODE_TX_TEST) {
        radio_tx_set_enabled(true);
    }
#endif
}

/**
 * Was das Smartphone über USB schickt. Läuft in der Lese-Task und darf nicht blockieren.
 *
 * Die Betriebsart kann jede Firmware wechseln, auch die reine Empfangsfirmware – sie wechselt dann
 * nur die Frequenz. Die Sendebefehle kennt sie nicht und übergeht sie.
 */
static void on_record_from_host(uint8_t type, const uint8_t* payload, size_t length)
{
    switch (type) {
        case USB_RECORD_MODE:
            // Ein Byte: 0 Normalbetrieb, 1 TX-Testmodus
            if (length >= 1) {
                apply_mode(payload[0] != 0 ? RADIO_MODE_TX_TEST : RADIO_MODE_NORMAL);
            }
            return;
#if CONFIG_PEDALFUNK_TX_ENABLED
        case USB_RECORD_TX_FRAME:
            radio_tx_submit(payload, length);
            return;
        case USB_RECORD_TX_CONTROL:
            // Ein Byte: 1 gibt das Senden frei, 0 sperrt es
            if (length >= 1) {
                radio_tx_set_enabled(payload[0] != 0);
            }
            return;
#endif
        default:
            // Unbekannte Typen übergehen: Eine neuere App darf mehr schicken
            return;
    }
}

static void status_task(void* argument)
{
    (void)argument;
    TickType_t wake = xTaskGetTickCount();
    uint32_t seconds = 0;
    for (;;) {
        // Vorsorglich die 802.11p-Einstellung erneuern (docs/rf-test.md, tauber Funk)
        if (CONFIG_PEDALFUNK_PHY_REAPPLY_S > 0 && ++seconds % CONFIG_PEDALFUNK_PHY_REAPPLY_S == 0) {
            radio_reapply();
        }
        usb_status_t status = {
            .firmware_major = FIRMWARE_VERSION_MAJOR,
            .firmware_minor = FIRMWARE_VERSION_MINOR,
            .firmware_patch = FIRMWARE_VERSION_PATCH,
            .min_app_version_code = FIRMWARE_MIN_APP_VERSION_CODE,
            // Die gerade eingestellte, nicht die gebaute: sie wechselt mit der Betriebsart
            .channel_mhz = radio_frequency(),
            .radio_ready = radio_ready(),
            .received_frames = radio_received_frames(),
            .queue_full = usb_link_queue_full(),
            .usb_full = usb_link_usb_full(),
            .esp_time_us = (uint64_t)esp_timer_get_time(),
        };
        radio_diagnostics(&status.diagnostics);
        const radio_mode_t current = radio_mode();
        status.mode.mode = (uint8_t)current;
        status.mode.flags = USB_MODE_FLAG_SWITCHABLE;
#if CONFIG_PEDALFUNK_TX_ENABLED
        status.mode.flags |= USB_MODE_FLAG_CAN_TRANSMIT;
        radio_tx_status(&status.transmit);
#endif
        status.mode.normal_mhz = radio_mode_frequency(RADIO_MODE_NORMAL);
        status.mode.test_mhz = radio_mode_frequency(RADIO_MODE_TX_TEST);
        usb_link_submit_status(&status);
        led_show_state(status.radio_ready, current == RADIO_MODE_TX_TEST);
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(STATUS_INTERVAL_MS));
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "Firmware %d.%d.%d, Protokoll %d, App ab versionCode %d", FIRMWARE_VERSION_MAJOR,
             FIRMWARE_VERSION_MINOR, FIRMWARE_VERSION_PATCH, USB_PROTOCOL_VERSION, FIRMWARE_MIN_APP_VERSION_CODE);

    // NVS hält die Kalibrierdaten der PHY
    esp_err_t error = nvs_flash_init();
    if (error == ESP_ERR_NVS_NO_FREE_PAGES || error == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        error = nvs_flash_init();
    }
    ESP_ERROR_CHECK(error);
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    // Die LED ist Beiwerk: Geht sie nicht, läuft der Empfang trotzdem
    if (led_start() != ESP_OK) {
        ESP_LOGW(TAG, "Status-LED nicht verfügbar");
    }
    led_show_state(false, false);

#if CONFIG_PEDALFUNK_TONE_TEST
    /*
     * Diagnose: Der Trägertest läuft unterhalb des Treibers und braucht weder Empfang noch den
     * USB-Strom. Die Konsole liegt bei diesem Bau auf USB-Serial/JTAG, deshalb darf usb_link_start()
     * den Treiber nicht belegen. Die Funktion kehrt nicht zurück.
     */
    ESP_LOGW(TAG, "Trägertest über die PHY – keine Betriebsfirmware (docs/senden.md)");
    tone_test_run();
#endif

    // Erst der Ausgang, dann der Status: Er meldet auch, wenn der Funk nicht hochkommt
    ESP_ERROR_CHECK(usb_link_start());
    xTaskCreate(status_task, "status", STATUS_STACK_SIZE, NULL, STATUS_PRIORITY, NULL);

    if (radio_start() != ESP_OK) {
        ESP_LOGE(TAG, "Funk nicht bereit – der Status meldet es");
    }

#if CONFIG_PEDALFUNK_TX_DIAGNOSE_RFTEST
    /*
     * Diagnose: Die PHY sendet selbst, der WLAN-Stack bleibt außen vor. Deshalb auch kein
     * radio_tx_start() und kein Rückkanal – die Firmware tut nichts anderes.
     */
    if (rf_test_start() != ESP_OK) {
        ESP_LOGE(TAG, "RF-Testmodus nicht gestartet");
    }
#elif CONFIG_PEDALFUNK_TX_ENABLED
    /*
     * Erst nach radio_start(): Der Sendeteil baut auf dem eingerichteten Treiber auf und stellt
     * den Empfang danach wieder her. Senden bleibt gesperrt, bis das Smartphone es freigibt.
     */
    if (radio_tx_start() != ESP_OK) {
        ESP_LOGE(TAG, "Senden nicht bereit – der Status meldet es");
    }
#endif

#if !CONFIG_PEDALFUNK_TX_DIAGNOSE_RFTEST
    /*
     * Auch die reine Empfangsfirmware liest vom USB: Nur so lässt sich unterwegs zwischen dem
     * ITS-Kanal und dem TX-Testmodus umschalten. Senden kann sie damit nicht – die Sendebefehle
     * sind gar nicht übersetzt, und check_no_tx.sh weist nach, dass keine Sendefunktion gelinkt
     * ist.
     */
    if (usb_link_start_reader(on_record_from_host) != ESP_OK) {
        ESP_LOGE(TAG, "Lese-Task nicht gestartet – die Betriebsart lässt sich nicht wechseln");
    }
#endif
}
