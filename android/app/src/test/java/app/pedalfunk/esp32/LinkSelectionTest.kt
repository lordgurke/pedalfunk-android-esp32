// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.link.LinkKind
import app.pedalfunk.esp32.link.selectLink
import org.junit.Assert.assertEquals
import org.junit.Test

class LinkSelectionTest {
    @Test
    fun theEspIsTheUsualWay() {
        assertEquals(LinkKind.USB, selectLink(replayActive = false))
    }

    /**
     * Die Debug-Seite spielt einen Mitschnitt ab: Das geht dem gesteckten ESP vor, sonst liefen
     * zwei Ströme gegeneinander.
     */
    @Test
    fun replayOverridesTheEsp() {
        assertEquals(LinkKind.REPLAY, selectLink(replayActive = true))
    }
}
