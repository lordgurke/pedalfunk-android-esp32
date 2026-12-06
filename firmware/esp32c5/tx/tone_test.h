// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "esp_err.h"

/**
 * Trägertest über den Testtongenerator der PHY (docs/senden.md).
 *
 * Fährt die PHY hoch, misst auf mehreren Frequenzen die Sendeleistung mit dem chipeigenen
 * Leistungsdetektor und gibt die Werte auf der Konsole aus. Kehrt nicht zurück.
 *
 * Nur zur Fehlersuche – diese Firmware ist keine Betriebsfirmware und tut nichts anderes.
 */
esp_err_t tone_test_run(void);
