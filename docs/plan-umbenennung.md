# Plan: Umbenennung des Projekts

Das Projekt soll einen eigenen Namen bekommen. `cits-bicycle` war der Arbeitstitel.
Dieses Dokument hält die Namenssuche und den Umfang einer Umbenennung fest.
**Umbenannt ist noch nichts.** Die Umbenennung startet erst, wenn der Name endgültig feststeht.

Zahlen und Fundstellen: Stand 10.10.2026, Commit `4f4b23f`.

## Namenssuche

Favorit ist **Pedalfunk**, entschieden ist es noch nicht.

| Name | Idee | Prüfung | Stand |
|---|---|---|---|
| **Pedalfunk** | wie Rundfunk, nur fürs Rad | GitHub, PyPI, npm, Packagist, crates.io, AUR frei; `.de/.org/.net/.com/.eu/.app` unregistriert | **Favorit** |
| VRUmm | VRU (Vulnerable Road User) + „Wrumm“ | Register frei; `vrumm.org/.net` frei, `.de/.eu/.com/.app` vergeben (`vrumm.app`: brasilianische Händlersoftware) | Reserve |
| Funkbeere | Himbeere ohne das Markenwort, plus Funk | Register und `.de/.org/.com` frei | möglicher Name für die Hardware-Box |
| x2pedal, V2Pedal, car2pedal | angelehnt an car2x bzw. V2P | Register und `.de/.org/.com` frei | Reserve |
| VRUwarn, Radwarn | wie „Frühwarn“ bzw. KATWARN | Register und Domains frei | verworfen: liest sich als Warnung *vor* Rädern |
| pi2pedal | angelehnt an car2x | frei | verworfen: der Pi ist kein Kommunikationspartner |
| PiRad | Pi + Rad, gesprochen „Pirat“ | Domains und GitHub vergeben, Suche landet bei PI-RADS | verworfen |
| CyclITS, its4all | erste Ideen | nicht geprüft | verworfen (unglückliche Lesart bzw. zu generisch) |

Offen bei allen Namen: Die Markenregister (DPMA, EUIPO) sind nicht direkt abgefragt, nur per Websuche.

Der Raspberry Pi gehört nicht in den Projektnamen: Die Trademark-Regeln von Raspberry Pi verbieten ihre
Marken in Produktnamen und Domains, und der Name würde die Hardware festschreiben.

## Namensschichten im Repository

Im Repository stecken fünf Namensschichten. Nur die ersten vier hängen am Projektnamen.

### 1. Projekt und Repository: `cits-bicycle`

25 Zeilen in 7 Dateien.

- Titel in `README.md`
- `project(cits-bicycle …)` in `src/CMakeLists.txt`
- alle Image-Namen in `docker-compose.yml` (`cits-bicycle/build-native`, `…/build-arm64`, `…/mqtt-bridge` usw.)
- Zertifikats-CN `cits-bicycle regdb` in `docker/kernel/build-kernel.sh`

### 2. Code-Namensraum: `citsbike`

396 Zeilen in 133 Dateien.

- C++: `namespace citsbike` (64 Stellen) und Qualifizierungen `citsbike::…`
- CMake-Targets `citsbike-core`, `-v2x`, `-map`, `-protocol`, `-ble`, `-tests`, `-dbus-tests`
- CMake-Optionen und -Variablen `CITSBIKE_BUILD_TESTS`, `CITSBIKE_BUILD_SIM`, `CITSBIKE_WARNINGS`, `CITSBIKE_FIXTURE_DIR`
- D-Bus-Objektpfad `/org/citsbike/itsrx` in `src/its-rx/ble/ble_transport.hpp`
- Kotlin-Paket `org.citsbike.itswarner` (siehe Schicht 3)

### 3. Android-App: `ITS-Warner` / `its-warner` / `itswarner`

> **Stand 2026-10-26: erledigt.** Paket und `applicationId` sind `app.pedalfunk.esp32`, die Kotlin-Dateien
> liegen unter `android/app/src/main/java/app/pedalfunk/esp32/`, die APK heißt `dist/pedalfunk-esp32.apk`,
> `rootProject.name` ist `pedalfunk-esp32`. Die JNI-Symbole sind mitgewandert; `docker/android/build.sh`
> prüft seitdem bei jedem Bau, dass sie zum Paket passen.
>
> **Nicht mitgewandert:** Keystore-Alias `its-warner` und `CN=ITS-Warner` in `docker/android/build.sh`.
> Der Signierschlüssel hat mit dem App-Namen nichts zu tun, und der Alias im Skript greift ohnehin nur
> bei der Erstanlage – ein vorhandener Keystore behält seinen.
>
> **Die neue `applicationId` macht die App zu einer anderen App:** Ein Update über die alte Installation
> geht nicht, die alte muss deinstalliert werden. Einstellungen und geladene Karten gehen dabei verloren.

- Anzeigename `app_name` in `android/app/src/main/res/values/strings.xml`
- `applicationId` und `namespace` in `android/app/build.gradle.kts`
- `rootProject.name` in `android/settings.gradle.kts`
- Paket `org.citsbike.itswarner`: 42 Kotlin-Dateien (30 in `main`, 12 in `test`) wechseln das Verzeichnis
- sechs Intent-Actions `org.citsbike.itswarner.*` in `WarnerService.kt`
- APK-Name `dist/its-warner.apk`, Keystore-Alias `its-warner` und `CN=ITS-Warner` in `docker/android/build.sh`
- `docs/android.md`, `docs/plan-android.md`

Die Klassennamen `Warner…` (`WarnerService`, `WarnerHub`, `WarnerConnection`, `WarnerSettings`) beschreiben
die Funktion und können bleiben.

### 4. Web-UI: `C-ITS Radwarner`

Eine Stelle: `<title>` in `src/public/index.html`.

### 5. Komponentennamen mit `its-` (kein Projektname)

Diese Namen beschreiben die Funktion der Teile. Sie sind der größte Brocken.

| Name | Umfang | Was dranhängt |
|---|---|---|
| `its-rx` | 351 Zeilen, 86 Dateien | Binary, Debian-Paket, Systembenutzer, systemd-Unit, `/etc/its-rx`, `/var/lib/its-rx`, `/usr/share/its-rx`, `/opt/its`, BLE-Advertising-Name |
| `its_pi` / `its-pi` | 274 Zeilen, 28 Dateien | Ansible-Rolle, Präfix aller Rollenvariablen, `/var/cache/its-pi` |
| `its-sim`, `its-scenario`, `its-mqtt-bridge`, `its-ocb`, `its-kiosk`, `its-map-query`, `its-gnss-rate` | je 7 bis 45 Zeilen | Binaries, Skripte, systemd-Units, `/etc/default/…` |
| `linux-image-its-rpi5` | 18 Zeilen, 11 Dateien | Kernel-Paket, `LOCALVERSION="-v8-16k-its"` |
| `its-daemon-<mac>` | 3 Dateien | Hostname-Muster, mDNS-Name, Eintrag in `build/ssh/known_hosts`. **Umgestellt am 2026-10-11** auf `pedalfunk-<mac>`, ebenso der Bluetooth-Name (vorher `its-rx`) |
| `its0`, `ITS_*` | verstreut | Interface-Name (udev), Umgebungsvariablen der MQTT-Brücke |

**Empfehlung: nicht anfassen.** Eine Umbenennung träfe den laufenden Pi (Paketwechsel, Benutzer, Pfade,
Hostname) und bringt keinen Gewinn, weil die Namen auch unter neuem Projektnamen stimmen.

### Namensneutral, bleibt unverändert

- BLE-UUIDs `76040100-…` bis `76040105-…`: zufällig erzeugt.
- Kartenformat `CBRM` / `CBRM2`: steht als Magic in jeder Kartendatei und im signierten Index. Eine Änderung
  würde alle gebauten Karten ungültig machen.
- Android-intern: SharedPreferences `warner` und `settings`, Notification-Kanäle `service` und `warnings_silent`.
- MQTT-Topic `its/node839/packet`: gehört dem Broker.

## Außerhalb von Git

- GitLab-Projektpfad `m.grobecker/cits-bicycle` und damit die Remote-URL.
- Lokales Verzeichnis `~/git/cits-bicycle`. Nach einer Umbenennung muss `build/` neu gebaut werden.
- Claude-Memory unter `~/.claude/projects/-home-grobi-git-cits-bicycle/`: muss mit dem Verzeichnis umziehen.
- Lokale Docker-Images `cits-bicycle/*`: bleiben liegen, bis sie gelöscht werden.
- Ungetrackte Dateien `.env`, `config/its-rx.conf`, `ansible/inventory.ini`, `ansible/host_vars/*.yml`:
  noch nicht auf Namensbestandteile durchsucht.

## Stolperfallen

- **`applicationId`:** Mit neuer ID ist die App für Android eine neue App. Die installierte wird nicht
  aktualisiert; Kopplung, Einstellungen, Fahrten und Karten auf dem Smartphone gehen verloren. Die
  FileProvider-Authority (`${applicationId}.rides`) zieht automatisch mit.
- **Keystore-Alias:** Wird nur `docker/android/build.sh` geändert, passt der vorhandene Keystore in
  `build/android` nicht mehr und die Signatur schlägt fehl. Entweder den Alias lassen oder den Keystore neu
  erzeugen.
- **Zertifikats-CN `cits-bicycle regdb`:** Das Zertifikat ist in den Kernel eingebaut. Eine Änderung wirkt
  nur bei neuem Schlüssel und erzwingt einen Kernel-Neubau. Empfehlung: lassen.
- **D-Bus-Objektpfad:** Pi-intern, aber die Tests in `src/tests/gatt_dbus_test.cpp` müssen dazu passen.

## Offene Entscheidungen

| Nr. | Frage | Empfehlung |
|---|---|---|
| 1 | Endgültiger Name | Pedalfunk |
| 2 | Umfang: nur Schichten 1 bis 4 oder auch die `its-*`-Komponenten? | nur 1 bis 4 |
| 3 | Kotlin-Paket: `org.<name>.…` oder passend zu einer registrierten Domain (`de.<name>.…`)? | hängt an der Domain |
| 4 | App-Name: Projektname oder weiter „ITS-Warner“ als Name der App im Projekt? | entschieden am 2026-10-11: „Pedalfunk“ |
| 5 | `applicationId` mit umziehen? | ja, solange nur eigene Geräte betroffen sind |
| 6 | GitLab-Projekt und lokales Verzeichnis mit umbenennen? | offen |
| 7 | Domain registrieren, und welche? | offen |

## Vorgehen, sobald der Name feststeht

1. Markenregister (DPMA, EUIPO) direkt abfragen, Domain sichern.
2. Offene Entscheidungen 2 bis 6 klären.
3. Eigener Branch.
4. Schicht 2 (C++-Namensraum, CMake-Targets und -Optionen, D-Bus-Pfad), danach nativer Build und Tests.
5. Schicht 3 (Kotlin-Paket samt Verzeichnissen, `applicationId`, App-Name, Build-Skript), danach
   Android-Build und Tests.
6. Schichten 1 und 4 (README, `project()`, Image-Namen, Web-UI-Titel), danach Images neu bauen.
7. Ungetrackte Dateien durchsehen, Doku nachziehen.
8. Zuletzt GitLab-Projekt, lokales Verzeichnis und Claude-Memory umziehen.
