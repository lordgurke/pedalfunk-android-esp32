// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.location

import android.content.Context
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import kotlin.math.sqrt

/**
 * Drehrate des Rads um die Hochachse aus Gyroskop und Schwerkraftsensor, dazu auf Wunsch die Rohwerte
 * des Accelerometers (für die Längsbeschleunigung, siehe ForwardAcceleration).
 *
 * Die Drehung wird auf die Schwerkraftrichtung projiziert – wie das Smartphone am Lenker
 * geneigt ist, spielt damit keine Rolle.
 */
class MotionSensors(
    context: Context,
    private val onYawRate: (yawRateDegPerSec: Double, sensorNanos: Long) -> Unit,
    private val onGravity: (gravity: FloatArray) -> Unit = {},
    private val onAccelerometer: (values: FloatArray, sensorNanos: Long) -> Unit = { _, _ -> },
) {
    private val sensorManager = context.getSystemService(SensorManager::class.java)
    private val gyroscope: Sensor? = sensorManager.getDefaultSensor(Sensor.TYPE_GYROSCOPE)
    private val gravitySensor: Sensor? = sensorManager.getDefaultSensor(Sensor.TYPE_GRAVITY)
    private val accelerometer: Sensor? = sensorManager.getDefaultSensor(Sensor.TYPE_ACCELEROMETER)
    private val gravity = FloatArray(3)
    private var hasGravity = false
    private var gyroRunning = false
    private var accelerometerRunning = false
    private val gravityNeeded: Boolean get() = gyroRunning || accelerometerRunning

    val isAvailable: Boolean get() = gyroscope != null && gravitySensor != null
    val isAccelerometerAvailable: Boolean get() = accelerometer != null && gravitySensor != null

    private val listener = object : SensorEventListener {
        override fun onSensorChanged(event: SensorEvent) {
            when (event.sensor.type) {
                Sensor.TYPE_GRAVITY -> {
                    event.values.copyInto(gravity, 0, 0, 3)
                    hasGravity = true
                    onGravity(gravity)
                }
                Sensor.TYPE_GYROSCOPE -> if (hasGravity) {
                    yawRateDegPerSec(event.values, gravity)?.let { onYawRate(it, event.timestamp) }
                }
                Sensor.TYPE_ACCELEROMETER -> if (hasGravity) onAccelerometer(event.values, event.timestamp)
            }
        }

        override fun onAccuracyChanged(sensor: Sensor?, accuracy: Int) {}
    }

    /**
     * Schaltet die Sensoren passend ein bzw. aus; jeder läuft nur, wenn er gebraucht wird
     */
    fun update(gyro: Boolean, accelerometer: Boolean) {
        val wantGyro = gyro && isAvailable
        val wantAccelerometer = accelerometer && isAccelerometerAvailable
        val hadGravity = gravityNeeded
        if (wantGyro != gyroRunning) {
            if (wantGyro) sensorManager.registerListener(listener, gyroscope, SAMPLING_PERIOD_MICROS)
            else sensorManager.unregisterListener(listener, gyroscope)
            gyroRunning = wantGyro
        }
        if (wantAccelerometer != accelerometerRunning) {
            if (wantAccelerometer) sensorManager.registerListener(listener, this.accelerometer, SAMPLING_PERIOD_MICROS)
            else sensorManager.unregisterListener(listener, this.accelerometer)
            accelerometerRunning = wantAccelerometer
        }
        if (gravityNeeded && !hadGravity) {
            sensorManager.registerListener(listener, gravitySensor, SAMPLING_PERIOD_MICROS)
        } else if (!gravityNeeded && hadGravity) {
            sensorManager.unregisterListener(listener, gravitySensor)
            hasGravity = false
        }
    }

    fun stop() = update(gyro = false, accelerometer = false)

    companion object {
        // 50 Hz reichen für Lenkbewegungen und schonen den Akku
        private const val SAMPLING_PERIOD_MICROS = 20_000
        private const val MINIMUM_GRAVITY = 1.0f

        /**
         * Drehrate um die Hochachse in °/s, positiv = nach links; null, wenn die Schwerkraftrichtung unbrauchbar ist
         *
         * @param gyro Gyroskop in rad/s, Geräteachsen
         * @param gravity Schwerkraftsensor in m/s², Geräteachsen (zeigt nach oben)
         */
        fun yawRateDegPerSec(gyro: FloatArray, gravity: FloatArray): Double? {
            val length = sqrt(gravity[0] * gravity[0] + gravity[1] * gravity[1] + gravity[2] * gravity[2])
            if (length <= MINIMUM_GRAVITY) return null
            // Drehung um "oben" ist positiv gegen den Uhrzeigersinn
            val aroundUp = (gyro[0] * gravity[0] + gyro[1] * gravity[1] + gyro[2] * gravity[2]) / length
            return Math.toDegrees(aroundUp.toDouble())
        }
    }
}
