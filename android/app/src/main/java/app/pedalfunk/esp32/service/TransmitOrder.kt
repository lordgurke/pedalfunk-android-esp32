// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.service

import app.pedalfunk.esp32.protocol.EspFirmware

/**
 * Ob und mit welchem Wert der TX-Testmodus bei der Engine bestellt wird.
 *
 * `null` heißt „keine Angabe": Die Engine lässt es dann, wie es ist, statt etwas abzuschalten,
 * das sie gar nicht kennt.
 *
 * **Entscheidend ist, ob die Firmware die Betriebsart wechseln kann – nicht, ob sie senden kann.**
 * Der Testmodus wechselt die Frequenz vom ITS-Kanal ins SRD-Band; eine reine Empfangsfirmware
 * folgt dorthin und hört nur mit (docs/senden.md). Die Bedingung hing zeitweise an
 * `transmitCapable`, womit die Oberfläche den Schalter anbot und der Dienst den Befehl verwarf:
 * Die Bestätigung kam, der ESP blieb grün, und beim nächsten Aufruf stand der Schalter wieder aus.
 *
 * @param wanted was in den Einstellungen steht
 * @param supportsConfig die Engine nimmt überhaupt Einstellungen entgegen
 * @param firmware was der ESP über sich meldet; null, solange er sich nicht gemeldet hat
 */
fun wantedTransmitOrder(wanted: Boolean, supportsConfig: Boolean, firmware: EspFirmware?): Boolean? {
    if (!supportsConfig) return null
    if (firmware?.modeSwitchable != true) return null
    return wanted
}

/**
 * Ob die Betriebsart erneut bestellt werden muss, obwohl sich der Wunsch nicht geändert hat.
 *
 * Der ESP vergisst sie bei jedem Neustart – nach einem Flash, nach einem Wackler am USB, nach
 * einem Absturz. Die App merkt sich dagegen, was sie zuletzt bestellt hat, und schwiege dann
 * dauerhaft: Der Schalter stünde auf ein, der Funk läge auf dem ITS-Kanal, und niemand sähe den
 * Widerspruch außer an der LED.
 *
 * Verglichen wird deshalb mit dem, was der ESP **meldet**, nicht mit dem, was zuletzt gesendet
 * wurde. Ein Wechsel braucht rund zwei Sekunden; so lange weicht die Meldung ab und der Befehl
 * geht noch ein- bis zweimal hinaus. Das ist harmlos, weil er nichts verändert, was schon gilt.
 *
 * @param ordered was zuletzt bestellt wurde
 * @param reported was der ESP gerade fährt
 */
fun transmitOrderNeedsResend(wanted: Boolean?, ordered: Boolean?, reported: Boolean): Boolean {
    if (wanted == null) return false
    if (wanted != ordered) return true
    return wanted != reported
}
