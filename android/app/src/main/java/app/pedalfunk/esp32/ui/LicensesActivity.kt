// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.ui

import android.app.Activity
import android.os.Bundle
import android.view.View
import android.widget.Button
import android.widget.TextView
import app.pedalfunk.esp32.R
import java.io.IOException

/**
 * Lizenz der App, enthaltene Bibliotheken und die vollen Lizenztexte
 * (aus den Assets, siehe copyLegalAssets im Build)
 */
class LicensesActivity : Activity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_licenses)

        /*
         * Die Dateien sind auf rund 70 Zeichen gesetzt; auf dem Telefon bräche die Anzeige ein
         * zweites Mal um und zerrisse jede Zeile. reflowLicense() löst die harten Umbrüche auf.
         */
        findViewById<TextView>(R.id.license_text).text =
            readAsset(LICENSE_ASSET)?.let(::reflowLicense) ?: getString(R.string.licenses_text_missing)
        THIRD_PARTY_LICENSE_ASSETS.forEach { (viewId, asset) ->
            findViewById<TextView>(viewId).text =
                readAsset(asset)?.let(::reflowLicense) ?: getString(R.string.licenses_third_party_text_missing)
        }
        SECTIONS.forEach { (headingId, pair) -> setUpSection(headingId, pair.first, pair.second) }
        findViewById<Button>(R.id.button_back).setOnClickListener { finish() }
    }

    /**
     * Macht einen Lizenzabschnitt auf- und zuklappbar.
     *
     * Die Volltexte sind lang und werden selten gelesen; eingeklappt bleibt die Seite eine Liste,
     * die man überblicken kann. Rechtlich genügt das: Apache 2.0 verlangt in 4(a), dass Empfänger
     * **eine Kopie** der Lizenz bekommen, nicht dass sie dauernd angezeigt wird. Die
     * Namensnennungen samt ODbL stehen ohnehin weiter oben und bleiben sichtbar.
     */
    private fun setUpSection(headingId: Int, bodyId: Int, titleRes: Int) {
        val heading = findViewById<TextView>(headingId)
        val body = findViewById<TextView>(bodyId)
        fun show() {
            val expanded = body.visibility == View.VISIBLE
            // Der Pfeil kommt aus dem Zustand, nicht aus einer zweiten Quelle
            heading.text = getString(if (expanded) R.string.licenses_expanded else R.string.licenses_collapsed,
                                     getString(titleRes))
        }
        heading.setOnClickListener {
            body.visibility = if (body.visibility == View.VISIBLE) View.GONE else View.VISIBLE
            show()
        }
        show()
    }

    private fun readAsset(path: String): String? = try {
        assets.open(path).bufferedReader().use { it.readText() }
    } catch (error: IOException) {
        null
    }

    companion object {
        private const val LICENSE_ASSET = "legal/LICENSE"

        // Überschrift -> (Textfeld, Titel); alle fünf Abschnitte klappen gleich auf
        private val SECTIONS = mapOf(
            R.id.license_heading to (R.id.license_text to R.string.licenses_text_title),
            R.id.license_heading_vanetza to
                (R.id.license_text_vanetza to R.string.licenses_text_vanetza_title),
            R.id.license_heading_asn1c to
                (R.id.license_text_asn1c to R.string.licenses_text_asn1c_title),
            R.id.license_heading_boost to
                (R.id.license_text_boost to R.string.licenses_text_boost_title),
            R.id.license_heading_geographiclib to
                (R.id.license_text_geographiclib to R.string.licenses_text_geographiclib_title),
        )

        // Texte der nativen Bibliothek; die Dateien prüft copyLegalAssets im Build
        private val THIRD_PARTY_LICENSE_ASSETS = mapOf(
            R.id.license_text_vanetza to "legal/third-party/vanetza.txt",
            R.id.license_text_asn1c to "legal/third-party/asn1c.txt",
            R.id.license_text_boost to "legal/third-party/boost.txt",
            R.id.license_text_geographiclib to "legal/third-party/geographiclib.txt",
        )
    }
}
