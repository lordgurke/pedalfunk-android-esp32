// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.recording

import java.util.Locale

/**
 * Zeilenformat der Fahrt-Aufzeichnung (Gegenstück: tools/ride/ride.py).
 *
 * Textdatei, gzip-komprimiert, eine Meldung je Zeile, Felder durch Komma getrennt, leeres Feld = unbekannt.
 * Zeiten sind Nanosekunden der monotonen Uhr (seit dem Start des Smartphones), wie Sensoren und Standort sie liefern.
 *
 *     # citsbike-ride 1
 *     H,<Unixzeit ms>,<Nanos>,<Gerät>,<App-Version>          Beginn: verbindet die monotone Uhr mit der Uhrzeit
 *     G,<Nanos>,<Breite>,<Länge>,<Tempo m/s>,<Kurs °>,<Genauigkeit m>,<Tempo-Genauigkeit>,<Kurs-Genauigkeit>,<Höhe m>
 *     R,<Nanos>,<x>,<y>,<z>                                  Gyroskop roh, rad/s in Geräteachsen
 *     A,<Nanos>,<x>,<y>,<z>                                  Beschleunigungssensor, m/s² in Geräteachsen
 *     V,<Nanos>,<x>,<y>,<z>                                  Schwerkraft, m/s² in Geräteachsen
 *     F,<Nanos>,<Kurs °>,<verlässlich 0|1>,<Drehrate °/s>,<Kurve>   was die App daraus ableitet, je Standort
 *     T,<Nanos>,<Kurve>                                      Wechsel der erkannten Kurve: none, left, right
 *     M,<Nanos>,<Marke>                                      Markier-Taste
 */
object RideLog {
    const val HEADER = "# citsbike-ride 1"

    // Marken der Tasten; frei wählbare gibt es nicht
    const val MARK_CYCLE_TRACK = "cycle-track"
    // Radstreifen: Teil der Fahrbahn, nur markiert – kein baulich getrennter Radweg
    const val MARK_CYCLE_LANE = "cycle-lane"
    const val MARK_CARRIAGEWAY = "carriageway"
    const val MARK_BRIDGE = "bridge"
    const val MARK_UNDERPASS = "underpass"
    const val MARK_NOTE = "note"
    val MARKS = setOf(MARK_CYCLE_TRACK, MARK_CYCLE_LANE, MARK_CARRIAGEWAY, MARK_BRIDGE, MARK_UNDERPASS, MARK_NOTE)

    private fun number(value: Double?, digits: Int): String =
        if (value == null || !value.isFinite()) "" else String.format(Locale.ROOT, "%.${digits}f", value)

    /** Nur harmlose Zeichen: Das Feld darf die Zeile nicht zerlegen */
    private fun text(value: String): String = value.filter { it.isLetterOrDigit() || it in " ._-" }.take(40)

    fun start(unixMillis: Long, nanos: Long, device: String, appVersion: String): String =
        "H,$unixMillis,$nanos,${text(device)},${text(appVersion)}"

    fun gnss(nanos: Long, latitudeDeg: Double, longitudeDeg: Double, speedMps: Double?, bearingDeg: Double?,
             accuracyMeters: Double?, speedAccuracyMps: Double?, bearingAccuracyDeg: Double?, altitudeMeters: Double?): String =
        listOf("G", nanos.toString(), number(latitudeDeg, 7), number(longitudeDeg, 7), number(speedMps, 2), number(bearingDeg, 1),
               number(accuracyMeters, 1), number(speedAccuracyMps, 2), number(bearingAccuracyDeg, 1), number(altitudeMeters, 1))
            .joinToString(",")

    /**
     * @param type 'R' Gyroskop, 'A' Beschleunigung, 'V' Schwerkraft
     */
    fun vector(type: Char, nanos: Long, x: Float, y: Float, z: Float): String =
        "$type,$nanos,${number(x.toDouble(), 4)},${number(y.toDouble(), 4)},${number(z.toDouble(), 4)}"

    fun derived(nanos: Long, headingDeg: Double?, trusted: Boolean, yawRateDegPerSec: Double?, turn: String): String =
        "F,$nanos,${number(headingDeg, 1)},${if (trusted) 1 else 0},${number(yawRateDegPerSec, 1)},${text(turn)}"

    fun turn(nanos: Long, turn: String): String = "T,$nanos,${text(turn)}"

    fun marker(nanos: Long, mark: String): String = "M,$nanos,${text(mark)}"
}
