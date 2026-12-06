# Plan: Android-App als Anzeige und Warnkanal (Bluetooth LE)

Das Smartphone ersetzt das Lenker-Display und übernimmt die Warnungen per Sprachausgabe, Ton und Vibration.
Die gesamte Bewertung bleibt auf dem Pi. Das Smartphone ist ausschließlich per **Bluetooth LE** angebunden.

## Entscheidungen

| Thema | Entscheidung | Begründung |
|---|---|---|
| Rechner | **Raspberry Pi 5** (1/2 GB reichen) | Kernel-Paket und Doku existieren; später auch CM5 möglich (gleicher SoC, gleicher Kernel) |
| Kollisionsbewertung | **auf dem Pi** (its-rx) | Code existiert und ist getestet; Smartphone empfängt nur Relevantes |
| Ego-Position | **GNSS-Stick am Pi** (u-blox M8, USB), Smartphone-GPS nur als Fallback | Smartphone-GPS aus spart Akku |
| GNSS-Rate | **5 Hz** plus Hochrechnung der Ego-Position auf das Fix-Alter | bei 1 Hz hinkt die Position bis zu 7 m hinterher (25 km/h) |
| Smartphone-Anbindung | **nur BLE** | sparsamster Funk für das Smartphone; keine PKI, kein Access Point, keine Dienstsuche |
| Pi-WLAN (eingebaut) | **aus** (`dtoverlay=disable-wifi`) | spart Strom, kein Funk neben der 5,9-GHz-Antenne; ath9k (per udev `its0`) bleibt für OCB |
| Browser-Anzeige, Kiosk | **entfällt** | Symbol-Anzeige läuft in der App (WebView aus Assets); lokaler WebSocket bleibt nur für Entwicklung/Simulator |
| Datenformat über BLE | **CBOR** mit Integer-Schlüsseln, einfache Fragmentierung | JSON-Snapshots (1–2 KB) passen nicht in ein BLE-Paket; Events meist ein Paket |
| Absicherung | Kopplung nur im **Kopplungsfenster**, danach nur gebondete Geräte, zusätzlich **Challenge-Response mit Pre-Shared Key** | Pi hat weder Display noch Tastatur (nur „Just Works“ möglich); der PSK verhindert fremde Clients und eingeschleuste Daten |
| Warnkanäle | TTS (deutsch), Ton mit Audio-Ducking, Vibrationsmuster, Heads-up-Benachrichtigung | Warnen ohne hinzusehen, auch mit anderer App im Vordergrund |
| Zielplattform | Android 16 / OxygenOS 16, Play Services vorhanden | minSdk 34, targetSdk 36 |

## Architektur

```
Pi 5 (its-rx)                                   Android-App
───────────────────────────────                 ───────────────────────────────
ath9k/OCB → Vanetza → Tracker/Bewertung         Foreground-Service (connectedDevice)
GNSS-Stick via gpsd (Ego, primär, 5 Hz) ◄─┐     ├─ BLE-Central: Verbinden, Reconnect
Ego-Hochrechnung auf Fix-Alter            │     ├─ Challenge-Response (PSK)
Event-Generator                           │     ├─ Warnungen: TTS, Ton, Vibration, Heads-up
BLE-GATT-Server (BlueZ, sdbus-c++) ──────►│     ├─ Fallback-Position (Fused Location)
Lokaler WebSocket 127.0.0.1 (Entwicklung) └──── └─ Activity: WebView mit Lagebild (nur bei Bedarf)
```

## GATT-Dienst `its-rx`

Eigene 128-Bit-UUIDs. Alle Characteristics verlangen eine verschlüsselte Verbindung und einen gebondeten Client.

| Characteristic | Eigenschaften | Inhalt |
|---|---|---|
| `event` | Indicate (quittiert) | Warnung Beginn/Änderung/Ende, Blaulicht, DENM neu/weg |
| `situation` | Notify | Lage-Snapshot (wie Protokoll v1), nur solange die App die Benachrichtigung eingeschaltet hat |
| `status` | Read, Notify | Fix, Ego-Quelle, Statistik; Lebenszeichen alle 20 s |
| `ego` | Write without response | Fallback-Position (lat, lon, speed, heading, accuracy, time) |
| `auth` | Read, Write | Challenge-Response nach dem Verbinden |

- **Abo:** Das Einschalten der Benachrichtigungen (CCCD) auf `situation` ersetzt die `subscribe`-Nachricht.
  Ist die Anzeige unsichtbar, schaltet die App sie ab.
- **Fragmentierung:** 1 Byte Header (Folgenummer, Erst-/Letzt-Flag), Nutzlast bis MTU−4.
  Die App fordert eine MTU von 517 an; gerechnet wird mit dem ausgehandelten Wert.
- **Authentifizierung:** Nach dem Verbinden liest die App eine Zufalls-Challenge und schreibt HMAC-SHA256(PSK, Challenge) zurück.
  Vorher liefert der Pi nichts aus und verwirft `ego`-Schreibzugriffe. Den PSK erzeugt der Build, er liegt nie im Git und ist in App und Pi-Konfiguration hinterlegt.
- **Validierung von `ego`:** Wertebereiche, Maximalalter, Ratenbegrenzung. Wird nur genutzt, solange gpsd keinen Fix hat.
- **Kopplungsfenster:** 2 Minuten nach dem Start, und nur, solange noch kein Gerät gebondet ist (oder per Kommando neu geöffnet).
  Außerhalb des Fensters lehnt der Pi neue Kopplungen ab.

## Stand

- **Phase 1, Positionsdaten und Protokoll: erledigt**
  - Ego-Hochrechnung,
  - Positionsquellen `auto`/`gpsd`/`phone`/`static` mit Prüfung und Ratenbegrenzung der Smartphone-Positionen,
  - Event-Generator mit gedrosselten Richtungswechseln,
  - JSON-Protokoll über den lokalen WebSocket, Smartphone-Simulator (`docker compose --profile sim-phone up`).
- **Phase 1, BLE: auf dem Pi 5 gegen das echte BlueZ 5.82 registriert, Verbindung zum Smartphone noch offen**
  - Auf dem Pi bestätigt: Agent, GATT-Anwendung (inkl. `encrypt-*`-Flags) und Advertising registrieren sich, Kopplungsfenster öffnet/schließt.
  - Offen: Kopplung, Anmeldung und Benachrichtigungen mit der App.
  - CBOR-Schema (`src/protocol/message_cbor.hpp`), Fragmentierung, HMAC-Challenge-Response mit Sperre,
  - GATT-Dienst (`src/protocol/ble_uuids.hpp`),
  - BlueZ-Anbindung: Agent, Advertising, Kopplungsfenster, Abmeldung bei Trennung,
  - Integrationstest gegen privaten D-Bus (`src/tests/gatt_dbus_test.cpp`).
- **Phase 3, App: gebaut, nicht auf dem Gerät getestet** (`android/`, Doku `docs/android.md`)
  - BLE-Zustandsmaschine mit Kopplung, Anmeldung und Watchdog,
  - Sprachausgabe/Ton/Vibration über die Warnlogik,
  - Smartphone-GPS nur ohne Pi-Fix,
  - WebView mit der Symbol-Anzeige (Bridge-Modus).
  - 19 JVM-Tests, davon 6 gegen die gemeinsamen Testvektoren (`src/tests/fixtures/protocol-vectors.json`).
- **Phase 2, Pi-Einrichtung: per Ansible auf dem Pi 5 durchgelaufen** (`ansible/README.md`)
  - ITS-Kernel bootet per `tryboot`, die selbst signierte Regdb wird akzeptiert (`iw reg get` zeigt 5875–5925 MHz).
  - Eingebautes WLAN aus, Bluetooth bleibt; its-rx läuft als Dienst (Benutzer `its-rx`) auch ohne Funkkarte.
- **Offen**
  - Ende-zu-Ende-Test Smartphone ↔ Pi,
  - ITS-G5-Empfang mit ath9k-Karte (am Test-Pi meldet der PCIe-Anschluss `link down`),
  - GNSS-Stick.
- **Übergang:** Bis der GNSS-Stick da ist, ist das Smartphone die einzige Positionsquelle.
  `positioning.source = auto` wechselt automatisch auf gpsd, sobald dieser einen Fix liefert.

## Phasen

### Phase 1 – its-rx (weitgehend im Container testbar)
- **Ego-Position:**
  - Hochrechnung auf das Fix-Alter (Geschwindigkeit/Kurs),
  - Ego-Quellen gpsd → Smartphone mit Umschaltung und Meldung der aktiven Quelle.
- **Events:** Event-Generator (Diff zwischen zwei Lagebildern, Entprellung, Hysterese wie bisher).
- **Protokoll:** CBOR-Kodierung und Fragmentierung, getrennt von der Transportschicht.
- **BLE-GATT-Server:**
  - BlueZ über D-Bus mit `sdbus-c++` (Debian-Paket),
  - Advertising, Kopplungsfenster, Bonding-Prüfung, Challenge-Response.
- **Lokaler WebSocket (`127.0.0.1`):** transportiert dieselben Nachrichten für Simulator-Tests ohne Bluetooth.
- **Unit-Tests:** Event-Generator, Ego-Hochrechnung und -Validierung, CBOR/Fragmentierung, Challenge-Response.

### Phase 2 – Pi-Konfiguration und Paket
- **Pi-Einstellungen:**
  - eingebautes WLAN aus; BlueZ-Einstellungen (LE-only, Name, Bonding),
  - GNSS über USB (`/dev/ttyACM0` bzw. `ttyUSB0`), Rate 5 Hz per systemd-Dienst beim Start.
- **Paket:** Kiosk, cage/Chromium und Touch-Regel aus dem its-rx-Paket entfernen.
- **Doku:** `docs/pi-test.md` anpassen (GNSS-Stick, Bluetooth, Kopplung).

### Phase 3 – Android-App (Kotlin)
- **Foreground-Service**
  - Typ `connectedDevice`, im Fallback zusätzlich `location`.
  - BLE-Verbindung mit sauberer Zustandsmaschine: Scannen nach Service-UUID, Bonden, MTU aushandeln, Authentifizieren, Reconnect mit Backoff.
- **Warnungen**
  - TTS deutsch: „Achtung, LKW von rechts“.
  - Audio-Fokus als Navigationsansage mit Ducking.
  - Vibrationsmuster je Stufe.
  - Heads-up-Benachrichtigung, optional ein Vollbild-Intent.
- **Fallback-Position:** Fused Location, nur aktiv, solange der Pi „kein Fix“ meldet.
- **Anzeige**
  - Activity mit WebView auf die gebündelte Symbol-Anzeige.
  - `app.js` bekommt eine zweite Datenquelle (Bridge statt WebSocket).
  - `situation`-Benachrichtigungen nur, solange die Activity sichtbar ist.
- **Einrichtung:** Bluetooth-Berechtigungen, Benachrichtigungen, Standort, Ausnahme von der Akku-Optimierung, Hinweise für OxygenOS, Kopplung.
- **Build:** JDK, Android SDK 36 und Gradle im Container. Keystore und PSK unter `build/android/` (nicht im Git), Ergebnis `dist/pedalfunk-esp32.apk`, Installation per Sideload.
- **Tests:** JVM-Unit-Tests (CBOR, Fragmentierung, Event → Warnung). BLE und Gerät testet der Nutzer.

## Bekannte Risiken

| Risiko | Umgang |
|---|---|
| OxygenOS beendet Hintergrund-Apps aggressiv | Ausnahme von der Akku-Optimierung, „Automatisch starten“ erlauben, App in den zuletzt verwendeten Apps sperren; in Einrichtung und Doku |
| BLE-Reconnect auf Android ist fehleranfällig | eigene Zustandsmaschine, Watchdog über das `status`-Lebenszeichen, Warnung/Ansage bei Verbindungsverlust |
| „Just Works“-Kopplung ohne MITM-Schutz | kurzes Kopplungsfenster, danach nur gebondete Geräte, zusätzlich PSK-Challenge-Response |
| Vollbild-Intent seit Android 14 eingeschränkt | Freigabe durch den Nutzer; sonst Heads-up |
| GNSS-Stick ohne Flash vergisst die 5-Hz-Einstellung | Rate bei jedem Start per systemd-Dienst setzen |
| BLE lässt sich im Container kaum testen | gleiche Nachrichten auch über den lokalen WebSocket; BLE-Ende-zu-Ende-Test auf dem Pi |
