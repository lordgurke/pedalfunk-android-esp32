// SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
// SPDX-License-Identifier: Apache-2.0

package app.pedalfunk.esp32.ui

import android.Manifest
import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.content.pm.PackageManager
import android.content.res.ColorStateList
import android.hardware.usb.UsbManager
import android.os.Bundle
import android.view.Gravity
import android.view.View
import android.view.WindowManager
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import android.webkit.WebView
import android.webkit.WebViewClient
import android.widget.CheckBox
import android.widget.FrameLayout
import android.widget.ImageButton
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import androidx.annotation.StringRes
import androidx.drawerlayout.widget.DrawerLayout
import androidx.webkit.WebViewAssetLoader
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import app.pedalfunk.esp32.BuildConfig
import app.pedalfunk.esp32.R
import app.pedalfunk.esp32.link.ConnectionState
import app.pedalfunk.esp32.link.LinkKind
import app.pedalfunk.esp32.location.EgoFeedMode
import app.pedalfunk.esp32.map.MapStore
import app.pedalfunk.esp32.protocol.StatusMessage
import app.pedalfunk.esp32.service.WarnerHub
import app.pedalfunk.esp32.service.WarnerService
import app.pedalfunk.esp32.settings.AppSettings
import app.pedalfunk.esp32.settings.TravelMode
import app.pedalfunk.esp32.settings.WarnerSettings
import org.json.JSONObject

/**
 * Lagebild (Symbol-Anzeige aus src/public in einer WebView) unter einer Kopfleiste mit Menü, Modus und
 * Verbindungszustand. Solange sichtbar, wird der Lagebild-Strom abonniert und der Bildschirm bleibt an.
 * Bei einer Warnung holt die Benachrichtigung diese Seite auch über den Sperrbildschirm (AlertOutput).
 */
class MainActivity : Activity() {
    private lateinit var webView: WebView
    private lateinit var statusIcons: LinearLayout
    private lateinit var statusEsp: ImageView
    private lateinit var statusRadio: ImageView
    private lateinit var statusPosition: ImageView
    private lateinit var compass: ImageView
    private lateinit var drawer: DrawerLayout
    private lateinit var modeButton: ImageButton
    private lateinit var menuModeIcon: ImageView
    private lateinit var menuModeText: TextView
    private var scope: CoroutineScope? = null
    private var pageLoaded = false
    // Zuletzt an die Anzeige gemeldeter Grund, damit nicht bei jedem Lagebild dasselbe hinübergeht
    private var lastBlockedReason: String? = null

    private val requiredPermissions = arrayOf(
        Manifest.permission.POST_NOTIFICATIONS,
        Manifest.permission.ACCESS_FINE_LOCATION,
    )

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        /*
         * Während einer USB-Übergabe (Debug-Seite) erscheint der ESP neu am USB. Android startet
         * darauf über den Intent-Filter diese Seite – als neue Instanz über der Debug-Seite, weil
         * singleTop nur greift, wenn sie schon oben liegt. Die gleich wieder schließen, sonst
         * verdeckt sie die laufende Prüfung.
         */
        if (intent?.action == UsbManager.ACTION_USB_DEVICE_ATTACHED && WarnerHub.usbHandover.value) {
            finish()
            return
        }
        setContentView(R.layout.activity_main)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)

        WarnerHub.settings.value = AppSettings.load(this)
        statusIcons = findViewById(R.id.status_icons)
        statusEsp = findViewById(R.id.status_esp)
        statusRadio = findViewById(R.id.status_radio)
        statusPosition = findViewById(R.id.status_position)
        compass = findViewById(R.id.compass)
        webView = findViewById(R.id.situation_view)
        setUpWebView()

        drawer = findViewById(R.id.drawer)
        drawer.setScrimColor(getColor(R.color.scrim))
        modeButton = findViewById(R.id.button_mode)
        menuModeIcon = findViewById(R.id.menu_mode_icon)
        menuModeText = findViewById(R.id.menu_mode_text)
        setUpHeader()
        setUpMenu()
        if (OnboardingActivity.isPending(this)) {
            OnboardingActivity.start(this)
        } else {
            showStartNotice()
        }
    }

    private fun setUpHeader() {
        findViewById<ImageButton>(R.id.button_menu).setOnClickListener { drawer.openDrawer(Gravity.START) }
        modeButton.setOnClickListener { ModeDialog.show(this) }
        // Tippen wechselt den Zustand: läuft der Dienst (auch beim Suchen), wird getrennt, sonst verbunden
        // Tippen zeigt, was hinter den Symbolen steckt – angehalten wird über das Menü
        statusIcons.setOnClickListener { showStatusDetails() }
    }

    private fun setUpMenu() {
        fun entry(viewId: Int, action: () -> Unit) = findViewById<View>(viewId).setOnClickListener {
            drawer.closeDrawer(Gravity.START)
            action()
        }
        entry(R.id.menu_mode) { ModeDialog.show(this) }
        entry(R.id.menu_settings) { startActivity(Intent(this, SettingsActivity::class.java)) }
        entry(R.id.menu_maps) { startActivity(Intent(this, MapsActivity::class.java)) }
        entry(R.id.menu_onboarding) { OnboardingActivity.start(this) }
        // Die Aufzeichnung war nur über die Diagnoseseite erreichbar; sie gehört zu den Werkzeugen
        entry(R.id.menu_record) { startActivity(Intent(this, RecordActivity::class.java)) }
        entry(R.id.menu_debug) { startActivity(Intent(this, DebugActivity::class.java)) }
        // Der Wegweiser führt genau dorthin, wo die Firmware geschrieben wird
        findViewById<TextView>(R.id.firmware_hint).setOnClickListener {
            startActivity(Intent(this, DebugActivity::class.java)
                              .putExtra(DebugActivity.EXTRA_SHOW_FIRMWARE, true))
        }
        // Der Kartenhinweis führt dorthin, wo die Karte herkommt
        findViewById<TextView>(R.id.map_hint).setOnClickListener {
            startActivity(Intent(this, MapsActivity::class.java))
        }
        entry(R.id.menu_licenses) { startActivity(Intent(this, LicensesActivity::class.java)) }
        entry(R.id.menu_quit) {
            WarnerService.stop(this)
            finishAndRemoveTask()
        }
        val buildId = BuildConfig.GIT_HASH.ifEmpty { getString(R.string.version_unknown) }
        findViewById<TextView>(R.id.menu_version).text =
            getString(R.string.settings_version, BuildConfig.VERSION_NAME, BuildConfig.BUILD_TIME, buildId)
    }

    /**
     * Hinweis je Start der App einmal, abschaltbar
     */
    private fun showStartNotice() {
        if (WarnerHub.startNoticeShown || !WarnerHub.settings.value.showStartNotice) return
        WarnerHub.startNoticeShown = true
        val hide = CheckBox(this).apply { setText(R.string.notice_hide) }
        val padding = (20 * resources.displayMetrics.density).toInt()
        val content = FrameLayout(this).apply {
            setPadding(padding, 0, padding, 0)
            addView(hide)
        }
        AlertDialog.Builder(this)
            .setTitle(R.string.notice_title)
            .setMessage(R.string.notice_text)
            .setView(content)
            .setCancelable(false)
            .setPositiveButton(R.string.notice_accept) { _, _ ->
                if (hide.isChecked) {
                    WarnerHub.updateSettings(this) { it.copy(showStartNotice = false) }
                }
            }
            .show()
    }

    private fun showMode(mode: TravelMode) {
        val label = getString(mode.labelResource())
        modeButton.setImageResource(mode.iconResource())
        modeButton.contentDescription = getString(R.string.mode_description, label)
        menuModeIcon.setImageResource(mode.iconResource())
        menuModeText.text = label
    }

    /**
     * Eine Warnung hat die Seite nach vorn geholt: Das Lagebild soll frei liegen
     */
    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        drawer.closeDrawer(Gravity.START, false)
    }

    @Deprecated("Deprecated in Java")
    override fun onBackPressed() {
        if (drawer.isDrawerOpen(Gravity.START)) {
            drawer.closeDrawer(Gravity.START)
        } else {
            @Suppress("DEPRECATION")
            super.onBackPressed()
        }
    }

    private fun setUpWebView() {
        // Nur gebündelte Assets, kein Datei-/Netzzugriff
        val assetLoader = WebViewAssetLoader.Builder()
            .addPathHandler("/assets/", WebViewAssetLoader.AssetsPathHandler(this))
            .addPathHandler("/map/", MapStore.TileHandler(applicationContext))
            .build()
        webView.settings.apply {
            javaScriptEnabled = true
            // Für die gespeicherte Ansicht des Lagebilds (localStorage)
            domStorageEnabled = true
            allowFileAccess = false
            allowContentAccess = false
        }
        webView.webViewClient = object : WebViewClient() {
            override fun shouldInterceptRequest(view: WebView, request: WebResourceRequest): WebResourceResponse? =
                assetLoader.shouldInterceptRequest(request.url)

            override fun shouldOverrideUrlLoading(view: WebView, request: WebResourceRequest): Boolean = true

            override fun onPageFinished(view: WebView, url: String) {
                pageLoaded = true
                pushSettings(WarnerHub.settings.value)
                pushConnection(WarnerHub.connectionState.value != ConnectionState.STOPPED)
                /*
                 * Den Grund nachholen: Stand er schon fest, bevor die Seite fertig war, kommt von
                 * selbst nichts mehr – der Zustand ändert sich ja nicht noch einmal.
                 */
                lastBlockedReason = null
                pushBlocked(blockedText(WarnerHub.connectionState.value, WarnerHub.status.value,
                                        WarnerHub.egoFeedMode.value))
                WarnerHub.situation.value?.let { pushSituation(it.json) }
            }
        }
        webView.loadUrl("https://appassets.androidplatform.net/assets/index.html?bridge=1")
    }

    override fun onStart() {
        super.onStart()
        val activityScope = CoroutineScope(SupervisorJob() + Dispatchers.Main)
        scope = activityScope
        activityScope.launch { WarnerHub.situation.collect { update -> update?.let { pushSituation(it.json) } } }
        activityScope.launch {
            val hint = findViewById<TextView>(R.id.firmware_hint)
            combine(WarnerHub.connectionState, WarnerHub.status) { state, status ->
                espSilent(state == ConnectionState.CONNECTED, status != null)
            }.settled(FIRMWARE_HINT_GRACE_MS).collect { silent ->
                hint.visibility = if (silent) View.VISIBLE else View.GONE
            }
        }
        activityScope.launch {
            /*
             * Ohne Karte zeigt das Lagebild nur Symbole ohne Umgebung, und die Einschätzung, ob ein
             * Fahrzeug auf dem eigenen Weg ist, fällt weg. Der Hinweis sagt das und führt dorthin.
             * mapRevision ändert sich bei Import, Löschen und fertigem Download.
             */
            val mapHint = findViewById<TextView>(R.id.map_hint)
            WarnerHub.mapRevision.collect {
                val present = withContext(Dispatchers.IO) { MapStore.hasAnyMap(this@MainActivity) }
                mapHint.visibility = if (present) View.GONE else View.VISIBLE
            }
        }
        activityScope.launch {
            WarnerHub.settings.collect { settings ->
                pushSettings(settings)
                showMode(settings.mode)
            }
        }
        // Neue oder gelöschte Karte: Anzeige soll ihre Kacheln verwerfen
        activityScope.launch { WarnerHub.mapRevision.collect { pushSettings(WarnerHub.settings.value) } }
        activityScope.launch {
            combine(WarnerHub.connectionState, WarnerHub.status, WarnerHub.egoFeedMode, WarnerHub.linkKind) { state, status, feedMode, kind ->
                StatusView(state, status, feedMode, kind)
            }.collect { (state, status, feedMode, kind) ->
                /*
                 * Für die Anzeige zählt, ob noch Lagebilder kommen – die liefert die Engine auch ohne
                 * Empfänger, mit der Position des Smartphones. Erst wenn der Dienst steht, wird das Bild
                 * geleert. Was fehlt, sagt stattdessen der Grund unter dem Warndreieck.
                 */
                pushConnection(state != ConnectionState.STOPPED)
                pushBlocked(blockedText(state, status, feedMode))
                showStatusIcons(state, status, feedMode)
            }
        }
        // Der Kompass folgt dem Kurs, den die App selbst bestimmt – unabhängig von der Verbindung
        activityScope.launch {
            WarnerHub.lastEgo.collect { ego ->
                val heading = ego?.headingDeg
                compass.visibility = if (heading == null) View.INVISIBLE else View.VISIBLE
                /*
                 * Das Lagebild liegt in Fahrtrichtung, oben ist also immer "voraus". Damit die Nadel
                 * nach Norden zeigt, dreht sie entgegen dem eigenen Kurs.
                 */
                if (heading != null) {
                    compass.rotation = -heading.toFloat()
                }
            }
        }
    }

    /**
     * Was die Symbole nur andeuten: Zustand und Zähler im Klartext. Die Engine liefert dieselben
     * Zeilen wie auf der Debug-Seite; sie liegen aber hinter einem Aufruf, der den Thread der Engine
     * befragt – deshalb nicht auf dem Main-Thread.
     */
    private fun showStatusDetails() {
        val scope = this.scope ?: return
        val state = WarnerHub.connectionState.value
        val head = buildString {
            append(getString(state.textResource(WarnerHub.linkKind.value)))
            append("\n")
            append(statusEsp.contentDescription)
            append(" · ")
            append(statusRadio.contentDescription)
            append(" · ")
            append(statusPosition.contentDescription)
        }
        val dialog = AlertDialog.Builder(this)
            .setTitle(R.string.status_details_title)
            .setMessage(getString(R.string.status_details_loading, head))
            .setPositiveButton(android.R.string.ok, null)
            .show()
        scope.launch {
            val provider = WarnerHub.engineDiagnostics
            val details = withContext(Dispatchers.IO) { provider?.invoke() }
            if (dialog.isShowing) {
                dialog.setMessage(if (details == null) getString(R.string.status_details_none, head) else "$head\n\n$details")
            }
        }
    }

    /**
     * Drei Symbole statt einer Textzeile: Empfänger, Funk, Position. Grün hinterlegt heißt in Ordnung,
     * gelb hinterlegt mit Warnzeichen in der Ecke meldet ein Problem. Was genau, steht in der
     * contentDescription.
     */
    private fun showStatusIcons(state: ConnectionState, status: StatusMessage?, feedMode: EgoFeedMode) {
        val connected = state == ConnectionState.CONNECTED
        setStatusIcon(statusEsp, connected, if (connected) R.string.status_esp_ok else R.string.status_esp_missing)

        /*
         * Zwei verschiedene Fehler, die gleich aussähen: Entweder meldet sich der Empfänger gar nicht
         * (dann hängt er, ein Neuanstecken hilft) oder er meldet, dass sein Funk nicht bereit ist.
         */
        val radioText = when {
            !connected -> R.string.status_radio_missing
            status == null -> R.string.status_radio_silent
            status.radioUp -> R.string.status_radio_ok
            else -> R.string.status_radio_missing
        }
        setStatusIcon(statusRadio, connected && status?.radioUp == true, radioText)

        val hasPosition = feedMode == EgoFeedMode.PHONE || feedMode == EgoFeedMode.SIMULATED
        setStatusIcon(statusPosition, hasPosition,
                      if (hasPosition) R.string.status_position_ok else R.string.status_position_missing)

        statusIcons.contentDescription = getString(
            if (state == ConnectionState.STOPPED) R.string.status_connect_hint else R.string.status_disconnect_hint,
            listOf(statusEsp, statusRadio, statusPosition).joinToString(", ") { it.contentDescription.toString() },
        )
    }

    private fun setStatusIcon(view: ImageView, ok: Boolean, @StringRes description: Int) {
        view.setBackgroundResource(if (ok) R.drawable.bg_status_ok else R.drawable.bg_status_warn)
        /*
         * Das Warnzeichen in der Ecke sagt auch ohne Farbe, dass etwas fehlt – auf die Hinterlegung
         * allein wäre für Rot-Grün-Blindheit kein Verlass.
         */
        view.foreground = if (ok) null else getDrawable(R.drawable.fg_status_alert)
        /*
         * Auf dem gelben Kreis wird das Symbol dunkel: Weiß auf Gelb kommt nur auf 2,1:1 und liegt
         * damit unter den 3:1, die für grafische Elemente nötig sind. Auf dem gedämpften Grün bleibt
         * es weiß (4,5:1).
         */
        view.imageTintList = ColorStateList.valueOf(getColor(if (ok) R.color.text else R.color.background))
        view.contentDescription = getString(description)
    }

    override fun onResume() {
        super.onResume()
        WarnerHub.liveSituation.value = true
        /*
         * Es gibt nur noch einen Weg zum Empfänger, also gibt es nichts zu wählen: Der Dienst läuft
         * von selbst an. Steckt kein ESP, wartet er darauf – das ist der richtige Zustand, nicht
         * "gestoppt". Nur solange die Einrichtung aussteht, bleibt es beim Warten: Ohne Berechtigungen
         * würde der Start bloß in einen Berechtigungsdialog hinter der Einrichtung laufen.
         */
        if (!OnboardingActivity.isPending(this) && WarnerHub.connectionState.value == ConnectionState.STOPPED) {
            startWarner()
        }
    }

    override fun onPause() {
        WarnerHub.liveSituation.value = false
        super.onPause()
    }

    override fun onStop() {
        scope?.cancel()
        scope = null
        super.onStop()
    }

    override fun onDestroy() {
        webView.destroy()
        super.onDestroy()
    }

    private fun pushSituation(json: String) {
        if (pageLoaded) {
            webView.evaluateJavascript("window.itsBridge && window.itsBridge.receive(${JSONObject.quote(json)})", null)
        }
    }

    /**
     * Anzeige-Einstellungen an die Symbol-Anzeige weiterreichen
     */
    private fun pushSettings(settings: WarnerSettings) {
        if (pageLoaded) {
            val roadMap = if (settings.showMap) MapStore.open(this) else null
            val json = JSONObject()
                .put("directionStyle", settings.directionStyle.key)
                .put("mapRange", settings.mapRange.key)
                .put("showOthers", settings.showOtherVehicles)
                .put("showJunction", settings.showJunction)
                .put("role", settings.role.key)
                // Karte nur anbieten, wenn eine importiert ist; die Revision lässt die Anzeige neu laden
                .put("mapUrl", if (roadMap != null) "/map" else JSONObject.NULL)
                .put("mapZoom", roadMap?.zoom ?: JSONObject.NULL)
                .put("mapVersion", roadMap?.version ?: JSONObject.NULL)
                .put("mapRevision", WarnerHub.mapRevision.value)
            webView.evaluateJavascript("window.itsBridge && window.itsBridge.configure($json)", null)
        }
    }

    private fun pushConnection(online: Boolean) {
        if (pageLoaded) {
            webView.evaluateJavascript("window.itsBridge && window.itsBridge.setConnection($online)", null)
        }
    }

    /**
     * Sagt der Anzeige, warum gerade nichts empfangen wird – oder dass alles läuft (null).
     *
     * Die Anzeige behält dann ihre Karte und ersetzt nur das eigene Symbol durch ein Warndreieck
     * mit diesem Grund. Ein leeres Lagebild sähe sonst aus wie "nichts in der Nähe".
     */
    private fun pushBlocked(reason: String?) {
        if (!pageLoaded || reason == lastBlockedReason) {
            return
        }
        lastBlockedReason = reason
        val argument = if (reason == null) "null" else JSONObject.quote(reason)
        webView.evaluateJavascript("window.itsBridge && window.itsBridge.setBlocked($argument)", null)
    }

    /**
     * Der Grund (siehe blockedReason) als Text, oder null wenn alles läuft
     */
    private fun blockedText(state: ConnectionState, status: StatusMessage?, feedMode: EgoFeedMode): String? =
        blockedReason(connected = state == ConnectionState.CONNECTED,
                      hasStatus = status != null,
                      radioUp = status?.radioUp == true,
                      hasPosition = feedMode == EgoFeedMode.PHONE || feedMode == EgoFeedMode.SIMULATED)
            ?.let { getString(it.text) }

    private fun startWarner() {
        val missing = requiredPermissions
            .filter { checkSelfPermission(it) != PackageManager.PERMISSION_GRANTED }
        if (missing.isEmpty()) {
            WarnerService.start(this)
        } else {
            requestPermissions(missing.toTypedArray(), PERMISSION_REQUEST)
        }
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode != PERMISSION_REQUEST) return
        // Standort ist optional – er liefert nur die eigene Position, ohne ihn läuft der Empfang trotzdem
        WarnerService.start(this)
    }

    private data class StatusView(val state: ConnectionState, val status: StatusMessage?, val feedMode: EgoFeedMode, val kind: LinkKind)

    companion object {
        private const val PERMISSION_REQUEST = 1
        /*
         * So lange darf der ESP nach dem Verbinden schweigen, bevor der Wegweiser kommt. Sein Status
         * kommt jede Sekunde; nach drei Sekunden ohne gilt der Empfänger ohnehin als nicht bereit.
         */
        private const val FIRMWARE_HINT_GRACE_MS = 5_000L
    }
}
