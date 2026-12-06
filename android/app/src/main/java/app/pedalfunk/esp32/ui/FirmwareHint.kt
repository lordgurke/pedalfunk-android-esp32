// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.ui

import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.transformLatest

/**
 * Ob der ESP offen ist, aber nichts meldet – dann fehlt ihm die Firmware oder sie ist kaputt.
 * Unabhängig vom Grund in der Pille: Ohne Position stünde dort etwas anderes, das Board bliebe
 * trotzdem stumm.
 */
fun espSilent(connected: Boolean, hasStatus: Boolean): Boolean = connected && !hasStatus

/**
 * Lässt ein "stumm" erst nach einer Weile gelten. Beim Anstecken ist der ESP kurz offen, bevor sein
 * erster Status kommt – ohne die Pause blitzte der Wegweiser bei jedem Verbinden auf.
 *
 * Das Ende der Stille gilt sofort: Meldet sich der ESP, soll der Hinweis gleich verschwinden.
 */
@OptIn(ExperimentalCoroutinesApi::class)
fun Flow<Boolean>.settled(graceMs: Long): Flow<Boolean> = transformLatest { silent ->
    if (!silent) {
        emit(false)
        return@transformLatest
    }
    delay(graceMs)
    emit(true)
}.distinctUntilChanged()
