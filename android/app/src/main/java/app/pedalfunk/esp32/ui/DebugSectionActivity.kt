// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.ui

import android.app.Activity
import android.content.Context
import android.content.Intent
import android.os.Bundle
import android.view.LayoutInflater
import android.view.View
import android.widget.Button
import android.widget.FrameLayout
import android.widget.TextView
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import app.pedalfunk.esp32.R
import app.pedalfunk.esp32.service.WarnerHub

/**
 * Trägt eine Unterseite der Diagnose: Rahmen samt Titel und Zurück-Taste, den Inhalt liefert ein
 * [DebugSection].
 *
 * Eine Activity für alle Abschnitte, damit das Gerüst aus Lebenszyklus, Coroutine-Scope und
 * Ergebnisweiterleitung nur einmal existiert.
 */
class DebugSectionActivity : Activity() {
    private lateinit var section: DebugSection
    private lateinit var content: View
    private var scope: CoroutineScope? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val id = intent?.getStringExtra(EXTRA_SECTION)?.let { name ->
            DebugSectionId.entries.firstOrNull { it.name == name }
        }
        if (id == null) {
            // Ohne gültigen Abschnitt gibt es nichts zu zeigen; die Übersicht bleibt zurück
            finish()
            return
        }
        section = id.create()
        setContentView(R.layout.activity_debug_section)
        findViewById<TextView>(R.id.section_title).setText(section.titleRes)
        findViewById<TextView>(R.id.section_hint).setText(section.hintRes)
        val holder = findViewById<FrameLayout>(R.id.section_content)
        content = LayoutInflater.from(this).inflate(section.layoutRes, holder, false)
        holder.addView(content)
        section.bind(this, content)
        findViewById<Button>(R.id.button_back).setOnClickListener { finish() }
    }

    override fun onStart() {
        super.onStart()
        if (isFinishing) return
        val activityScope = CoroutineScope(SupervisorJob() + Dispatchers.Main)
        scope = activityScope
        section.observe(this, content, activityScope)
    }

    override fun onResume() {
        super.onResume()
        if (!isFinishing && section.needsLiveSituation) {
            // Die Position des Pi steht nur im Lagebild – wer sie anzeigt, muss sie anfordern
            WarnerHub.liveSituation.value = true
        }
    }

    override fun onPause() {
        if (!isFinishing || scope != null) {
            if (section.needsLiveSituation) {
                WarnerHub.liveSituation.value = false
            }
            section.onLeave(this, content)
        }
        super.onPause()
    }

    override fun onStop() {
        scope?.cancel()
        scope = null
        super.onStop()
    }

    @Deprecated("Activity ohne AndroidX: Ergebnis der Dateiauswahl")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        @Suppress("DEPRECATION")
        super.onActivityResult(requestCode, resultCode, data)
        section.onResult(this, requestCode, resultCode, data)
    }

    companion object {
        private const val EXTRA_SECTION = "app.pedalfunk.esp32.DEBUG_SECTION"

        fun intent(context: Context, id: DebugSectionId): Intent =
            Intent(context, DebugSectionActivity::class.java).putExtra(EXTRA_SECTION, id.name)

        fun start(context: Context, id: DebugSectionId) = context.startActivity(intent(context, id))
    }
}
