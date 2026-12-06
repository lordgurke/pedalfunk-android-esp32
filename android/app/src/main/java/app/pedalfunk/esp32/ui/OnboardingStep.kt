// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.ui

import androidx.annotation.StringRes
import app.pedalfunk.esp32.R

/**
 * Die Schritte der Einrichtung in ihrer Reihenfolge, mit ihren Texten.
 *
 * Getrennt von der Activity, damit die Zuordnung ohne Android-Framework prüfbar bleibt.
 *
 * @param checkable false: Der Schritt lässt sich nicht als erledigt erkennen. Beim Willkommen gibt es
 *     nichts zu erteilen, und der USB-Zugriff hängt an einem angesteckten Gerät – Android vergibt ihn
 *     nicht im Voraus.
 */
enum class OnboardingStep(
    @StringRes val title: Int,
    @StringRes val body: Int,
    @StringRes val action: Int,
    @StringRes val doneHint: Int = R.string.onboarding_granted,
    val checkable: Boolean = true,
) {
    WELCOME(
        R.string.onboarding_welcome_title,
        R.string.onboarding_welcome_body,
        R.string.onboarding_welcome_action,
        checkable = false,
    ),
    LOCATION(
        R.string.onboarding_location_title,
        R.string.onboarding_location_body,
        R.string.onboarding_location_action,
    ),
    NOTIFICATIONS(
        R.string.onboarding_notifications_title,
        R.string.onboarding_notifications_body,
        R.string.onboarding_notifications_action,
    ),
    FULLSCREEN(
        R.string.onboarding_fullscreen_title,
        R.string.onboarding_fullscreen_body,
        R.string.onboarding_fullscreen_action,
    ),
    BATTERY(
        R.string.onboarding_battery_title,
        R.string.onboarding_battery_body,
        R.string.onboarding_battery_action,
    ),
    USB(
        R.string.onboarding_usb_title,
        R.string.onboarding_usb_body,
        R.string.onboarding_usb_action,
        checkable = false,
    ),
    MAPS(
        R.string.onboarding_maps_title,
        R.string.onboarding_maps_body,
        R.string.onboarding_maps_action,
        doneHint = R.string.onboarding_maps_installed,
    );

    /**
     * Steckt schon ein ESP, lässt sich der Zugriff gleich erteilen – dann steht da etwas anderes
     */
    @StringRes
    fun bodyFor(espAttached: Boolean): Int =
        if (this == USB && espAttached) R.string.onboarding_usb_body_attached else body

    @StringRes
    fun actionFor(espAttached: Boolean): Int =
        if (this == USB && espAttached) R.string.onboarding_usb_action_attached else action
}
