// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.ui

import android.app.Activity
import android.os.Bundle
import android.view.View
import android.widget.Button
import app.pedalfunk.esp32.R

/**
 * Übersicht der Diagnosewerkzeuge. Jeder Eintrag führt auf eine Unterseite ([DebugSectionActivity]).
 *
 * Vorher standen alle Abschnitte mit 24 Bedienelementen untereinander in einem einzigen Bildlauf.
 */
class DebugActivity : Activity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_debug)
        DebugSectionId.entries.forEach { id ->
            findViewById<View>(id.entryId).setOnClickListener { DebugSectionActivity.start(this, id) }
        }
        findViewById<Button>(R.id.button_back).setOnClickListener { finish() }

        // Vom Wegweiser im Lagebild: gleich auf der Firmware-Seite aufsetzen, nicht in der Übersicht
        if (intent?.getBooleanExtra(EXTRA_SHOW_FIRMWARE, false) == true) {
            DebugSectionActivity.start(this, DebugSectionId.FIRMWARE)
        }
    }

    companion object {
        const val EXTRA_SHOW_FIRMWARE = "app.pedalfunk.esp32.SHOW_FIRMWARE"
    }
}
