// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.alert

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import android.os.Handler
import android.os.Looper
import kotlin.math.PI
import kotlin.math.exp
import kotlin.math.sin

/**
 * Klick-Klack wie ein Blinker-Relais, solange eine Kurve erkannt ist. Alle Aufrufe auf dem Main-Thread.
 */
class TurnClicker {
    private val handler = Handler(Looper.getMainLooper())
    private val attributes = AudioAttributes.Builder()
        .setUsage(AudioAttributes.USAGE_ASSISTANCE_SONIFICATION)
        .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
        .build()
    private val tick = click(TICK_HERTZ)
    private val tock = click(TOCK_HERTZ)
    private var running = false
    private var nextIsTick = true

    private val beat = object : Runnable {
        override fun run() {
            if (!running) return
            play(if (nextIsTick) tick else tock)
            nextIsTick = !nextIsTick
            handler.postDelayed(this, INTERVAL_MILLIS)
        }
    }

    fun setActive(active: Boolean) {
        if (active == running) return
        running = active
        handler.removeCallbacks(beat)
        if (active) {
            nextIsTick = true
            handler.post(beat)
        }
    }

    fun shutdown() {
        setActive(false)
        tick.release()
        tock.release()
    }

    private fun play(track: AudioTrack) {
        // Statischer Puffer: vor jedem Abspielen zurück an den Anfang
        runCatching {
            track.stop()
            track.reloadStaticData()
            track.play()
        }
    }

    /**
     * Kurzer, schnell abklingender Ton – klingt wie ein Klick
     */
    private fun click(hertz: Double): AudioTrack {
        val samples = ShortArray(SAMPLE_RATE * CLICK_MILLIS / 1000) { index ->
            val seconds = index.toDouble() / SAMPLE_RATE
            (sin(2.0 * PI * hertz * seconds) * exp(-seconds / DECAY_SECONDS) * Short.MAX_VALUE * VOLUME).toInt().toShort()
        }
        val track = AudioTrack.Builder()
            .setAudioAttributes(attributes)
            .setAudioFormat(
                AudioFormat.Builder()
                    .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                    .setSampleRate(SAMPLE_RATE)
                    .setChannelMask(AudioFormat.CHANNEL_OUT_MONO)
                    .build()
            )
            .setTransferMode(AudioTrack.MODE_STATIC)
            .setBufferSizeInBytes(samples.size * 2)
            .build()
        track.write(samples, 0, samples.size)
        return track
    }

    companion object {
        private const val SAMPLE_RATE = 22_050
        private const val CLICK_MILLIS = 30
        private const val DECAY_SECONDS = 0.004
        private const val VOLUME = 0.9
        private const val TICK_HERTZ = 2_400.0
        private const val TOCK_HERTZ = 1_700.0
        // Klick und Klack im Wechsel: etwa 85 Blinktakte pro Minute wie im Auto
        private const val INTERVAL_MILLIS = 350L
    }
}
