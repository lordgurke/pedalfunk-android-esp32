// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.ui

import androidx.annotation.StringRes
import app.pedalfunk.esp32.R

/**
 * Warum das Lagebild gerade nichts zu zeigen hat.
 *
 * Steht einer dieser Gründe an, tritt im Lagebild ein Warndreieck an die Stelle des eigenen Symbols
 * und der Grund darunter als Pille – sonst sähe ein leeres Bild aus wie "nichts in der Nähe".
 *
 * Getrennt von MainActivity, damit die Reihenfolge ohne Android-Framework prüfbar bleibt.
 */
enum class BlockedReason(@StringRes val text: Int) {
    NO_POSITION(R.string.blocked_no_position),
    NO_ESP(R.string.blocked_no_esp),
    ESP_SILENT(R.string.blocked_esp_silent),
    RADIO_DOWN(R.string.blocked_radio),
}

/**
 * Der Grund, der gerade zählt – oder null, wenn alles läuft.
 *
 * Die Reihenfolge ist die, in der es auffällt: Ohne Position fehlt auch die Karte, das schränkt die
 * Anzeige am stärksten ein. Danach der Empfänger selbst, dann sein Funk.
 *
 * @param hasStatus Hat sich der ESP32 schon gemeldet? Ohne Status wissen wir über seinen Funk nichts.
 */
fun blockedReason(connected: Boolean, hasStatus: Boolean, radioUp: Boolean, hasPosition: Boolean): BlockedReason? = when {
    !hasPosition -> BlockedReason.NO_POSITION
    !connected -> BlockedReason.NO_ESP
    !hasStatus -> BlockedReason.ESP_SILENT
    !radioUp -> BlockedReason.RADIO_DOWN
    else -> null
}
