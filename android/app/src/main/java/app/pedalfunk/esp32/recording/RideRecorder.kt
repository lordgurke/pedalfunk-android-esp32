// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.recording

import android.annotation.SuppressLint
import android.content.Context
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import android.location.Location
import android.os.Build
import android.os.Handler
import android.os.HandlerThread
import android.os.SystemClock
import android.util.Log
import com.google.android.gms.location.LocationCallback
import com.google.android.gms.location.LocationRequest
import com.google.android.gms.location.LocationResult
import com.google.android.gms.location.LocationServices
import com.google.android.gms.location.Priority
import app.pedalfunk.esp32.BuildConfig
import app.pedalfunk.esp32.location.HeadingFusion
import app.pedalfunk.esp32.location.MotionSensors
import app.pedalfunk.esp32.location.Turn
import app.pedalfunk.esp32.location.TurnDetector
import java.io.BufferedWriter
import java.io.File
import java.io.FileOutputStream
import java.io.OutputStreamWriter
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.zip.GZIPOutputStream

/**
 * Stand der laufenden Aufzeichnung für die Oberfläche
 */
data class RecordingState(
    val fileName: String,
    val startedAtElapsedMillis: Long,
    val gnssFixes: Int = 0,
    val markers: Int = 0,
    val lastMark: String? = null,
    // Ohne Standort-Berechtigung enthält die Aufzeichnung nur Sensordaten
    val hasLocation: Boolean = true,
)

/**
 * Zeichnet eine Fahrt zum späteren Auswerten auf: Standort, Gyroskop, Beschleunigung, Schwerkraft und was die App
 * daraus ableitet (Kurs, Drehrate, Kurve). Braucht keine Verbindung zum Warner.
 *
 * Sensoren, Standort und Schreiben laufen auf einem eigenen Thread; start/stop/mark dürfen von überall kommen.
 */
class RideRecorder(private val context: Context, private val onState: (RecordingState?) -> Unit) {
    private val thread = HandlerThread("ride-recorder").apply { start() }
    private val handler = Handler(thread.looper)
    private val sensorManager = context.getSystemService(SensorManager::class.java)
    private val locationClient = LocationServices.getFusedLocationProviderClient(context)
    private val fusion = HeadingFusion()
    private val turnDetector = TurnDetector()
    private val gravity = FloatArray(3)
    private var hasGravity = false
    private var lastSpeedMps: Double? = null
    private var writer: BufferedWriter? = null
    private var state: RecordingState? = null
    private var lastFlushMillis = 0L

    private val sensorListener = object : SensorEventListener {
        override fun onSensorChanged(event: SensorEvent) {
            val values = event.values
            when (event.sensor.type) {
                Sensor.TYPE_GYROSCOPE -> {
                    write(RideLog.vector('R', event.timestamp, values[0], values[1], values[2]))
                    val yawRate = if (hasGravity) MotionSensors.yawRateDegPerSec(values, gravity) else null
                    if (yawRate != null) {
                        fusion.onGyro(yawRate, event.timestamp)
                        val before = turnDetector.turn
                        val turn = turnDetector.update(fusion.yawRateDegPerSec() ?: 0.0, lastSpeedMps, event.timestamp)
                        if (turn != before) {
                            write(RideLog.turn(event.timestamp, turnKey(turn)))
                        }
                    }
                }
                Sensor.TYPE_ACCELEROMETER -> write(RideLog.vector('A', event.timestamp, values[0], values[1], values[2]))
                Sensor.TYPE_GRAVITY -> {
                    values.copyInto(gravity, 0, 0, 3)
                    hasGravity = true
                    write(RideLog.vector('V', event.timestamp, values[0], values[1], values[2]))
                }
            }
        }

        override fun onAccuracyChanged(sensor: Sensor?, accuracy: Int) {}
    }

    private val locationCallback = object : LocationCallback() {
        override fun onLocationResult(result: LocationResult) {
            result.locations.forEach(::onLocation)
        }
    }

    private fun onLocation(location: Location) {
        val nanos = location.elapsedRealtimeNanos
        val speed = if (location.hasSpeed()) location.speed.toDouble() else null
        val bearing = if (location.hasBearing()) location.bearing.toDouble() else null
        lastSpeedMps = speed
        write(RideLog.gnss(
            nanos, location.latitude, location.longitude, speed, bearing,
            if (location.hasAccuracy()) location.accuracy.toDouble() else null,
            if (location.hasSpeedAccuracy()) location.speedAccuracyMetersPerSecond.toDouble() else null,
            if (location.hasBearingAccuracy()) location.bearingAccuracyDegrees.toDouble() else null,
            if (location.hasAltitude()) location.altitude else null,
        ))
        fusion.onGnss(bearing, speed, nanos)
        write(RideLog.derived(nanos, fusion.headingDeg(), fusion.isTrusted(nanos), fusion.yawRateDegPerSec(), turnKey(turnDetector.turn)))
        publish { it.copy(gnssFixes = it.gnssFixes + 1) }
    }

    /**
     * @param locationPermitted Standort-Berechtigung liegt vor; ohne sie werden nur die Sensoren aufgezeichnet
     */
    @SuppressLint("MissingPermission")
    fun start(locationPermitted: Boolean) = handler.post {
        if (writer != null) return@post
        try {
            val directory = directory(context).apply { mkdirs() }
            val file = File(directory, "ride-${SimpleDateFormat("yyyyMMdd-HHmmss", Locale.ROOT).format(Date())}.csv.gz")
            // syncFlush: Nach jedem flush() ist die Datei bis dorthin lesbar, auch wenn die App danach abgeschossen wird
            writer = BufferedWriter(OutputStreamWriter(GZIPOutputStream(FileOutputStream(file), 8192, true), Charsets.UTF_8))
            write(RideLog.HEADER)
            write(RideLog.start(System.currentTimeMillis(), SystemClock.elapsedRealtimeNanos(),
                                "${Build.MANUFACTURER} ${Build.MODEL}", BuildConfig.VERSION_NAME))
            fusion.reset()
            turnDetector.reset()
            hasGravity = false
            lastSpeedMps = null
            for (type in intArrayOf(Sensor.TYPE_GYROSCOPE, Sensor.TYPE_ACCELEROMETER, Sensor.TYPE_GRAVITY)) {
                sensorManager.getDefaultSensor(type)?.let { sensorManager.registerListener(sensorListener, it, SAMPLING_PERIOD_MICROS, handler) }
            }
            if (locationPermitted) {
                val request = LocationRequest.Builder(Priority.PRIORITY_HIGH_ACCURACY, 1_000)
                    .setMinUpdateIntervalMillis(500)
                    .setWaitForAccurateLocation(false)
                    .build()
                locationClient.requestLocationUpdates(request, locationCallback, thread.looper)
            }
            state = RecordingState(file.name, SystemClock.elapsedRealtime(), hasLocation = locationPermitted)
            onState(state)
        } catch (error: Exception) {
            Log.e(TAG, "Aufzeichnung lässt sich nicht starten", error)
            close()
        }
    }

    fun stop() = handler.post { close() }

    fun mark(mark: String) = handler.post {
        if (writer == null || mark !in RideLog.MARKS) return@post
        write(RideLog.marker(SystemClock.elapsedRealtimeNanos(), mark))
        flush()
        publish { it.copy(markers = it.markers + 1, lastMark = mark) }
    }

    /** Beendet die Aufzeichnung und den Thread; danach ist der Recorder nicht mehr benutzbar */
    fun shutdown() {
        handler.post { close() }
        thread.quitSafely()
    }

    private fun close() {
        sensorManager.unregisterListener(sensorListener)
        locationClient.removeLocationUpdates(locationCallback)
        runCatching { writer?.close() }
        writer = null
        if (state != null) {
            state = null
            onState(null)
        }
    }

    private fun write(line: String) {
        val target = writer ?: return
        try {
            target.write(line)
            target.newLine()
            val now = SystemClock.elapsedRealtime()
            if (now - lastFlushMillis >= FLUSH_INTERVAL_MILLIS) {
                lastFlushMillis = now
                target.flush()
            }
        } catch (error: Exception) {
            // Speicher voll o.ä.: sauber beenden statt bei jedem Messwert erneut zu scheitern
            Log.e(TAG, "Aufzeichnung abgebrochen", error)
            close()
        }
    }

    private fun flush() {
        runCatching { writer?.flush() }
    }

    private fun publish(change: (RecordingState) -> RecordingState) {
        state = state?.let(change)
        onState(state)
    }

    companion object {
        private const val TAG = "RideRecorder"
        // 50 Hz wie im Fahrbetrieb
        private const val SAMPLING_PERIOD_MICROS = 20_000
        private const val FLUSH_INTERVAL_MILLIS = 5_000L

        fun directory(context: Context) = File(context.filesDir, "rides")

        /** Aufzeichnungen, neueste zuerst */
        fun recordings(context: Context): List<File> =
            directory(context).listFiles { file -> file.isFile && file.name.endsWith(".csv.gz") }
                ?.sortedByDescending { it.name } ?: emptyList()

        fun turnKey(turn: Turn): String = when (turn) {
            Turn.LEFT -> "left"
            Turn.RIGHT -> "right"
            Turn.NONE -> "none"
        }
    }
}
