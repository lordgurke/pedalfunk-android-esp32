// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

/*
 * RF-Testmodus der PHY, nur zur Fehlersuche und für Messungen (docs/senden.md).
 *
 * Espressif hat diese Schnittstelle für Zertifizierungsmessungen gebaut: Sie sendet ein definiertes
 * Signal, ohne den WLAN-Stack zu benutzen. Damit lässt sich zweierlei klären:
 *
 *  1. Kann die Hardware auf 5825 MHz überhaupt senden? Über den WLAN-Sendeweg kommt dort nichts.
 *  2. Greift die Leistungsstellung? Der Backoff ist in Schritten von 0,25 dB einstellbar und damit
 *     genau der Stellbereich, dessen Monotonie das Gate aus Stufe 5 prüfen soll.
 *
 * **Diese Firmware ist keine Betriebsfirmware.** Sie umgeht die Grenzprüfung aus tx_limits.c, weil
 * die PHY hier selbst sendet. Gesendet wird begrenzt und mit abgesenkter Leistung; wer sie baut,
 * muss wissen, was er tut. check_tx_limits.sh weist darauf hin.
 */

#include "rf_test.h"
#include "esp_log.h"
#include "esp_phy_cert_test.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

static const char* TAG = "rf_test";

// Vor dem Senden: Zeit, um die Messung zu starten
#define RF_TEST_DELAY_MS 5000
#define RF_TEST_STACK_SIZE 4096
#define RF_TEST_PRIORITY 4
// Länge und Abstand der Testpakete; mit diesem Abstand entsteht ein praktisch durchgehendes Signal
#define RF_TEST_PACKET_BYTES 1000
#define RF_TEST_PACKET_DELAY_US 100

#if CONFIG_PEDALFUNK_TX_RFTEST_SWEEP
// Dauer je Wert und Pause dazwischen; die Pause trennt die Abschnitte in der Aufnahme
#define SWEEP_SEND_MS 3000
#define SWEEP_PAUSE_MS 2000

/**
 * Probiert die Werte von esp_phy_rftest_config() der Reihe nach durch.
 *
 * Dokumentiert ist allein „Set to 1 to enter RF test mode"; das Byte heißt aber „Environment
 * variable configuration", könnte also mehr schalten – etwa das Band. Jeder Wert sendet gleich
 * lang, dazwischen liegt eine Pause: In der Aufnahme ist damit am Zeitpunkt ablesbar, welcher Wert
 * gesendet hat.
 *
 * Stürzt ein Wert ab, startet das Gerät neu und der Sweep beginnt von vorn – in der Aufnahme als
 * Wiederholung erkennbar und damit auch ein Ergebnis.
 */
static void rf_test_sweep(void)
{
    for (uint8_t iFor1 = CONFIG_PEDALFUNK_TX_RFTEST_SWEEP_FROM;
         iFor1 <= CONFIG_PEDALFUNK_TX_RFTEST_SWEEP_TO; ++iFor1) {
        ESP_LOGW(TAG, "Sweep: conf = %u, Kanal %d", (unsigned)iFor1,
                 CONFIG_PEDALFUNK_TX_RFTEST_CHANNEL);
        esp_phy_rftest_config(iFor1);
        esp_phy_rftest_init();
        esp_phy_test_start_stop(3);
        esp_phy_wifi_tx((uint32_t)CONFIG_PEDALFUNK_TX_RFTEST_CHANNEL, PHY_RATE_6M,
                        (int8_t)CONFIG_PEDALFUNK_TX_RFTEST_BACKOFF, RF_TEST_PACKET_BYTES,
                        RF_TEST_PACKET_DELAY_US, 0);
        vTaskDelay(pdMS_TO_TICKS(SWEEP_SEND_MS));
        esp_phy_test_start_stop(0);
        vTaskDelay(pdMS_TO_TICKS(SWEEP_PAUSE_MS));
    }
    ESP_LOGW(TAG, "Sweep beendet");
}
#endif

static void rf_test_task(void* argument)
{
    (void)argument;
    ESP_LOGW(TAG, "RF-Testmodus: in %d ms beginnt die Sendung auf Kanal %d, Backoff %d (%d,%02d dB)",
             RF_TEST_DELAY_MS, CONFIG_PEDALFUNK_TX_RFTEST_CHANNEL, CONFIG_PEDALFUNK_TX_RFTEST_BACKOFF,
             CONFIG_PEDALFUNK_TX_RFTEST_BACKOFF / 4, (CONFIG_PEDALFUNK_TX_RFTEST_BACKOFF % 4) * 25);
    vTaskDelay(pdMS_TO_TICKS(RF_TEST_DELAY_MS));

    esp_wifi_power_domain_on();
#if CONFIG_PEDALFUNK_TX_RFTEST_SWEEP
    rf_test_sweep();
    vTaskDelete(NULL);
    return;
#endif
    esp_phy_rftest_config(1);
    esp_phy_rftest_init();
    esp_phy_test_start_stop(3);

    // packet_num = 0: dauernd senden, bis test_start_stop(0) es beendet
    esp_phy_wifi_tx((uint32_t)CONFIG_PEDALFUNK_TX_RFTEST_CHANNEL, PHY_RATE_6M,
                    (int8_t)CONFIG_PEDALFUNK_TX_RFTEST_BACKOFF, RF_TEST_PACKET_BYTES,
                    RF_TEST_PACKET_DELAY_US, 0);
    ESP_LOGW(TAG, "RF-Testmodus: sendet, endet nach %d s", CONFIG_PEDALFUNK_TX_RFTEST_SECONDS);

    vTaskDelay(pdMS_TO_TICKS(CONFIG_PEDALFUNK_TX_RFTEST_SECONDS * 1000));
    esp_phy_test_start_stop(0);
    ESP_LOGW(TAG, "RF-Testmodus: beendet");
    vTaskDelete(NULL);
}

esp_err_t rf_test_start(void)
{
    if (xTaskCreate(rf_test_task, "rf_test", RF_TEST_STACK_SIZE, NULL, RF_TEST_PRIORITY, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
