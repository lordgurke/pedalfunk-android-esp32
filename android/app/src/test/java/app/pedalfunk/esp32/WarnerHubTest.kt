// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import kotlinx.coroutines.flow.take
import kotlinx.coroutines.flow.toList
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import kotlinx.coroutines.yield
import app.pedalfunk.esp32.service.WarnerHub
import org.junit.Assert.assertEquals
import org.junit.Test

class WarnerHubTest {
    /**
     * Unveränderte Lagebilder müssen die Anzeige trotzdem erreichen – sie sind ihr Lebenszeichen
     */
    @Test
    fun identicalSituationsAreStillDelivered() = runBlocking {
        WarnerHub.situation.value = null
        val collector = launch {
            val received = WarnerHub.situation.take(4).toList()
            assertEquals(listOf(null, "{}", "{}", "{}"), received.map { it?.json })
        }
        repeat(3) {
            yield()
            WarnerHub.publishSituation("{}")
        }
        yield()
        // Ohne laufende Nummer käme nur ein Lagebild an und der Sammler würde ewig warten
        withTimeout(2000) { collector.join() }
    }
}
