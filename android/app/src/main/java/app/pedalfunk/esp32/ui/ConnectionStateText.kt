// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.ui

import app.pedalfunk.esp32.R
import app.pedalfunk.esp32.link.ConnectionState
import app.pedalfunk.esp32.link.LinkKind
import app.pedalfunk.esp32.service.WarnerHub

fun ConnectionState.textResource(kind: LinkKind = WarnerHub.linkKind.value): Int = when (kind) {
    LinkKind.USB -> when (this) {
        ConnectionState.STOPPED -> R.string.state_stopped
        ConnectionState.CONNECTING -> R.string.state_usb_permission
        ConnectionState.CONNECTED -> R.string.state_usb_connected
        ConnectionState.DISCONNECTED -> R.string.state_usb_disconnected
        else -> R.string.state_usb_searching
    }
    LinkKind.REPLAY -> when (this) {
        ConnectionState.STOPPED -> R.string.state_stopped
        ConnectionState.CONNECTED -> R.string.state_replay_running
        else -> R.string.state_replay_restarting
    }
}
