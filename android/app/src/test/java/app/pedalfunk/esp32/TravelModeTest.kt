// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32

import app.pedalfunk.esp32.settings.RoadUserRole
import app.pedalfunk.esp32.settings.TravelMode
import org.junit.Assert.assertEquals
import org.junit.Test

class TravelModeTest {
    @Test
    fun scooterBehavesLikeBicycleAndMotorcycleLikeCar() {
        assertEquals(RoadUserRole.CYCLIST, TravelMode.BICYCLE.role)
        assertEquals(RoadUserRole.CYCLIST, TravelMode.E_SCOOTER.role)
        assertEquals(RoadUserRole.PEDESTRIAN, TravelMode.PEDESTRIAN.role)
        assertEquals(RoadUserRole.CAR, TravelMode.CAR.role)
        assertEquals(RoadUserRole.CAR, TravelMode.MOTORCYCLE.role)
    }

    @Test
    fun storedModeWinsOverLegacyRole() {
        assertEquals(TravelMode.MOTORCYCLE, TravelMode.fromKey("motorcycle", "pedestrian"))
        assertEquals(TravelMode.E_SCOOTER, TravelMode.fromKey("eScooter"))
    }

    @Test
    fun legacyRoleSeedsTheMode() {
        assertEquals(TravelMode.CAR, TravelMode.fromKey(null, "car"))
        assertEquals(TravelMode.PEDESTRIAN, TravelMode.fromKey(null, "pedestrian"))
        assertEquals(TravelMode.BICYCLE, TravelMode.fromKey(null, "cyclist"))
    }

    @Test
    fun unknownValuesFallBackToBicycle() {
        assertEquals(TravelMode.BICYCLE, TravelMode.fromKey(null, null))
        assertEquals(TravelMode.BICYCLE, TravelMode.fromKey("hovercraft", "submarine"))
    }
}
