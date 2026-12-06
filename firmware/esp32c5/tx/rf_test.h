// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "esp_err.h"

/**
 * Startet den RF-Testmodus der PHY in einer eigenen Task: nach kurzer Wartezeit ein begrenztes
 * Dauersignal mit abgesenkter Leistung (docs/senden.md).
 *
 * Nur zur Fehlersuche und für Messungen – diese Firmware ist keine Betriebsfirmware.
 */
esp_err_t rf_test_start(void);
