// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#include "led.h"
#include "driver/rmt_encoder.h"
#include "driver/rmt_tx.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#if CONFIG_PEDALFUNK_LED_ENABLED

static const char* TAG = "led";

/*
 * WS2812: Jedes Bit ist ein Puls fester Länge, die Breite des High-Anteils trägt den Wert. Bei 0,1 µs
 * je Takt sind das 0,4 µs / 0,8 µs für die Null und umgekehrt für die Eins. Danach hält eine Pause
 * von über 50 µs die Farbe fest.
 */
#define LED_RESOLUTION_HZ 10000000
#define LED_BIT0_HIGH 4
#define LED_BIT0_LOW 8
#define LED_BIT1_HIGH 8
#define LED_BIT1_LOW 4
#define LED_LATCH_MS 1

static rmt_channel_handle_t channel;
static rmt_encoder_handle_t encoder;

esp_err_t led_start(void)
{
    const rmt_tx_channel_config_t channel_config = {
        .gpio_num = CONFIG_PEDALFUNK_LED_GPIO,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = LED_RESOLUTION_HZ,
        .mem_block_symbols = 64,
        .trans_queue_depth = 2,
    };
    esp_err_t error = rmt_new_tx_channel(&channel_config, &channel);
    if (error != ESP_OK) {
        return error;
    }
    const rmt_bytes_encoder_config_t encoder_config = {
        .bit0 = { .level0 = 1, .duration0 = LED_BIT0_HIGH, .level1 = 0, .duration1 = LED_BIT0_LOW },
        .bit1 = { .level0 = 1, .duration0 = LED_BIT1_HIGH, .level1 = 0, .duration1 = LED_BIT1_LOW },
        .flags.msb_first = 1,
    };
    error = rmt_new_bytes_encoder(&encoder_config, &encoder);
    if (error != ESP_OK) {
        return error;
    }
    error = rmt_enable(channel);
    if (error != ESP_OK) {
        return error;
    }
    ESP_LOGI(TAG, "Status-LED an GPIO %d, Helligkeit %d", CONFIG_PEDALFUNK_LED_GPIO, CONFIG_PEDALFUNK_LED_BRIGHTNESS);
    return ESP_OK;
}

/**
 * Dimmt einen Farbanteil. Kaufmännisch gerundet, und was leuchten soll, bleibt mindestens auf 1:
 * Bei kleinen Helligkeiten fiele der schwächere Anteil sonst auf null und aus Gelb würde Rot.
 */
static uint8_t dim(uint8_t value)
{
    if (value == 0) {
        return 0;
    }
    const uint16_t scaled = ((uint16_t)value * CONFIG_PEDALFUNK_LED_BRIGHTNESS + 127) / 255;
    return scaled == 0 ? 1 : (uint8_t)scaled;
}

/**
 * Schreibt eine Farbe, gedimmt auf die eingestellte Helligkeit. WS2812 erwartet Grün zuerst.
 */
static void write_color(uint8_t red, uint8_t green, uint8_t blue)
{
    if (!channel || !encoder) {
        return;
    }
    const uint8_t grb[3] = { dim(green), dim(red), dim(blue) };
    const rmt_transmit_config_t config = { .loop_count = 0 };
    if (rmt_transmit(channel, encoder, grb, sizeof(grb), &config) != ESP_OK) {
        return;
    }
    rmt_tx_wait_all_done(channel, pdMS_TO_TICKS(100));
    // Die Pause nach den Bits übernimmt die Farbe in die LED
    vTaskDelay(pdMS_TO_TICKS(LED_LATCH_MS));
}

void led_show_state(bool ready, bool test_mode)
{
    static bool known;
    static bool last_ready;
    static bool last_test;
    // Die LED hält ihre Farbe selbst; neu geschrieben wird nur, was sich ändert
    if (known && last_ready == ready && last_test == test_mode) {
        return;
    }
    known = true;
    last_ready = ready;
    last_test = test_mode;
    if (!ready) {
        // Gelb hat Vorrang: ein tauber Funk ist in jeder Betriebsart zu sehen
        write_color(255, 120, 0);
    } else if (test_mode) {
        write_color(255, 0, 255);
    } else {
        write_color(0, 255, 0);
    }
}

#else

esp_err_t led_start(void)
{
    return ESP_OK;
}

void led_show_state(bool ready, bool test_mode)
{
    (void)ready;
    (void)test_mode;
}

#endif
