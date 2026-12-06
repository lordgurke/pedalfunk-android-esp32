// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.alert

import android.app.KeyguardManager
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.media.AudioAttributes
import android.media.AudioFocusRequest
import android.media.AudioManager
import android.media.ToneGenerator
import android.os.Looper
import android.os.PowerManager
import android.os.Handler
import android.os.SystemClock
import android.os.VibrationAttributes
import android.os.VibrationEffect
import android.os.VibratorManager
import android.speech.tts.TextToSpeech
import android.speech.tts.UtteranceProgressListener
import androidx.core.app.NotificationCompat
import app.pedalfunk.esp32.R
import app.pedalfunk.esp32.ui.MainActivity
import java.util.Locale
import java.util.UUID

/**
 * Setzt AlertActions um: Sprachausgabe (mit Ducking wie eine Navigationsansage), Ton,
 * Vibration und Benachrichtigung.
 *
 * Aufwecken und Banner sind getrennt einstellbar, hängen bei Android aber an derselben Benachrichtigung:
 * Mit Full-Screen-Intent zeigt das System bei ausgeschaltetem oder gesperrtem Bildschirm das Lagebild im
 * Vollbild, bei eingeschaltetem ein Banner. Deshalb entscheidet der Zustand des Bildschirms, ob die
 * Benachrichtigung überhaupt abgesetzt wird und ob der Full-Screen-Intent daran hängt.
 */
class AlertOutput(
    private val context: Context,
    private val showBanner: () -> Boolean = { true },
    private val wakeScreen: () -> Boolean = { true },
) {
    private val powerManager = context.getSystemService(PowerManager::class.java)
    private val keyguardManager = context.getSystemService(KeyguardManager::class.java)
    private val audioManager = context.getSystemService(AudioManager::class.java)
    private val vibrator = context.getSystemService(VibratorManager::class.java).defaultVibrator
    private val notificationManager = context.getSystemService(NotificationManager::class.java)
    private val audioAttributes = AudioAttributes.Builder()
        .setUsage(AudioAttributes.USAGE_ASSISTANCE_NAVIGATION_GUIDANCE)
        .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH)
        .build()
    private val focusRequest = AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN_TRANSIENT_MAY_DUCK)
        .setAudioAttributes(audioAttributes)
        .build()
    private var toneGenerator: ToneGenerator? = null
    private val pulseHandler = Handler(Looper.getMainLooper())
    private var ttsReady = false
    private var closed = false
    // Piepsen nach Abstand: aktuelles Muster, wann es zuletzt bestätigt wurde und wann der nächste Ton fällig ist
    private var proximity: BeepPattern? = null
    private var proximityConfirmedAt = 0L
    private var nextProximityBeepAt = 0L
    private val proximityBeep = Runnable { beepForProximity() }

    private val tts: TextToSpeech = TextToSpeech(context) { status ->
        ttsReady = status == TextToSpeech.SUCCESS
        if (ttsReady) {
            tts.setLanguage(Locale.GERMAN)
            tts.setAudioAttributes(audioAttributes)
            tts.setSpeechRate(1.15f)
        }
    }

    init {
        tts.setOnUtteranceProgressListener(object : UtteranceProgressListener() {
            override fun onStart(utteranceId: String?) {}
            override fun onDone(utteranceId: String?) = releaseFocusIfIdle()
            @Deprecated("Deprecated in Java")
            override fun onError(utteranceId: String?) = releaseFocusIfIdle()
        })
        /*
         * Die Benachrichtigung soll nur einblenden: Ton und Vibration macht die App selbst.
         * Ton und Vibration eines Kanals lassen sich nach dem Anlegen nicht mehr ändern –
         * deshalb ein neuer Kanal, der alte (mit Systemton) wird entfernt.
         */
        notificationManager.deleteNotificationChannel(LEGACY_WARNING_CHANNEL)
        notificationManager.createNotificationChannel(
            NotificationChannel(WARNING_CHANNEL, context.getString(R.string.channel_warnings), NotificationManager.IMPORTANCE_HIGH).apply {
                setSound(null, null)
                enableVibration(false)
            }
        )
    }

    fun perform(action: AlertAction) {
        action.vibration?.let(::vibrate)
        val toneMillis = action.tone?.let(::beep) ?: 0
        // Die Ansage beginnt erst nach dem Ton (der pulsierende Hinweiston läuft dagegen unter der Ansage weiter)
        action.speech?.let { speak(it, action.urgent, toneMillis) }
        action.notification?.let(::notify)
    }

    fun speak(text: String, urgent: Boolean = false, leadingSilenceMillis: Int = 0) {
        if (!ttsReady) return
        audioManager.requestAudioFocus(focusRequest)
        var queueMode = if (urgent) TextToSpeech.QUEUE_FLUSH else TextToSpeech.QUEUE_ADD
        if (leadingSilenceMillis > 0) {
            tts.playSilentUtterance(leadingSilenceMillis.toLong(), queueMode, UUID.randomUUID().toString())
            queueMode = TextToSpeech.QUEUE_ADD
        }
        tts.speak(text, queueMode, null, UUID.randomUUID().toString())
    }

    private fun releaseFocusIfIdle() {
        if (!tts.isSpeaking) {
            audioManager.abandonAudioFocusRequest(focusRequest)
        }
    }

    private fun vibrate(kind: Vibration) {
        val pattern = when (kind) {
            Vibration.CAUTION -> longArrayOf(0, 250)
            Vibration.DANGER -> longArrayOf(0, 150, 100, 150, 100, 300)
        }
        vibrator.vibrate(VibrationEffect.createWaveform(pattern, -1), VibrationAttributes.createForUsage(VibrationAttributes.USAGE_ALARM))
    }

    /**
     * @return Dauer des Tons in Millisekunden
     */
    private fun beep(tone: Tone): Int {
        val generator = toneGenerator ?: ToneGenerator(AudioManager.STREAM_ALARM, 90).also { toneGenerator = it }
        if (tone == Tone.ATTENTION) {
            // Pulsierend: mehrere kurze Töne nacheinander; die Ansage wartet nicht darauf
            repeat(ATTENTION_PULSES) { pulse ->
                pulseHandler.postDelayed(
                    { generator.startTone(ToneGenerator.TONE_PROP_BEEP, ATTENTION_PULSE_MILLIS) },
                    pulse * ATTENTION_PULSE_INTERVAL_MILLIS,
                )
            }
            return 0
        }
        val (toneType, durationMillis) = when (tone) {
            Tone.ATTENTION -> error("oben behandelt")
            // Kurzer, heller Hinweiston
            Tone.INFO -> ToneGenerator.TONE_PROP_BEEP to INFO_TONE_MILLIS
            // Harter Dreiklang – soll sich deutlich vom Hinweiston abheben
            Tone.ALARM -> ToneGenerator.TONE_SUP_ERROR to ALARM_TONE_MILLIS
            // Doppelton: weder Hinweis noch Alarm, sondern "da kommt was Breites"
            Tone.ONCOMING -> ToneGenerator.TONE_PROP_ACK to ONCOMING_TONE_MILLIS
        }
        generator.startTone(toneType, durationMillis)
        return durationMillis
    }

    /**
     * Piepsen nach Abstand ein-, um- oder ausschalten (null). Muss mit jedem Lagebild neu bestätigt werden:
     * Bleibt das Lagebild aus, verstummt das Piepsen von selbst.
     */
    fun setProximity(pattern: BeepPattern?) {
        pulseHandler.post {
            if (closed) return@post
            val now = SystemClock.elapsedRealtime()
            val wasRunning = proximity != null
            proximity = pattern
            proximityConfirmedAt = now
            if (pattern == null) {
                pulseHandler.removeCallbacks(proximityBeep)
            } else if (!wasRunning || nextProximityBeepAt - now > pattern.intervalMillis) {
                /*
                 * Der erste Ton kommt nach einem Intervall – den Beginn einer Warnung macht schon der Ton
                 * des Ereignisses hörbar. Wird der Takt schneller, zieht der nächste Ton nach vorn.
                 */
                scheduleProximityBeep(now + pattern.intervalMillis)
            }
        }
    }

    private fun scheduleProximityBeep(at: Long) {
        nextProximityBeepAt = at
        pulseHandler.removeCallbacks(proximityBeep)
        pulseHandler.postDelayed(proximityBeep, (at - SystemClock.elapsedRealtime()).coerceAtLeast(0))
    }

    private fun beepForProximity() {
        val pattern = proximity ?: return
        val now = SystemClock.elapsedRealtime()
        if (closed || now - proximityConfirmedAt > PROXIMITY_STALE_MILLIS) {
            proximity = null
            return
        }
        val generator = toneGenerator ?: ToneGenerator(AudioManager.STREAM_ALARM, 90).also { toneGenerator = it }
        if (pattern.alarm) {
            generator.startTone(ToneGenerator.TONE_SUP_ERROR, ALARM_TONE_MILLIS)
        } else {
            generator.startTone(ToneGenerator.TONE_PROP_BEEP, PROXIMITY_BEEP_MILLIS)
        }
        scheduleProximityBeep(now + pattern.intervalMillis)
    }

    private fun notify(text: String) {
        if (text.isEmpty()) {
            notificationManager.cancel(WARNING_NOTIFICATION_ID)
            return
        }
        // In diesen Zuständen startet das System den Full-Screen-Intent, sonst macht es daraus ein Banner
        val screenIdle = !powerManager.isInteractive || keyguardManager.isKeyguardLocked
        val wake = wakeScreen() && screenIdle
        if (!wake && !showBanner()) return
        // Liegt eine Unterseite (Einstellungen, Debug) obenauf, soll trotzdem das Lagebild erscheinen
        val showSituation = PendingIntent.getActivity(
            context, WAKE_REQUEST,
            Intent(context, MainActivity::class.java)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TOP or Intent.FLAG_ACTIVITY_SINGLE_TOP),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
        )
        val builder = NotificationCompat.Builder(context, WARNING_CHANNEL)
            .setSmallIcon(R.drawable.ic_notification)
            .setContentTitle(text)
            .setPriority(NotificationCompat.PRIORITY_MAX)
            .setCategory(NotificationCompat.CATEGORY_ALARM)
            .setVisibility(NotificationCompat.VISIBILITY_PUBLIC)
            .setContentIntent(showSituation)
            .setTimeoutAfter(10_000)
            .setOnlyAlertOnce(false)
        if (wake) {
            // Ohne die Freigabe "Vollbild-Benachrichtigungen" bleibt der Bildschirm aus (nur Eintrag auf dem Sperrbildschirm)
            builder.setFullScreenIntent(showSituation, true)
        }
        notificationManager.notify(WARNING_NOTIFICATION_ID, builder.build())
    }

    fun shutdown() {
        closed = true
        proximity = null
        tts.stop()
        tts.shutdown()
        pulseHandler.removeCallbacksAndMessages(null)
        toneGenerator?.release()
        audioManager.abandonAudioFocusRequest(focusRequest)
        notificationManager.cancel(WARNING_NOTIFICATION_ID)
    }

    companion object {
        const val WARNING_CHANNEL = "warnings_silent"
        private const val LEGACY_WARNING_CHANNEL = "warnings"
        private const val WARNING_NOTIFICATION_ID = 2
        private const val WAKE_REQUEST = 2
        private const val INFO_TONE_MILLIS = 150
        private const val ALARM_TONE_MILLIS = 450
        private const val ONCOMING_TONE_MILLIS = 300
        private const val ATTENTION_PULSES = 4
        private const val ATTENTION_PULSE_MILLIS = 90
        private const val ATTENTION_PULSE_INTERVAL_MILLIS = 220L
        private const val PROXIMITY_BEEP_MILLIS = 70
        // So lange ohne neues Lagebild, dann verstummt das Piepsen
        private const val PROXIMITY_STALE_MILLIS = 2_000L
    }
}
