// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.location

enum class Turn { NONE, LEFT, RIGHT }

/**
 * Erkennt aus der Drehrate, dass man gerade eine Kurve fährt – für das Blinker-Klicken.
 * Das ist die gefahrene Kurve, keine Absicht: Vor dem Einlenken weiß die Drehrate nichts.
 *
 * Reine Rechnung ohne Android-Klassen. Dieselben Schwellen benutzt die Anzeige für den Pfeil (app.js).
 */
class TurnDetector(
    private val onDegPerSec: Double = 8.0,
    private val offDegPerSec: Double = 4.0,
    private val confirmSeconds: Double = 0.5,
    private val minimumSpeedMps: Double = 2.0,
) {
    var turn = Turn.NONE
        private set
    private var candidate = Turn.NONE
    private var candidateSinceNanos = 0L

    /**
     * @param yawRateDegPerSec Drehrate um die Hochachse, positiv = nach links
     * @param speedMps letztes bekanntes Tempo; null = unbekannt (dann keine Kurve)
     * @return die Kurve nach diesem Messwert
     */
    fun update(yawRateDegPerSec: Double, speedMps: Double?, nanos: Long): Turn {
        val usable = yawRateDegPerSec.isFinite() && speedMps != null && speedMps >= minimumSpeedMps
        val rate = if (usable) yawRateDegPerSec else 0.0
        val threshold = if (turn == Turn.NONE) onDegPerSec else offDegPerSec
        var seen = when {
            rate >= threshold -> Turn.LEFT
            rate <= -threshold -> Turn.RIGHT
            else -> Turn.NONE
        }
        // In die Gegenrichtung braucht es wieder die volle Schwelle
        if (turn != Turn.NONE && seen != Turn.NONE && seen != turn && Math.abs(rate) < onDegPerSec) {
            seen = Turn.NONE
        }
        if (seen != candidate) {
            candidate = seen
            candidateSinceNanos = nanos
        }
        if (candidate != turn && (!usable || (nanos - candidateSinceNanos) / 1e9 >= confirmSeconds)) {
            turn = candidate
        }
        return turn
    }

    fun reset() {
        turn = Turn.NONE
        candidate = Turn.NONE
    }
}
