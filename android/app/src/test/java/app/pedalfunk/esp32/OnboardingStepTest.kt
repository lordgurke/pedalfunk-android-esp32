// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.ui.OnboardingStep
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class OnboardingStepTest {
    /**
     * Der Einstieg erklärt zuerst, wozu das Ganze dient; die Karte kommt zuletzt, weil sie als
     * einziger Schritt auf eine andere Seite führt.
     */
    @Test
    fun orderStartsWithWelcomeAndEndsWithMaps() {
        assertEquals(OnboardingStep.WELCOME, OnboardingStep.entries.first())
        assertEquals(OnboardingStep.MAPS, OnboardingStep.entries.last())
    }

    /**
     * Jeder Schritt braucht seine drei Texte – ein vergessener zeigt sich sonst erst auf dem Gerät
     * als leere Seite.
     */
    @Test
    fun everyStepHasItsOwnTexts() {
        val titles = OnboardingStep.entries.map { it.title }
        val bodies = OnboardingStep.entries.map { it.body }
        val actions = OnboardingStep.entries.map { it.action }
        assertEquals("Titel doppelt vergeben", titles.size, titles.toSet().size)
        assertEquals("Texte doppelt vergeben", bodies.size, bodies.toSet().size)
        assertEquals("Knopfbeschriftungen doppelt vergeben", actions.size, actions.toSet().size)
        assertTrue(OnboardingStep.entries.all { it.title != 0 && it.body != 0 && it.action != 0 })
    }

    /**
     * Willkommen und USB lassen sich nicht abhaken: Beim einen gibt es nichts zu erteilen, beim
     * anderen vergibt Android die Erlaubnis erst für ein angestecktes Gerät.
     */
    @Test
    fun onlyCheckableStepsCanBeMarkedDone() {
        assertFalse(OnboardingStep.WELCOME.checkable)
        assertFalse(OnboardingStep.USB.checkable)
        val checkable = OnboardingStep.entries.filter { it.checkable }
        assertEquals(
            listOf(OnboardingStep.LOCATION, OnboardingStep.NOTIFICATIONS, OnboardingStep.FULLSCREEN,
                   OnboardingStep.BATTERY, OnboardingStep.MAPS),
            checkable,
        )
    }

    /**
     * Steckt ein ESP, ändern sich Text und Knopf des USB-Schritts – nur dort.
     */
    @Test
    fun theUsbStepReactsToAPluggedEsp() {
        assertNotEquals(OnboardingStep.USB.bodyFor(false), OnboardingStep.USB.bodyFor(true))
        assertNotEquals(OnboardingStep.USB.actionFor(false), OnboardingStep.USB.actionFor(true))
        for (step in OnboardingStep.entries.filter { it != OnboardingStep.USB }) {
            assertEquals("${step.name} darf nicht am ESP hängen", step.body, step.bodyFor(true))
            assertEquals("${step.name} darf nicht am ESP hängen", step.action, step.actionFor(true))
        }
    }

    /**
     * Nur die Karte meldet etwas Eigenes, wenn sie schon da ist
     */
    @Test
    fun onlyMapsHasItsOwnDoneHint() {
        val standard = OnboardingStep.LOCATION.doneHint
        assertNotEquals(standard, OnboardingStep.MAPS.doneHint)
        for (step in OnboardingStep.entries.filter { it != OnboardingStep.MAPS }) {
            assertEquals(standard, step.doneHint)
        }
    }
}
