// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.ui

import app.pedalfunk.esp32.R
import app.pedalfunk.esp32.settings.TravelMode

/**
 * Piktogramm nach StVO – bewusst nicht das Symbol der eigenen Position im Lagebild
 */
fun TravelMode.iconResource(): Int = when (this) {
    TravelMode.BICYCLE -> R.drawable.ic_mode_bicycle
    TravelMode.E_SCOOTER -> R.drawable.ic_mode_e_scooter
    TravelMode.PEDESTRIAN -> R.drawable.ic_mode_pedestrian
    TravelMode.CAR -> R.drawable.ic_mode_car
    TravelMode.MOTORCYCLE -> R.drawable.ic_mode_motorcycle
}

fun TravelMode.labelResource(): Int = when (this) {
    TravelMode.BICYCLE -> R.string.mode_bicycle
    TravelMode.E_SCOOTER -> R.string.mode_e_scooter
    TravelMode.PEDESTRIAN -> R.string.mode_pedestrian
    TravelMode.CAR -> R.string.mode_car
    TravelMode.MOTORCYCLE -> R.string.mode_motorcycle
}
