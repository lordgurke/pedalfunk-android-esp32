// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.location

import kotlin.math.floor
import kotlin.math.pow

/**
 * Liest "Plus Codes" (Open Location Code), wie Karten-Apps sie anzeigen: "9F397552+CR" oder
 * verkürzt mit Ortsangabe "7552+CR Wuppertal".
 *
 * Ein Code bezeichnet ein Kästchen; geliefert wird dessen Mitte. Mit zehn Stellen ist das Kästchen
 * etwa 14 m groß, jede weitere Stelle teilt es in 4 x 5 Teile.
 */
object PlusCode {
    private const val ALPHABET = "23456789CFGHJMPQRVWX"
    private const val SEPARATOR = '+'
    private const val SEPARATOR_POSITION = 8
    private const val PADDING = '0'
    private const val PAIR_DIGITS = 10
    private const val MAXIMUM_DIGITS = 15
    // Kantenlänge eines Kästchens in Grad nach dem ersten, zweiten … Stellenpaar
    private val pairResolutions = doubleArrayOf(20.0, 1.0, 0.05, 0.0025, 0.000125)

    data class Position(val latitudeDeg: Double, val longitudeDeg: Double)

    /**
     * @param text Code, optional gefolgt von einer Ortsangabe (wird ignoriert)
     * @param referenceLatitudeDeg/referenceLongitudeDeg Bezugspunkt für verkürzte Codes: Gemeint ist das
     *        Kästchen, das ihm am nächsten liegt. Ohne Bezugspunkt sind nur vollständige Codes lesbar.
     * @return Mitte des Kästchens, oder null, wenn der Text kein lesbarer Code ist
     */
    fun decode(text: String, referenceLatitudeDeg: Double? = null, referenceLongitudeDeg: Double? = null): Position? {
        val code = text.trim().substringBefore(' ').substringBefore(',').uppercase()
        val separator = code.indexOf(SEPARATOR)
        if (separator < 0 || separator != code.lastIndexOf(SEPARATOR) || separator > SEPARATOR_POSITION || separator % 2 != 0) {
            return null
        }
        val before = code.substring(0, separator)
        val after = code.substring(separator + 1)

        if (separator < SEPARATOR_POSITION) {
            // Verkürzt: Die fehlenden Stellen vorn stammen aus der Umgebung des Bezugspunkts
            // Aufgefüllte Codes lassen sich nicht verkürzen
            if ((separator == 0 && after.isEmpty()) || PADDING in before) return null
            if (referenceLatitudeDeg == null || referenceLongitudeDeg == null
                || referenceLatitudeDeg !in -90.0..90.0 || referenceLongitudeDeg !in -180.0..180.0) {
                return null
            }
            val missing = SEPARATOR_POSITION - separator
            val prefix = encodePairs(referenceLatitudeDeg, referenceLongitudeDeg).take(missing)
            val position = decodeFull(prefix + before, after) ?: return null
            val resolution = 20.0.pow(2 - missing / 2)
            var latitude = position.latitudeDeg
            var longitude = position.longitudeDeg
            if (referenceLatitudeDeg + resolution / 2 < latitude && latitude - resolution >= -90.0) {
                latitude -= resolution
            } else if (referenceLatitudeDeg - resolution / 2 > latitude && latitude + resolution <= 90.0) {
                latitude += resolution
            }
            if (referenceLongitudeDeg + resolution / 2 < longitude) {
                longitude -= resolution
            } else if (referenceLongitudeDeg - resolution / 2 > longitude) {
                longitude += resolution
            }
            return Position(latitude, normalizeLongitude(longitude))
        }
        return decodeFull(before, after)
    }

    /**
     * @param before die acht Stellen vor dem Pluszeichen (hinten ggf. mit Nullen aufgefüllt)
     * @param after die Stellen danach
     */
    private fun decodeFull(before: String, after: String): Position? {
        var digits = before
        val padding = before.indexOf(PADDING)
        if (padding >= 0) {
            // Aufgefüllter Code (großes Gebiet): gerade Stellenzahl, danach nur Nullen und nichts hinter dem Plus
            if (padding == 0 || padding % 2 != 0 || before.substring(padding).any { it != PADDING } || after.isNotEmpty()) {
                return null
            }
            digits = before.substring(0, padding)
        } else {
            if (after.length == 1) return null
            digits += after
        }
        if (digits.length > MAXIMUM_DIGITS || digits.any { it !in ALPHABET }) {
            return null
        }

        var latitude = -90.0
        var longitude = -180.0
        var latitudeSize = 20.0
        var longitudeSize = 20.0
        val pairDigits = minOf(digits.length, PAIR_DIGITS)
        for (iFor1 in 0 until pairDigits / 2) {
            latitudeSize = pairResolutions[iFor1]
            longitudeSize = pairResolutions[iFor1]
            latitude += ALPHABET.indexOf(digits[2 * iFor1]) * latitudeSize
            longitude += ALPHABET.indexOf(digits[2 * iFor1 + 1]) * longitudeSize
        }
        // Ab der elften Stelle: je Stelle ein Feld in einem Raster aus 5 Zeilen und 4 Spalten
        for (iFor1 in PAIR_DIGITS until digits.length) {
            latitudeSize /= 5.0
            longitudeSize /= 4.0
            val index = ALPHABET.indexOf(digits[iFor1])
            latitude += (index / 4) * latitudeSize
            longitude += (index % 4) * longitudeSize
        }
        val center = Position(latitude + latitudeSize / 2, longitude + longitudeSize / 2)
        // Die erste Stelle erlaubt Breiten bis 310°: so etwas ist kein gültiger Code
        return center.takeIf { it.latitudeDeg in -90.0..90.0 && it.longitudeDeg in -180.0..180.0 }
    }

    /** Die ersten zehn Stellen des Codes einer Position (ohne Pluszeichen) */
    private fun encodePairs(latitudeDeg: Double, longitudeDeg: Double): String {
        // Der Nordpol selbst liegt in keinem Kästchen: knapp darunter bleiben
        var latitude = latitudeDeg.coerceIn(-90.0, 90.0 - pairResolutions.last()) + 90.0
        var longitude = normalizeLongitude(longitudeDeg) + 180.0
        val code = StringBuilder()
        for (resolution in pairResolutions) {
            val latitudeDigit = floor(latitude / resolution).toInt().coerceIn(0, ALPHABET.length - 1)
            val longitudeDigit = floor(longitude / resolution).toInt().coerceIn(0, ALPHABET.length - 1)
            code.append(ALPHABET[latitudeDigit]).append(ALPHABET[longitudeDigit])
            latitude -= latitudeDigit * resolution
            longitude -= longitudeDigit * resolution
        }
        return code.toString()
    }

    private fun normalizeLongitude(longitudeDeg: Double): Double {
        var longitude = longitudeDeg
        while (longitude < -180.0) longitude += 360.0
        while (longitude >= 180.0) longitude -= 360.0
        return longitude
    }
}
