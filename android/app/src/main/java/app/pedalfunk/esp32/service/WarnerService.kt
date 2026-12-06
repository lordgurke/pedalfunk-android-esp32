// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.service

import android.Manifest
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.content.pm.ServiceInfo
import android.os.IBinder
import android.util.Log
import android.os.PowerManager
import androidx.core.app.NotificationCompat
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.launch
import app.pedalfunk.esp32.BuildConfig
import app.pedalfunk.esp32.R
import app.pedalfunk.esp32.alert.AlertAction
import app.pedalfunk.esp32.alert.AlertOutput
import app.pedalfunk.esp32.alert.AlertPolicy
import app.pedalfunk.esp32.alert.ProximityBeep
import app.pedalfunk.esp32.alert.TurnClicker
import app.pedalfunk.esp32.location.Turn
import app.pedalfunk.esp32.recording.RideRecorder
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.stateIn
import app.pedalfunk.esp32.alert.Phrases
import app.pedalfunk.esp32.alert.Tone
import app.pedalfunk.esp32.alert.Vibration
import app.pedalfunk.esp32.link.ConnectionState
import app.pedalfunk.esp32.link.LinkKind
import app.pedalfunk.esp32.link.WarnerLink
import app.pedalfunk.esp32.link.selectLink
import app.pedalfunk.esp32.ui.textResource
import app.pedalfunk.esp32.engine.ItsEngine
import app.pedalfunk.esp32.engine.ReceiverEngine
import app.pedalfunk.esp32.map.MapStore
import app.pedalfunk.esp32.usb.CaptureReplay
import app.pedalfunk.esp32.usb.EspUsbDevice
import app.pedalfunk.esp32.usb.UsbCaptureSession
import app.pedalfunk.esp32.usb.UsbCaptures
import app.pedalfunk.esp32.usb.UsbWarner
import app.pedalfunk.esp32.location.EgoFeed
import app.pedalfunk.esp32.location.EgoFeedMode
import app.pedalfunk.esp32.protocol.ConfigMessage
import app.pedalfunk.esp32.protocol.EgoMessage
import app.pedalfunk.esp32.protocol.EgoSource
import app.pedalfunk.esp32.protocol.EventMessage
import app.pedalfunk.esp32.map.MapDownloads
import app.pedalfunk.esp32.map.MapRegion
import app.pedalfunk.esp32.protocol.JunctionMessage
import app.pedalfunk.esp32.protocol.ProtocolMessage
import app.pedalfunk.esp32.protocol.SituationJson
import app.pedalfunk.esp32.settings.AppSettings
import app.pedalfunk.esp32.protocol.SituationMessage
import app.pedalfunk.esp32.protocol.StatusMessage
import app.pedalfunk.esp32.protocol.hexToBytes
import app.pedalfunk.esp32.ui.MainActivity
import java.io.File

/**
 * Foreground-Service: hält die Verbindung zum Empfänger (its-rx per BLE oder ESP32 am USB), setzt Events
 * in Ansagen um und liefert – solange der Pi keinen eigenen GNSS-Fix hat – die Smartphone-Position.
 */
class WarnerService : Service(), WarnerLink.Listener {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
    private lateinit var situationWanted: StateFlow<Boolean>
    // Der gerade laufende Weg zum Empfänger, null zwischen zwei Wegen
    @Volatile
    private var link: WarnerLink? = null
    // Hält die CPU wach, solange der ESP am USB liefert – sonst stockt das Lesen bei ausgeschaltetem Bildschirm
    private lateinit var usbWakeLock: PowerManager.WakeLock
    private lateinit var alertOutput: AlertOutput
    private lateinit var egoFeed: EgoFeed
    private lateinit var turnClicker: TurnClicker
    private lateinit var rideRecorder: RideRecorder
    private var currentTurn = Turn.NONE
    private val alertPolicy = AlertPolicy(
        directionStyle = { WarnerHub.settings.value.directionStyle },
        announceTrafficJam = { WarnerHub.settings.value.announceTrafficJam },
        announceSignalChange = { WarnerHub.settings.value.announceSignalChange },
        announceCrossing = { WarnerHub.settings.value.announceCrossing },
        announceWideOncoming = { WarnerHub.settings.value.announceWideOncoming },
        cautionSpeech = { WarnerHub.settings.value.cautionSpeech },
        dangerSpeech = { WarnerHub.settings.value.dangerSpeech },
        announceHazards = { WarnerHub.settings.value.announceHazards },
        showNotifications = { WarnerHub.settings.value.let { it.showNotifications || it.wakeScreen } },
    )
    private var connectionJob: Job? = null
    private var lostAnnouncement: Job? = null
    private var wasConnected = false
    // null = seit dem Verbinden noch kein Status gesehen
    private var lastRadioUp: Boolean? = null
    // Kreuzungssicht: was its-rx in dieser Verbindung zuletzt bestellt bekam (null = noch nichts) und die Geometrie dazu
    @Volatile
    private var orderedJunctionView: Boolean? = null
    // Wie beim Kreuzungsblick: Der Status meldet die Sendeerlaubnis nicht zurück
    private var orderedTransmit: Boolean? = null
    @Volatile
    private var junctionGeometry: JunctionMessage? = null

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onCreate() {
        super.onCreate()
        WarnerHub.settings.value = AppSettings.load(this)
        alertOutput = AlertOutput(
            this,
            showBanner = { WarnerHub.settings.value.showNotifications },
            wakeScreen = { WarnerHub.settings.value.wakeScreen },
        )
        turnClicker = TurnClicker()
        rideRecorder = RideRecorder(this) { state -> WarnerHub.recording.value = state }
        egoFeed = EgoFeed(this, onTurn = { turn ->
            currentTurn = turn
            syncTurnClick()
        }, onEgo = ::sendEgo)
        // Einstellungen (Kursquelle, Simulation) wirken sofort
        scope.launch(Dispatchers.Main) {
            WarnerHub.settings.collect {
                syncTurnClick()
                refreshEgoFeed()
                syncConfig()
            }
        }
        // Geladene oder gelöschte Regionen in der App ändern die Bestellung beim Pi
        MapDownloads.initialize(this)
        // Lagebild mit App im Vordergrund – und im Hintergrund, solange vor einem Fahrzeug gewarnt wird
        situationWanted = combine(WarnerHub.liveSituation, WarnerHub.warningActive) { visible, warning -> visible || warning }
            .stateIn(scope, SharingStarted.Eagerly, WarnerHub.liveSituation.value || WarnerHub.warningActive.value)
        usbWakeLock = getSystemService(PowerManager::class.java)
            .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "pedalfunk:usb")
            .apply { setReferenceCounted(false) }
        // Neue oder gelöschte Karten: die Engine am USB liest sie neu ein (der Pi sieht selbst nach)
        scope.launch { WarnerHub.mapRevision.collect { (link as? UsbWarner)?.rescanMaps() } }
        WarnerHub.engineDiagnostics = { (link as? UsbWarner)?.diagnostics() }
        getSystemService(NotificationManager::class.java).createNotificationChannel(
            NotificationChannel(SERVICE_CHANNEL, getString(R.string.channel_service), NotificationManager.IMPORTANCE_LOW)
        )
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        when (intent?.action) {
            ACTION_STOP -> {
                stopSelf()
                return START_NOT_STICKY
            }
            ACTION_RECORD_START -> rideRecorder.start(hasLocationPermission())
            ACTION_RECORD_STOP -> rideRecorder.stop()
            ACTION_RECORD_MARK -> intent.getStringExtra(EXTRA_MARK)?.let(rideRecorder::mark)
            ACTION_TEST_ALERT -> testAlert(intent.getStringExtra(EXTRA_TEST_LEVEL))
        }

        if (!enterForeground(getString(R.string.state_starting))) {
            return START_NOT_STICKY
        }
        if (connectionJob == null) {
            connectionJob = scope.launch { superviseLinks() }
        }
        return START_STICKY
    }

    override fun onDestroy() {
        scope.cancel()
        usbWakeLock.release()
        WarnerHub.engineDiagnostics = null
        egoFeed.stop()
        turnClicker.shutdown()
        rideRecorder.shutdown()
        alertOutput.shutdown()
        WarnerHub.connectionState.value = ConnectionState.STOPPED
        WarnerHub.egoFeedMode.value = EgoFeedMode.OFF
        WarnerHub.lastEgo.value = null
        super.onDestroy()
    }

    /**
     * Probe-Meldung einer Stufe, wie sie im Betrieb käme. Verzögert, damit sich vorher der Bildschirm
     * ausschalten lässt (Test des Aufweckens).
     */
    private fun testAlert(level: String?) {
        fun notification(text: String) = text.takeIf { WarnerHub.settings.value.let { it.showNotifications || it.wakeScreen } }
        val warning = Phrases.warning(TEST_STATION_TYPE, TEST_SECTOR, true)
        val action = when (level) {
            TEST_LEVEL_INFO -> AlertAction(Phrases.hazard(null, TEST_HAZARD_DISTANCE_METERS), tone = Tone.INFO)
            TEST_LEVEL_CAUTION -> AlertAction(warning, vibration = Vibration.CAUTION, tone = Tone.INFO, notification = notification(warning))
            else -> AlertAction(warning, urgent = true, vibration = Vibration.DANGER, tone = Tone.ALARM, notification = notification(warning))
        }
        scope.launch(Dispatchers.Main) {
            delay(TEST_ALERT_DELAY_MS)
            alertOutput.perform(action)
        }
    }

    private fun hasLocationPermission() =
        checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED

    /**
     * Wählt den Weg zum Empfänger – ESP32 am USB oder Wiedergabe eines Mitschnitts – und startet ihn
     * bei jeder Änderung neu
     */
    private suspend fun superviseLinks() {
        combine(WarnerHub.replayFile, WarnerHub.usbHandover) { replay, handover ->
            Triple(selectLink(replay != null), replay, handover)
        }.distinctUntilChanged().collectLatest { (kind, replay, handover) ->
            WarnerHub.linkKind.value = kind
            if (handover && kind == LinkKind.USB) {
                // Das Gerät gehört gerade jemand anders (Debug-Seite); wiederkommen, wenn die Übergabe endet
                WarnerHub.connectionState.value = ConnectionState.STOPPED
                awaitCancellation()
            }
            val next = createLink(kind, replay)
            link = next
            try {
                next.run()
            } finally {
                link = null
                usbWakeLock.release()
            }
        }
    }

    private fun createLink(kind: LinkKind, replay: File?): WarnerLink = when (kind) {
        LinkKind.USB -> UsbWarner(EspUsbDevice(this), ::createEngine, situationWanted, this,
                                  UsbCaptureSession(UsbCaptures.directory(this)) { WarnerHub.usbCapture.value })
        // Nur hier darf die Position aus dem Strom kommen – der Mitschnitt trägt die Fahrt, nicht das Sofa
        LinkKind.REPLAY -> UsbWarner(CaptureReplay(checkNotNull(replay)), ::createReplayEngine, situationWanted, this)
    }

    private fun createEngine(onMessage: (ByteArray) -> Unit): ReceiverEngine =
        ItsEngine.create(MapStore.manualFile(this), MapStore.regionsDirectory(this), onMessage = onMessage)

    private fun createReplayEngine(onMessage: (ByteArray) -> Unit): ReceiverEngine =
        ItsEngine.create(MapStore.manualFile(this), MapStore.regionsDirectory(this), replayPositions = true,
                         onMessage = onMessage)

    /**
     * Die zulässigen Arten (siehe foregroundKinds) als Flags für startForeground
     */
    private fun foregroundTypes(): Int =
        foregroundKinds(EspUsbDevice.isAttached(this), hasLocationPermission()).fold(0) { flags, kind ->
            flags or when (kind) {
                ForegroundKind.CONNECTED_DEVICE -> ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE
                ForegroundKind.LOCATION -> ServiceInfo.FOREGROUND_SERVICE_TYPE_LOCATION
                ForegroundKind.SPECIAL_USE -> ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE
            }
        }

    /**
     * Meldet den Dienst mit dem Typ an, der gerade gilt. Schlägt das fehl, bleibt die App am Leben und
     * der Dienst hält an – ein unbehandelter Fehler hier beendet sie sonst sofort.
     */
    private fun enterForeground(text: String): Boolean {
        return try {
            startForeground(SERVICE_NOTIFICATION_ID, serviceNotification(text), foregroundTypes())
            true
        } catch (error: Exception) {
            Log.w(TAG, "Vordergrunddienst nicht erlaubt: ${error.message}")
            WarnerHub.connectionState.value = ConnectionState.STOPPED
            stopSelf()
            false
        }
    }

    override fun onState(state: ConnectionState) {
        WarnerHub.connectionState.value = state
        if (state == ConnectionState.CONNECTED) {
            // Jetzt hängt ein Gerät dran: Der Typ darf nachgezogen werden
            enterForeground(getString(state.textResource(WarnerHub.linkKind.value)))
            usbWakeLock.acquire()
        } else {
            usbWakeLock.release()
        }
        getSystemService(NotificationManager::class.java)
            .notify(SERVICE_NOTIFICATION_ID, serviceNotification(getString(state.textResource())))

        if (state == ConnectionState.CONNECTED) {
            lostAnnouncement?.cancel()
            if (!wasConnected) {
                announce(Phrases.CONNECTED)
                lastRadioUp = null
            }
            // its-rx kann inzwischen neu gestartet sein und weiß dann nichts mehr von der Bestellung
            orderedJunctionView = null
            junctionGeometry = null
            wasConnected = true
        } else if (wasConnected && lostAnnouncement?.isActive != true) {
            // Kurze Abrisse (Reconnect in wenigen Sekunden) nicht ansagen
            lostAnnouncement = scope.launch {
                delay(CONNECTION_LOSS_GRACE_MS)
                wasConnected = false
                // Der letzte Status gilt nicht mehr: Ohne ihn braucht niemand die Smartphone-Position (GNSS und Gyroskop aus),
                // und die Anzeige zeigt keinen veralteten Stand
                WarnerHub.status.value = null
                refreshEgoFeed()
                alertPolicy.reset()
                WarnerHub.warningActive.value = false
                alertOutput.setProximity(null)
                announce(Phrases.CONNECTION_LOST, urgent = true)
            }
        }
    }

    override fun onMessage(message: ProtocolMessage) {
        when (message) {
            is EventMessage -> {
                val action = alertPolicy.onEvent(message)
                WarnerHub.warningActive.value = alertPolicy.warningActive
                if (!alertPolicy.warningActive) {
                    alertOutput.setProximity(null)
                }
                if (!action.isEmpty) {
                    scope.launch(Dispatchers.Main) { alertOutput.perform(action) }
                }
            }
            is StatusMessage -> {
                WarnerHub.status.value = message
                refreshEgoFeed()
                syncConfig()
                announceRadioState(message.radioUp)
            }
            is SituationMessage -> {
                alertOutput.setProximity(ProximityBeep.patternFor(message.objects))
                val geometry = junctionGeometry.takeIf { WarnerHub.settings.value.showJunction }
                WarnerHub.publishSituation(SituationJson.toJson(message, WarnerHub.status.value, geometry))
            }
            is JunctionMessage -> junctionGeometry = message
        }
    }

    /**
     * Fehlender Funkempfänger heißt: keine Warnungen möglich – das muss man hören.
     * "Bereit" nur nach vorherigem Ausfall ansagen, nicht bei jedem Verbinden.
     */
    private fun announceRadioState(radioUp: Boolean) {
        val previous = lastRadioUp
        lastRadioUp = radioUp
        when {
            !radioUp && previous != false -> announce(Phrases.RADIO_MISSING, urgent = true)
            radioUp && previous == false -> announce(Phrases.RADIO_READY)
        }
    }

    /**
     * Blinker-Klicken, solange das Gyroskop eine Kurve misst – nur mit Verbindung zum Warner
     */
    private fun syncTurnClick() {
        turnClicker.setActive(currentTurn != Turn.NONE && WarnerHub.settings.value.turnClick)
    }

    /**
     * Zustandsansage (Verbindung, Funkempfänger) – abschaltbar
     */
    private fun announce(text: String, urgent: Boolean = false) {
        if (WarnerHub.settings.value.announceInfo) {
            alertOutput.speak(text, urgent)
        }
    }

    /**
     * Position vom Smartphone nur, solange der Pi keinen eigenen Fix über gpsd hat. Die fest eingestellte Position
     * (Test) geht immer hinaus, wenn its-rx sie dem eigenen GNSS vorziehen kann.
     */
    private fun refreshEgoFeed() {
        val status = WarnerHub.status.value
        val overridesPi = status?.supportsEgoSimulated == true && WarnerHub.settings.value.simulation.enabled
        val needed = status != null && (overridesPi || !(status.egoSource == EgoSource.GPSD && status.egoFix))
        scope.launch(Dispatchers.Main) {
            egoFeed.update(needed, hasLocationPermission(), WarnerHub.settings.value)
            WarnerHub.egoFeedMode.value = egoFeed.mode
            if (egoFeed.mode == EgoFeedMode.OFF) {
                WarnerHub.lastEgo.value = null
            }
        }
    }

    /**
     * Rolle und Bestellung der Kreuzungssicht an its-rx schicken, wenn sie dort abweichen – auch nach einem
     * Neustart des Pi, der wieder mit seiner Voreinstellung beginnt. Die gültige Rolle meldet der Status zurück;
     * die Bestellung nicht, sie geht deshalb je Verbindung einmal und bei jeder Änderung hinaus.
     */
    private fun syncConfig() {
        val status = WarnerHub.status.value ?: return
        if (!status.supportsConfig) return
        val settings = WarnerHub.settings.value
        val wantedRole = settings.role.code
        val wantedJunctionView = settings.showJunction.takeIf { status.supportsJunction }
        /*
         * Betriebsart nur, wenn die Engine Einstellungen annimmt und die Firmware wechseln kann.
         * Die Firmware ist danach die letzte Instanz: Im Normalbetrieb lehnt sie jeden Rahmen ab,
         * und ohne Erlaubnis ohnehin (docs/senden.md).
         */
        val wantedTransmit = wantedTransmitOrder(settings.transmit, status.supportsTransmit,
                                                 status.espFirmware)
        // Der ESP vergisst die Betriebsart bei jedem Neustart; gemeldet wird, was er wirklich fährt
        val resendTransmit = transmitOrderNeedsResend(wantedTransmit, orderedTransmit,
                                                      status.espFirmware?.txTestMode == true)
        if (status.role != wantedRole || wantedJunctionView != orderedJunctionView || resendTransmit) {
            orderedJunctionView = wantedJunctionView
            orderedTransmit = wantedTransmit
            scope.launch {
                link?.sendClientMessage(ConfigMessage(wantedRole, wantedJunctionView, wantedTransmit).encode())
            }
        }
    }

    private fun sendEgo(ego: EgoMessage) {
        WarnerHub.lastEgo.value = ego
        /*
         * Bei der Wiedergabe gilt die Position aus dem Mitschnitt. Die aktuelle Position des Smartphones
         * würde mit ihr um dieselbe Quelle streiten und die Spur zwischen Fahrt und Sofa springen lassen.
         */
        if (WarnerHub.linkKind.value == LinkKind.REPLAY) {
            return
        }
        // Ein älteres its-rx verwirft Meldungen mit den Zusatzfeldern komplett
        val status = WarnerHub.status.value
        val message = when {
            status?.supportsEgoExtensions != true -> ego.withoutExtensions()
            !status.supportsEgoSimulated -> ego.copy(simulated = false)
            else -> ego
        }
        scope.launch { link?.sendEgo(message) }
    }


    private fun serviceNotification(text: String): Notification {
        val openIntent = PendingIntent.getActivity(
            this, 0, Intent(this, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE,
        )
        val stopIntent = PendingIntent.getService(
            this, 1, Intent(this, WarnerService::class.java).setAction(ACTION_STOP), PendingIntent.FLAG_IMMUTABLE,
        )
        return NotificationCompat.Builder(this, SERVICE_CHANNEL)
            .setSmallIcon(R.drawable.ic_notification)
            .setContentTitle(getString(R.string.app_name))
            .setContentText(text)
            .setOngoing(true)
            .setContentIntent(openIntent)
            .addAction(0, getString(R.string.action_stop), stopIntent)
            .setForegroundServiceBehavior(NotificationCompat.FOREGROUND_SERVICE_IMMEDIATE)
            .build()
    }

    companion object {
        private const val SERVICE_CHANNEL = "service"
        private const val SERVICE_NOTIFICATION_ID = 1
        private const val CONNECTION_LOSS_GRACE_MS = 5_000L
        const val ACTION_STOP = "app.pedalfunk.esp32.STOP"
        const val ACTION_TEST_ALERT = "app.pedalfunk.esp32.TEST_ALERT"
        const val ACTION_RECORD_START = "app.pedalfunk.esp32.RECORD_START"
        const val ACTION_RECORD_STOP = "app.pedalfunk.esp32.RECORD_STOP"
        const val ACTION_RECORD_MARK = "app.pedalfunk.esp32.RECORD_MARK"
        const val EXTRA_MARK = "mark"
        const val EXTRA_TEST_LEVEL = "testLevel"
        const val TEST_LEVEL_INFO = "info"
        const val TEST_LEVEL_CAUTION = "caution"
        const val TEST_LEVEL_DANGER = "danger"
        private const val TEST_ALERT_DELAY_MS = 5_000L
        // Probe-Ansage: "Links ein Lkw"
        private const val TEST_STATION_TYPE = 8
        private const val TEST_SECTOR = 2
        private const val TAG = "WarnerService"
        private const val TEST_HAZARD_DISTANCE_METERS = 300.0

        fun start(context: Context, action: String? = null) {
            context.startForegroundService(Intent(context, WarnerService::class.java).setAction(action))
        }

        fun stop(context: Context) {
            context.startService(Intent(context, WarnerService::class.java).setAction(ACTION_STOP))
        }
    }
}
