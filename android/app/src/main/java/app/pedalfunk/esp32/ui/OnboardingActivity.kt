// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.ui

import android.Manifest
import android.app.Activity
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.PowerManager
import android.provider.Settings
import android.widget.Button
import android.widget.TextView
import app.pedalfunk.esp32.R
import app.pedalfunk.esp32.map.MapStore
import app.pedalfunk.esp32.service.WarnerHub
import app.pedalfunk.esp32.usb.EspUsbDevice

/**
 * Einrichtung beim ersten Start: ein Schritt je Seite, jeder überspringbar.
 *
 * Die Schritte unterscheiden sich darin, was Android zulässt:
 * - Standort und Benachrichtigungen sind Laufzeit-Berechtigungen und lassen sich direkt erfragen.
 * - Vollbild-Warnungen und die Akku-Ausnahme vergibt nur die Systemeinstellung; die App kann sie
 *   bloß öffnen und hinterher nachsehen, ob es geklappt hat.
 * - Der USB-Zugriff lässt sich gar nicht im Voraus holen: Android vergibt ihn nur für ein
 *   angestecktes Gerät. Steckt eines, fragen wir gleich; sonst bleibt es bei der Erklärung.
 *
 * Später erreichbar über Menü → Einrichtung, deshalb zeigt jeder Schritt, ob er schon erledigt ist.
 */
class OnboardingActivity : Activity() {
    private lateinit var progress: TextView
    private lateinit var stepTitle: TextView
    private lateinit var body: TextView
    private lateinit var doneHint: TextView
    private lateinit var action: Button
    private lateinit var skip: Button

    private var index = 0
    private val steps = OnboardingStep.entries

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_onboarding)
        progress = findViewById(R.id.onboarding_progress)
        stepTitle = findViewById(R.id.onboarding_step_title)
        body = findViewById(R.id.onboarding_body)
        doneHint = findViewById(R.id.onboarding_done_hint)
        action = findViewById(R.id.onboarding_action)
        skip = findViewById(R.id.onboarding_skip)
        index = savedInstanceState?.getInt(STATE_INDEX) ?: 0

        action.setOnClickListener { runStep(steps[index]) }
        skip.setOnClickListener { advance() }
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        outState.putInt(STATE_INDEX, index)
    }

    /**
     * Auch nach der Rückkehr aus den Systemeinstellungen: Der Schritt zeigt dann, dass er sitzt.
     */
    override fun onResume() {
        super.onResume()
        showStep()
    }

    private fun showStep() {
        val step = steps[index]
        val attached = espAttached()
        progress.text = getString(R.string.onboarding_progress, index + 1, steps.size)
        stepTitle.setText(step.title)
        body.text = getString(step.bodyFor(attached))
        val done = isDone(step)
        doneHint.setText(step.doneHint)
        doneHint.visibility = if (done) TextView.VISIBLE else TextView.GONE
        // Erledigte Schritte brauchen keine Aufforderung mehr, nur noch den Weg nach vorn
        action.setText(if (done) nextLabel() else step.actionFor(attached))
        skip.visibility = if (done) Button.GONE else Button.VISIBLE
    }

    /**
     * Ob der Schritt schon sitzt. Nicht prüfbare Schritte (Willkommen, USB) gelten nie als erledigt.
     */
    private fun isDone(step: OnboardingStep): Boolean = step.checkable && when (step) {
        OnboardingStep.LOCATION -> granted(Manifest.permission.ACCESS_FINE_LOCATION)
        OnboardingStep.NOTIFICATIONS -> granted(Manifest.permission.POST_NOTIFICATIONS)
        OnboardingStep.FULLSCREEN -> canUseFullScreenIntent(this)
        OnboardingStep.BATTERY -> ignoringBatteryOptimizations(this)
        OnboardingStep.MAPS -> MapStore.hasAnyMap(this)
        OnboardingStep.WELCOME, OnboardingStep.USB -> false
    }

    private fun runStep(step: OnboardingStep) {
        if (isDone(step)) {
            advance()
            return
        }
        when (step) {
            OnboardingStep.WELCOME -> advance()
            OnboardingStep.LOCATION ->
                requestPermissions(arrayOf(Manifest.permission.ACCESS_FINE_LOCATION), PERMISSION_REQUEST)
            OnboardingStep.NOTIFICATIONS ->
                requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), PERMISSION_REQUEST)
            // Beide öffnen eine Systemseite; onResume() prüft danach nach
            OnboardingStep.FULLSCREEN -> openSettings(Settings.ACTION_MANAGE_APP_USE_FULL_SCREEN_INTENT)
            OnboardingStep.BATTERY -> openSettings(Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS)
            OnboardingStep.USB -> {
                EspUsbDevice.requestPermissionIfAttached(this)
                advance()
            }
            OnboardingStep.MAPS -> startActivity(Intent(this, MapsActivity::class.java))
        }
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        // Ob erteilt oder nicht: Weiter geht es. Ein abgelehnter Schritt ist in showStep() sichtbar.
        if (requestCode == PERMISSION_REQUEST) {
            advance()
        }
    }

    private fun openSettings(action: String) {
        val intent = Intent(action, Uri.parse("package:$packageName"))
        // Nicht jedes Gerät kennt jede dieser Seiten – dann bleibt der Schritt einfach offen
        if (intent.resolveActivity(packageManager) != null) {
            startActivity(intent)
        } else {
            startActivity(Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.parse("package:$packageName")))
        }
    }

    private fun advance() {
        if (index + 1 < steps.size) {
            ++index
            showStep()
        } else {
            WarnerHub.updateSettings(this) { it.copy(onboardingDone = true) }
            finish()
        }
    }

    private fun nextLabel() = if (index + 1 < steps.size) R.string.onboarding_next else R.string.onboarding_finish

    private fun granted(permission: String) = checkSelfPermission(permission) == PackageManager.PERMISSION_GRANTED

    private fun espAttached() = EspUsbDevice.isAttached(this)

    companion object {
        private const val PERMISSION_REQUEST = 1
        private const val STATE_INDEX = "step"

        /**
         * Darf die App eine Warnung über den Sperrbildschirm legen? Vor Android 14 galt das mit der
         * Berechtigung im Manifest, seitdem vergibt es der Nutzer einzeln.
         */
        fun canUseFullScreenIntent(context: Context): Boolean {
            if (Build.VERSION.SDK_INT < Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
                return true
            }
            val notifications = context.getSystemService(android.app.NotificationManager::class.java)
            return notifications?.canUseFullScreenIntent() ?: false
        }

        fun ignoringBatteryOptimizations(context: Context): Boolean =
            context.getSystemService(PowerManager::class.java)?.isIgnoringBatteryOptimizations(context.packageName) ?: false

        /**
         * Steht die Einrichtung noch aus? Dann zeigt die App sie beim Start.
         */
        fun isPending(context: Context): Boolean = !WarnerHub.settings.value.onboardingDone

        fun start(context: Context) {
            context.startActivity(Intent(context, OnboardingActivity::class.java))
        }
    }
}
