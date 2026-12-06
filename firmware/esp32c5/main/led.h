// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "esp_err.h"
#include <stdbool.h>

/**
 * Status-LED in WS2812-Bauform (docs/esp32.md): gelb, solange der Funk nicht empfangsbereit ist,
 * sonst grün im Normalbetrieb und magenta im TX-Testmodus.
 *
 * Gelb hat Vorrang: Ein Fehler ist damit in jeder Betriebsart sichtbar.
 *
 * Die LED ist Beiwerk – geht hier etwas schief, läuft der Empfang trotzdem weiter. Der Pin steht in
 * CONFIG_PEDALFUNK_LED_GPIO, abschalten lässt sie sich über CONFIG_PEDALFUNK_LED_ENABLED.
 */
esp_err_t led_start(void);

/**
 * Zeigt Empfangszustand und Betriebsart an; ohne LED (abgeschaltet oder nicht gestartet) tut sie
 * nichts.
 *
 * @param ready     Funk auf 802.11p umgeschaltet und im Empfang
 * @param test_mode TX-Testmodus statt Normalbetrieb
 */
void led_show_state(bool ready, bool test_mode);
