// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.link

enum class LinkKind {
    // ESP32 am USB, Engine in der App
    USB,
    // Mitschnitt des USB-Stroms abspielen (Debug-Seite), Engine in der App
    REPLAY,
}

/**
 * Welcher Weg zum Empfänger gilt
 *
 * @param replayActive die Debug-Seite spielt einen Mitschnitt ab – das geht dem ESP vor
 */
fun selectLink(replayActive: Boolean): LinkKind = if (replayActive) LinkKind.REPLAY else LinkKind.USB
