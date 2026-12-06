// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.ui

import android.app.Activity
import android.app.AlertDialog
import android.graphics.Typeface
import android.view.View
import android.view.ViewGroup
import android.widget.ArrayAdapter
import android.widget.ImageView
import android.widget.TextView
import app.pedalfunk.esp32.R
import app.pedalfunk.esp32.service.WarnerHub
import app.pedalfunk.esp32.settings.TravelMode

/**
 * Auswahl des Modus als Overlay: je Zeile Piktogramm und Name, der aktuelle Modus ist hervorgehoben
 */
object ModeDialog {
    fun show(activity: Activity) {
        val current = WarnerHub.settings.value.mode
        val adapter = object : ArrayAdapter<TravelMode>(activity, R.layout.item_mode, R.id.mode_text, TravelMode.entries) {
            override fun getView(position: Int, convertView: View?, parent: ViewGroup): View {
                val row = convertView ?: activity.layoutInflater.inflate(R.layout.item_mode, parent, false)
                val mode = TravelMode.entries[position]
                row.findViewById<ImageView>(R.id.mode_icon).setImageResource(mode.iconResource())
                row.findViewById<TextView>(R.id.mode_text).apply {
                    setText(mode.labelResource())
                    setTypeface(null, if (mode == current) Typeface.BOLD else Typeface.NORMAL)
                    setTextColor(activity.getColor(if (mode == current) R.color.accent else R.color.text))
                }
                return row
            }
        }
        AlertDialog.Builder(activity)
            .setTitle(R.string.mode_title)
            .setAdapter(adapter) { _, position ->
                WarnerHub.updateSettings(activity) { it.copy(mode = TravelMode.entries[position]) }
            }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }
}
