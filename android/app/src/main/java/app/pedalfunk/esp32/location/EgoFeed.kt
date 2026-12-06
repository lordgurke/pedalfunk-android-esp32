// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.location

import android.content.Context
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import kotlin.math.abs
import app.pedalfunk.esp32.protocol.EgoMessage
import app.pedalfunk.esp32.settings.HeadingSource
import app.pedalfunk.esp32.settings.WarnerSettings

enum class EgoFeedMode { OFF, PHONE, SIMULATED }

/**
 * Liefert die Positionsmeldungen für its-rx: Smartphone-GPS (optional mit Gyroskop-Kurs)
 * oder – zum Testen – eine fest eingestellte Position.
 *
 * Alle Aufrufe auf dem Main-Thread.
 */
class EgoFeed(context: Context, private val onTurn: (Turn) -> Unit = {}, private val onEgo: (EgoMessage) -> Unit) {
    private val handler = Handler(Looper.getMainLooper())
    private val fusion = HeadingFusion()
    private val turnDetector = TurnDetector()
    private var lastSpeedMps: Double? = null
    private val forwardAcceleration = ForwardAcceleration()
    private val motionSensors = MotionSensors(
        context,
        onYawRate = { yawRate, sensorNanos ->
            fusion.onGyro(yawRate, sensorNanos)
            // Geglättete Drehrate: Lenkerwackeln soll keine Kurve sein
            reportTurn(turnDetector.update(fusion.yawRateDegPerSec() ?: 0.0, lastSpeedMps, sensorNanos))
        },
        onGravity = { forwardAcceleration.onGravity(it) },
        onAccelerometer = { values, sensorNanos ->
            forwardAcceleration.onAccelerometer(values, sensorNanos)
            resendOnAccelerationChange(sensorNanos)
        },
    )
    private val phoneLocation = PhoneLocation(context) { location ->
        lastSpeedMps = location.speedMps
        val now = SystemClock.elapsedRealtimeNanos()
        forwardAcceleration.onGnssSpeed(location.speedMps, now - location.ageMs * NANOS_PER_MILLI)
        send(fuse(location), now)
    }

    // Letzte Meldung ohne Beschleunigung, dazu Zeitpunkt ihres Fixes – zum Nachschicken mit frischem Wert
    private var lastEgo: EgoMessage? = null
    private var lastEgoFixNanos = 0L
    private var lastSendNanos = 0L
    private var lastSentAcceleration: Double? = null
    private var reportedTurn = Turn.NONE
    private var settings = WarnerSettings()

    var mode = EgoFeedMode.OFF
        private set

    private val simulationTick = object : Runnable {
        override fun run() {
            onEgo(simulatedEgo(settings))
            handler.postDelayed(this, SIMULATION_INTERVAL_MS)
        }
    }

    /**
     * @param needed its-rx braucht eine Position vom Smartphone (kein eigener GNSS-Fix)
     * @param locationPermitted Standort-Berechtigung liegt vor
     */
    fun update(needed: Boolean, locationPermitted: Boolean, newSettings: WarnerSettings) {
        settings = newSettings
        val target = when {
            !needed -> EgoFeedMode.OFF
            newSettings.simulation.enabled -> EgoFeedMode.SIMULATED
            locationPermitted -> EgoFeedMode.PHONE
            else -> EgoFeedMode.OFF
        }
        if (target != mode) {
            stopSources()
            when (target) {
                EgoFeedMode.SIMULATED -> handler.post(simulationTick)
                EgoFeedMode.PHONE -> phoneLocation.start()
                EgoFeedMode.OFF -> {}
            }
            mode = target
        }
        // Sensoren nur, wenn sie gebraucht werden
        val gyroWanted = mode == EgoFeedMode.PHONE && settings.headingSource == HeadingSource.FUSED
        val accelerometerWanted = mode == EgoFeedMode.PHONE && settings.useAcceleration
        motionSensors.update(gyro = gyroWanted, accelerometer = accelerometerWanted)
        if (!gyroWanted) {
            fusion.reset()
            clearTurn()
        }
        if (!accelerometerWanted) {
            forwardAcceleration.reset()
            lastSentAcceleration = null
        }
        if (mode != EgoFeedMode.PHONE) lastEgo = null
    }

    /**
     * Meldung abschicken, mit der Beschleunigung von jetzt (falls der Sensor bestätigt ist)
     */
    private fun send(ego: EgoMessage, nowNanos: Long) {
        lastEgo = ego
        lastEgoFixNanos = nowNanos - ego.ageMs * NANOS_PER_MILLI
        lastSendNanos = nowNanos
        val acceleration = if (settings.useAcceleration) forwardAcceleration.value(nowNanos) else null
        lastSentAcceleration = acceleration
        onEgo(ego.copy(accelerationMps2 = acceleration))
    }

    /**
     * Fixe kommen nur einmal je Sekunde. Ändert sich die Beschleunigung deutlich (Bremsen, Anfahren), geht die letzte
     * Position mit dem frischen Wert sofort noch einmal raus – its-rx rechnet sie anhand des Alters hoch.
     */
    private fun resendOnAccelerationChange(nowNanos: Long) {
        val ego = lastEgo ?: return
        if (mode != EgoFeedMode.PHONE || !settings.useAcceleration) return
        val acceleration = forwardAcceleration.value(nowNanos) ?: return
        val previous = lastSentAcceleration
        if (previous != null && abs(acceleration - previous) < RESEND_CHANGE_MPS2) return
        if (nowNanos - lastSendNanos < RESEND_INTERVAL_NANOS) return
        val ageMs = (nowNanos - lastEgoFixNanos) / NANOS_PER_MILLI
        if (ageMs > RESEND_MAX_AGE_MS) return
        send(ego.copy(ageMs = ageMs), nowNanos)
    }

    private fun reportTurn(turn: Turn) {
        if (turn != reportedTurn) {
            reportedTurn = turn
            onTurn(turn)
        }
    }

    private fun clearTurn() {
        turnDetector.reset()
        lastSpeedMps = null
        reportTurn(Turn.NONE)
    }

    fun stop() {
        stopSources()
        motionSensors.stop()
        fusion.reset()
        forwardAcceleration.reset()
        lastEgo = null
        lastSentAcceleration = null
        clearTurn()
        mode = EgoFeedMode.OFF
    }

    private fun stopSources() {
        handler.removeCallbacks(simulationTick)
        phoneLocation.stop()
    }

    private fun fuse(ego: EgoMessage): EgoMessage {
        if (settings.headingSource != HeadingSource.FUSED) return ego
        val now = SystemClock.elapsedRealtimeNanos()
        fusion.onGnss(ego.headingDeg, ego.speedMps, now)
        return applyFusion(ego, fusion, now)
    }

    companion object {
        private const val SIMULATION_INTERVAL_MS = 1_000L
        private const val NANOS_PER_MILLI = 1_000_000L
        // Nachschicken bei so viel Änderung, höchstens viermal je Sekunde und nur mit nicht zu altem Fix
        private const val RESEND_CHANGE_MPS2 = 0.5
        private const val RESEND_INTERVAL_NANOS = 250_000_000L
        private const val RESEND_MAX_AGE_MS = 2_000L

        fun simulatedEgo(settings: WarnerSettings): EgoMessage = EgoMessage(
            latitudeDeg = settings.simulation.latitudeDeg,
            longitudeDeg = settings.simulation.longitudeDeg,
            speedMps = settings.simulation.speedKmh / 3.6,
            headingDeg = settings.simulation.headingDeg,
            accuracyMeters = 1.0,
            ageMs = 0,
            yawRateDegPerSec = 0.0,
            headingTrusted = true,
            simulated = true,
        )

        /**
         * Ersetzt den GNSS-Kurs durch den fusionierten, sobald der verlässlich ist; sonst bleibt die Meldung wie sie war
         */
        fun applyFusion(ego: EgoMessage, fusion: HeadingFusion, clockNanos: Long): EgoMessage {
            val heading = fusion.headingDeg()
            return if (heading != null && fusion.isTrusted(clockNanos)) {
                ego.copy(headingDeg = heading, yawRateDegPerSec = fusion.yawRateDegPerSec(), headingTrusted = true)
            } else {
                ego.copy(yawRateDegPerSec = fusion.yawRateDegPerSec())
            }
        }
    }
}
