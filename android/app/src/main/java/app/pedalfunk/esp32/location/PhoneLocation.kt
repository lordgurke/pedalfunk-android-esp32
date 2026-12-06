// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.location

import android.annotation.SuppressLint
import android.content.Context
import android.location.Location
import android.os.Looper
import android.os.SystemClock
import com.google.android.gms.location.LocationCallback
import com.google.android.gms.location.LocationRequest
import com.google.android.gms.location.LocationResult
import com.google.android.gms.location.LocationServices
import com.google.android.gms.location.Priority
import app.pedalfunk.esp32.protocol.EgoMessage

/**
 * Smartphone-GPS als Positionsquelle für its-rx – nur aktiv, solange der Pi keinen eigenen GNSS-Fix hat.
 * Berechtigung (ACCESS_FINE_LOCATION) prüft der Aufrufer.
 */
@SuppressLint("MissingPermission")
class PhoneLocation(context: Context, private val onPosition: (EgoMessage) -> Unit) {
    private val client = LocationServices.getFusedLocationProviderClient(context)
    private var running = false

    private val callback = object : LocationCallback() {
        override fun onLocationResult(result: LocationResult) {
            result.lastLocation?.let { onPosition(toEgo(it)) }
        }
    }

    fun start() {
        if (running) return
        val request = LocationRequest.Builder(Priority.PRIORITY_HIGH_ACCURACY, 1_000)
            .setMinUpdateIntervalMillis(500)
            .setWaitForAccurateLocation(false)
            .build()
        client.requestLocationUpdates(request, callback, Looper.getMainLooper())
        running = true
    }

    fun stop() {
        if (!running) return
        client.removeLocationUpdates(callback)
        running = false
    }

    val isRunning: Boolean get() = running

    companion object {
        /**
         * Alter statt Uhrzeit: monotone Uhr, unabhängig von der (evtl. falschen) Uhr des Pi
         */
        fun toEgo(location: Location): EgoMessage = EgoMessage(
            latitudeDeg = location.latitude,
            longitudeDeg = location.longitude,
            speedMps = if (location.hasSpeed()) location.speed.toDouble() else null,
            headingDeg = if (location.hasBearing()) location.bearing.toDouble() else null,
            accuracyMeters = if (location.hasAccuracy()) location.accuracy.toDouble() else null,
            ageMs = ((SystemClock.elapsedRealtimeNanos() - location.elapsedRealtimeNanos) / 1_000_000).coerceAtLeast(0),
        )
    }
}
