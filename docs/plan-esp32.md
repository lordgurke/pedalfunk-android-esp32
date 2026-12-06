# Plan: ESP32-C5 als ITS-G5-Empfänger per USB am Smartphone

Ein ESP32-C5 empfängt die ITS-G5-Frames und hängt per USB am Smartphone. Die App dekodiert und bewertet
selbst, mit demselben C++-Code wie its-rx auf dem Pi. Die Bewertung dazu steht in
[esp32-empfaenger.md](esp32-empfaenger.md).

Stand: 2026-10-23. Die Stufen 1 bis 5 sind umgesetzt und seit dem 2026-10-23 in `main`. Stufe 4 wurde als
Spike vorgezogen. Firmware 0.2 läuft auf dem Board, die App empfängt darüber am Smartphone.
- **Fahrtest auf 5900 MHz:** lief laut Rückmeldung vom 2026-10-23 ohne Auffälligkeiten. Messwerte dazu sind nicht
  festgehalten.
- **Über die Luft:** Der ESP ist samt Platinenantenne rund 16 dB empfindlicher als der Pi mit AR9280
  ([rf-test.md](rf-test.md)).
- **Offen:** der Rest von Stufe 6 (Zeitbasis, Stromaufnahme, Rechenlast, Doku, Lizenzen) und der Vergleich mit dem
  OTM-Node aus Stufe 3.

Alles Weitere startet auf eigene Ansage, auf einem eigenen Branch.

## Entscheidungen

| Thema | Entscheidung | Begründung |
|---|---|---|
| Umfang | nur USB, Position und Zeit aus dem Smartphone | kein GNSS-Modul am ESP, kein Bluetooth (Entscheidung vom 2026-10-12) |
| Aufteilung | ESP liefert rohe 802.11-Frames, die App dekodiert und bewertet | derselbe C++-Code wie auf dem Pi, kein Vanetza auf dem C5 |
| Board | ESP32-C5 N16R8 „DEV-Kit V2.0“ (Nachbau mit Tastern), 16 MB Flash, 8 MB PSRAM | bestellt am 2026-10-19; zwei USB-C-Buchsen, siehe „Board“ |
| Anbindung | USB-Serial/JTAG des C5 (CDC-ACM) über die Buchse „USB“, nur ESP → Smartphone | einzige USB-Schnittstelle des C5; Rückkanal wird nicht gebraucht |
| Konsole | UART0 über die Buchse „UART“, nicht auf USB-Serial/JTAG | der Datenstrom zum Smartphone bleibt frei von Logs |
| PSRAM | zunächst aus, Warteschlange im internen RAM | erst nachziehen, wenn der Zähler „Warteschlange voll“ im Fahrtest steigt |
| Firmware | eigenes ESP-IDF-Projekt unter `firmware/esp32c5/`, Apache-2.0 | die OTM-Firmware hat keine Lizenz und dient nur als Nachweis, dass der C5 auf 5900 MHz empfängt |
| ESP-IDF | fest v6.1, Build im Container | die PHY-Aufrufe sind undokumentiert und können mit jeder Version brechen |
| Ego-Position | Smartphone (`EgoFeed`, 1 Hz, Kurs-Fusion wie bisher) | kein GNSS am ESP |
| Antenne | Platinenantenne des Boards | Entscheidung vom 2026-10-15; Fahrtest ohne Auffälligkeiten. Die IPEX-Buchse des Moduls hängt nicht am HF-Pfad, siehe „Board“ |
| Zeitbasis | `use-generation-time` zunächst aus (wie die Vorgabe am Pi), GNSS-Zeit erst in Stufe 6 | Smartphone-Systemzeit ist zu ungenau |
| Logik in der App | NDK-Bibliothek, Nachrichten als dasselbe CBOR wie über BLE | `WarnerService`, Ansagen und Anzeige bleiben unverändert |
| Android-USB | eigene Klasse auf der USB-Host-API, keine Fremdbibliothek | lesen von einem Bulk-Endpoint reicht |
| Pi-Pfad | bleibt Referenz und läuft nach jedem Schritt unverändert | `build-native` mit allen Tests ist das Kriterium |

## Architektur

```
ESP32-C5 (firmware/esp32c5)            Android-App
───────────────────────────            ─────────────────────────────────────────────
WLAN im Modus NULL, Promiscuous        EspUsbDevice (USB-Host, Bulk-IN)
phy_11p_set / phy_change_channel(5900)   │ Bytes
Filter: Datenframes, Broadcast           ▼
COBS + CRC-32  ── USB CDC ───────────► libitsengine.so (JNI)
Status jede Sekunde                      UsbStreamDecoder → dot11ToEthernet → InjectedLink
                                         ItsReceiver → Tracker → SituationPublisher
                                         CborClientSession ──► CBOR ──► UsbWarner
EgoFeed (Smartphone-GNSS) ──► EgoMessage (CBOR) ──► RemoteEgoSource     │
                                                                    ▼
                                       WarnerService (wie bisher: AlertPolicy, WarnerHub)
```

## Board

ESP32-C5 N16R8 „DEV-Kit V2.0“, ein Nachbau des DevKitC-1. Statt des WROOM sitzt ein Fremdmodul „XH-C5E“
drauf (ESP32-C5-N16R8, FCC-ID `2BCLR-XH-C5E`), mit Platinenantenne und IPEX-Buchse (U.FL/MHF1) im Ausschnitt
des Moduls. Ein Datenblatt dazu ist nicht zu finden.

| Buchse | Anschluss im C5 | Erwartet bei `lsusb` | Verwendung |
|---|---|---|---|
| „USB“ | USB-Serial/JTAG (GPIO13/14) | `303a:1001` | Smartphone (Datenstrom), Gerätefilter der App |
| „UART“ | UART0 über Brückenchip | CH343 `1a86:55d3` oder CP2102N `10c4:ea60` | Rechner: Konsole, Logs, Flashen |

- Geliefert und geprüft am 2026-10-20: Die Buchse „USB“ meldet sich als `303a:1001` (Treiber
  `cdc_acm`, `/dev/ttyACM0`). Interface 0 ist CDC-Steuerung (Interrupt-IN `0x82`), Interface 1
  CDC-Daten (Bulk-IN `0x81`, Bulk-OUT `0x01`, je 64 Byte), Interface 2 JTAG (herstellerspezifisch).
  Das passt zu `EspUsbDevice` der App.
- RGB-LED an GPIO27 (Siebdruck „RGB@IO27“, Bauform wie WS2812), wie beim DevKitC-1. Die Pins der Taster
  sind nicht dokumentiert, sie kommen per Kconfig.
- IPEX-Buchse: **hängt nicht am HF-Pfad** (geprüft am 2026-10-23). Ob eine Kyocera-Antenne dran ist oder nicht,
  macht in zwei Aufbauten keinen Unterschied. Ein Suchlauf über alle freien GPIOs (Branch `esp32-antennensuche`,
  [rf-test.md](rf-test.md)) schaltet auch nichts um. Vermutlich eine 0-Ω-Brücke auf der Seite der Platinenantenne.
  Eine externe Antenne gibt es nur nach Umlöten.
- Die Lage der Platinenantenne macht viel aus: Derselbe Aufbau zeigte je nach Lage und Ausrichtung des Boards
  bis zu 15 dB Unterschied im RSSI. Für den Einbau am Rad heißt das, Ausrichtung und Umgebung sind wichtig.
- Ob die 5-V-Leitungen beider Buchsen per Diode entkoppelt sind, ist vor dem gleichzeitigen
  Anstecken an Smartphone und Rechner zu prüfen (Schaltplan oder Multimeter).

## USB-Protokoll (Version 1)

Datensätze, einzeln COBS-kodiert, getrennt durch `0x00`. Inhalt: `Typ (1 Byte) | Nutzlast | CRC-32 (LE)`.
Längster Datensatz 2415 Byte (2400 Byte Frame), längere verwirft der Dekoder. Die Felder im Einzelnen
stehen in [esp32.md](esp32.md).

| Typ | Nutzlast |
|---|---|
| `0x01` Frame | ESP-Zeit in µs (u64 LE), RSSI (i8), Flags (u8, Bit 0: FCS enthalten), roher 802.11-Frame |
| `0x02` Status, jede Sekunde | Protokollversion, Firmware-Version, Kanal in MHz, Funk bereit, Zähler (empfangen, Warteschlange voll, USB voll), Laufzeit |
| `0x11` | Position des Mitschnitt-Schreibers (Smartphone), siehe esp32.md |
| `0x10`, `0x12`–`0x1F` | reserviert für ein GNSS am ESP und PPS |

- Die Firmware liest nichts vom Smartphone. Nach dem Start sendet sie zuerst ein einzelnes `0x00`.
- Die Konsole der Firmware liegt auf UART0 (Buchse „UART“). ESP-IDF spiegelt sie sonst zusätzlich
  auf USB-Serial/JTAG, deshalb `CONFIG_ESP_CONSOLE_UART_DEFAULT=y` und
  `CONFIG_ESP_CONSOLE_SECONDARY_NONE=y` in `sdkconfig.defaults`.
- Bootmeldungen des ROM kommen trotzdem auf beiden Buchsen. Die übersteht der Dekoder über
  Trennzeichen und CRC.
- Beschrieben wird das Format in `docs/esp32.md`, geprüft über gemeinsame Testvektoren in
  `src/tests/fixtures/usb-stream-vectors.json` (C++ und Python).

## Stufen

Stufe 1 und 2 kommen ohne ESP-Hardware aus.

### Stufe 1 – Umbauten in `src/` (Pi unverändert)

Umgesetzt am 2026-10-19.

- **Link-Schnittstelle:** `ItsReceiver` hängt an `FrameLink` und `RuntimeDriver`. `InjectedLink`
  (`engine/injected_link.hpp`) speist Rahmen per Aufruf ein und meldet `isUp()` nach `setUp()`;
  `its-record-report` nutzt ihn statt des eigenen `ReplayLink`.
- **802.11 nach Ethernet in C++:** `core/dot11_frame.{hpp,cpp}` mit denselben Ablehnungsgründen wie
  `dot11_to_ethernet()` in der MQTT-Brücke, Tests aus `test_frames.py` übernommen. Eigene CRC-32 in
  `core/crc32.{hpp,cpp}`, auch für das USB-Protokoll.
- **Bibliothek** `citsbike-engine` (`src/engine/`): `ItsReceiver`, Ego-Quellen ohne gpsd,
  `SituationPublisher`, `CborClientSession`, `TimeTrigger`, `RoadMapReloader`, `InjectedLink` und die
  Schnittstellen `ClientHub`/`SituationSink`.
  - `SituationPublisher` aus `its-rx/main.cpp` herausgelöst. Einstellungen über `PublisherSettings`,
    die Karten-Bestellung ist ein Rückruf (`setMapOrderHandler()`); ohne ihn meldet der Status sie als
    nicht unterstützt. Das Schreiben der Auftragsdatei bleibt in `its-rx`.
  - `RoadMapReloader` ohne eigenes `SIGHUP`, dafür `rescan()`. `its-rx` hängt SIGHUP daran, aber nur
    mit Karte – ohne Karte bleibt SIGHUP unbehandelt wie bisher.
  - `TimeTrigger` nimmt eine Uhr (`UtcClock`, Vorgabe Systemzeit). Sie darf nicht rückwärts laufen,
    `ManualRuntime` prüft das nur per `assert`.
  - `GpsdEgoSource` liegt in `its-rx/gpsd_ego_source.{hpp,cpp}`, die Engine braucht kein libgps.
- **CBOR ohne Transport:** `CborClientSession` verteilt Client-Nachrichten an den `ClientHub`, merkt
  den Status und liefert die Nachrichten zum Lagebild samt Kreuzungssicht mit Auffrischung.
  `BleTransport` nutzt sie, Fragmentierung und Anmeldung bleiben dort.
- **CMake:** `src/libraries.cmake` bindet Vanetza ein (Optionen setzt der Aufrufer vorher) und
  definiert `citsbike-core`, `-v2x`, `-map`, `-protocol-cbor` (ohne Boost.JSON und OpenSSL; dafür
  liegt `mapOrderToJson()` jetzt in `protocol/map_order_json.{hpp,cpp}`) und `-engine`. Der
  NDK-Build der App linkt `citsbike-engine` und baut sie damit bei jedem App-Build mit.
- **Aus dem Review des Spikes:** `fromHex` einmal in `src/tests/fixtures/hex.hpp` (wirft bei
  kaputtem Hex-Text); `VANETZA_TAG` nur noch in `docker-compose.yml`; NDK-, CMake-Version und
  API-Stufe der Abhängigkeiten nur noch in `docker/android/Dockerfile` (Gradle liest sie aus der
  Umgebung und prüft `minSdk`); OpenSSL nur als libcrypto; kein Scan nach C++20-Modulen mehr
  (betraf jede Datei von Vanetza, auch am Pi).
- **Kriterium:** erfüllt. `build-native` mit 321 Tests grün, `build-android` grün. `sim` und
  `sim-mqtt` je zweimal mit altem und neuem `its-rx` (45 s, gleiche Szenarien): gleiche Zahl an CAM
  (1792) und Events; die Unterschiede (Reihenfolge einzelner Zeilen, einmal ein `warning-update`
  mehr) treten genauso zwischen zwei Läufen desselben Stands auf.

### Stufe 2 – USB-Strom in C++, its-rx liest vom ESP

Umgesetzt am 2026-10-19.

- **`core/usb_stream.{hpp,cpp}`:** COBS, Datensätze lesen und schreiben, `UsbStreamDecoder` mit
  Zählern für COBS-, CRC- und Längenfehler, unbekannte Typen und zu kurze Nutzlasten. Ein längerer
  Status einer neueren Firmware wird angenommen. Dazu `ethernetToDot11()` in `core/dot11_frame` als
  Gegenrichtung für Tests.
- **`EspLink` in `src/engine/`:** `InjectedLink` für den USB-Strom. Prüft eine gemeldete FCS, wandelt
  in Ethernet, zählt Ablehnungen; `isUp()` aus dem Status (höchstens 3 s alt, „Funk bereit“).
  Meldet geänderten Status an einen Rückruf.
- **`ReceiverEngine` in `src/engine/`:** besitzt `io_context` mit eigenem Thread, `TimeTrigger`,
  `EspLink`, `ItsReceiver`, Tracker, Karte (Verzeichnis, neu eingelesen auf `rescanMaps()`),
  `SituationPublisher`, `RemoteEgoSource` und `CborClientSession`. Hinein (threadsicher): USB-Bytes,
  Client-CBOR. Heraus: dieselben CBOR-Nachrichten wie per BLE, über einen Rückruf aus dem Thread der
  Engine. Karten-Bestellungen nimmt sie nicht an (Status: nicht unterstützt). Die Verdrahtung von
  Empfänger, Trackern und Karte teilt sie mit its-rx (`receiver_wiring`).
- **its-rx:** `[link] source = serial`, `device = /dev/ttyACM0` (`SerialEspReader`): roh und nur
  lesend geöffnet, DTR/RTS unangetastet, nach dem Abziehen alle 2 s neu. Beispiel in
  `config/its-rx.conf.example`.
- **`tools/esp-sim/esp_sim.py`:** erzeugt den USB-Strom ohne Hardware, aus its-sim (Interface) oder
  per MQTT (OTM-Feed, Argumente wie die MQTT-Brücke). Ausgabe in eine **FIFO statt eines pty**:
  esp-sim und its-rx laufen in getrennten Containern, ein pty bliebe in der devpts-Instanz seines
  Containers. Compose-Profil `sim-esp`, Konfiguration `config/its-rx.esp-sim.conf`.
- **Tests:** gtest für COBS (Beispiele aus der Literatur), Datensätze gegen die gemeinsamen Vektoren,
  Bootmeldungen, verfälschte, abgeschnittene und überlange Datensätze, `EspLink` (Statusfrist, FCS,
  Ablehnung) und `ReceiverEngine` von USB-Bytes bis zum CBOR-Lagebild mit einem echten GN-Rahmen der
  Fixture-CAM (`tests/fixtures/gn_frame_factory.hpp`, aus dem Test von its-record-report). Python:
  `tools/esp-sim/test_usb_stream.py`.
- **Kriterium:** erfüllt. `build-native` mit 339 Tests grün, `build-android` grün. `sim-esp` über
  45 s: 1792 CAM und 19 Events wie `sim`; esp-sim neu gestartet: „ESP getrennt“, Funk nach 3 s aus,
  danach wieder verbunden.

### Stufe 3 – Firmware

Umgesetzt am 2026-10-20, am Rechner auf dem Board geprüft (docs/esp32.md, „Am Rechner geprüft“).

- **Projekt** `firmware/esp32c5/` (Firmware 0.2): `main/main.c` (Start, Status jede Sekunde), `radio.c`,
  `usb_link.c`, `usb_record.c` (COBS, CRC, Datensätze in reinem C), `version.h`, `Kconfig.projbuild`
  (Frequenz, Warteschlange, Sendepuffer). LED und Taster nutzt die Firmware bisher nicht.
- **Funk:** Speicher im RAM, `WIFI_MODE_NULL`, Promiscuous auf Datenframes, dann `phy_11p_set(1, 0)`,
  `esp_wifi_set_channel(140, …)`, `phy_change_channel(5900, 1, 0, 0)` – die Reihenfolge wie bei OTM,
  der Code eigen. Ohne `esp_wifi_start()`, wie auch Espressifs Sniffer-Beispiel. Im Rückruf nur
  prüfen und kopieren: `rx_state` fehlerfrei, Adresse 1 Broadcast, Zeit aus `esp_timer`. `dump_len`
  ist ohne FCS, das Flag bleibt aus.
- **USB:** Treiber `usb_serial_jtag` (Sendepuffer 8 KB), Warteschlange mit 64 Plätzen, eigene
  Sende-Task. Volle Warteschlange oder hängendes USB: verwerfen und zählen, nie blockieren. Nach
  einem halb geschriebenen Datensatz folgt erst ein Trennzeichen.
- **Sendeverbot:** `check_no_tx.sh` bei jedem Bau (Quellen, `sdkconfig`, gelinkte Symbole). Gebaut
  wird nur `main` mit Abhängigkeiten (`set(COMPONENTS main)`), Bluetooth und 802.15.4 sind gar nicht
  drin.
- **Build:** Compose-Dienst `build-firmware` mit `espressif/idf:v6.1` per Digest, Ergebnis nach
  `dist/pedalfunk-esp32c5/`. `flash-firmware` flasht über die Buchse „USB“. Testfirmware für
  das SRD-Band per `FIRMWARE_FREQUENCY_MHZ`.
- **Am Rechner geprüft:** Flashen, „Funk bereit, 5900 MHz“, its-rx mit `link.source = serial`.
  Öffnen setzt nicht zurück, ohne DTR und RTS sendet der ESP weiter. Am Schreibtisch kein Empfang.
- **Labortest im SRD-Band (5800 MHz):** `tools/rf-test/esp-test.sh` mit HackRF über die Luft.
  - Nach dem Start empfängt der ESP 98 % der Testrahmen, über 15 min gleichbleibend, und alle kommen
    fehlerfrei am Rechner an.
  - Einmal war der Funk bis zum Neustart taub, nachstellen ließ es sich nicht (docs/rf-test.md).
  - Seit Firmware 0.2 gibt es deshalb Diagnosezähler im Status (gesehen, gestört, nicht Broadcast,
    falsche Länge, 11p erneuert). Außerdem erneuert die Firmware die 802.11p-Einstellung alle 30 s,
    das kostet je rund 20 ms Empfang.
  - Die Debug-Seite der App zeigt die Zähler an.
- **Kriterium teilweise erfüllt:** Echte Rahmen auf 5900 MHz kommen an. Der Fahrtest mit der App lief ohne
  Auffälligkeiten, im SRD-Band dekodierte die App 98 % der SPATEM. Offen ist der Vergleich in Reichweite des
  OTM-Nodes: Stationen und Zählerstände gegen dessen MQTT-Feed im selben Zeitraum.

### Stufe 4 – Native Bibliothek für Android

Als Spike vorgezogen (2026-10-19), weil hier das größte Risiko lag. Ergebnis: Vanetza, `citsbike-core`,
`-v2x`, `-map` und `ItsReceiver` bauen mit dem NDK und landen in der APK.

- **`docker/android/Dockerfile`:** NDK r29 (`29.0.14206865`) und CMake 3.31.6 per `sdkmanager`,
  Vanetza mit demselben `VANETZA_TAG` wie `docker/build`. Für `arm64-v8a` statisch vorgebaut
  (`build-native-deps.sh`): Boost 1.83 (Header und `date_time`, mit CMake-Paketdateien),
  GeographicLib 2.5 und OpenSSL 3.5 (nur libcrypto). Versionen von Boost und GeographicLib wie in
  Debian trixie.
- **OpenSSL statt „kein Krypto“:** Vanetzas Security-Komponente bricht ohne Backend mit
  `no SHA256 implementation available` ab, auch wenn Signaturen nicht geprüft werden. Crypto++
  bleibt draußen.
- **asn1c unter Bionic:** `GeneralizedTime.c` erkennt Android nicht und fällt auf `_timezone`
  zurück. `HAVE_TM_GMTOFF` für `asn1_support` behebt das, Vanetza selbst bleibt unverändert.
- **`src/libraries.cmake`:** `citsbike-core`, `-v2x` und `-map`, eingebunden von `src/CMakeLists.txt`
  und `android/app/src/main/cpp/CMakeLists.txt`.
- **`android/app/src/main/cpp/`:** `jni_bridge.cpp` enthält bisher nur einen Selbsttest (CAM,
  SPATEM, MAPEM aus den Test-Fixtures dekodieren, `ItsReceiver` aufbauen), aufrufbar auf der
  Debug-Seite. Mit Stufe 2 kapselt sie `ReceiverEngine`, die Fixtures fliegen dann raus.
- **`android/app/build.gradle.kts`:** `externalNativeBuild`, `abiFilters` nur `arm64-v8a`, `c++_static`.
- **Ergebnis:** `libitsengine.so` 6,0 MB (gestrippt), braucht nur `libc`, `libm`, `libdl`, `libz`,
  exportiert nur die JNI-Funktionen, LOAD-Segmente auf 16 KB ausgerichtet. Die APK wächst um
  etwa 6 MB. Aufgeschlüsselt ist die Größe nicht. Bekannt ist, dass OpenSSL über `SHA384()` die
  EVP-Initialisierung samt BIO nachzieht (Socket-Funktionen unter den importierten Symbolen).
- **Auf dem Smartphone (2026-10-19):** Der Selbsttest auf der Debug-Seite dekodiert CAM (Station 1002002,
  30 km/h), SPATEM und MAPEM (je eine Kreuzung) und baut den GN-Router auf, wie auf dem Pi.
- **Kriterium:** `docker compose run --rm build-android` liefert eine APK mit der Bibliothek. Erfüllt.

### Stufe 5 – App

Umgesetzt am 2026-10-19, ohne ESP geprüft (JVM-Tests, Build). Auf dem Smartphone lief die Wiedergabe eines
Mitschnitts aus esp-sim (its-sim, 20 s) durch die Engine der App.

Am 2026-10-20 mit dem ESP am Smartphone geprüft, über USB-C-OTG und mit der Testfirmware für 5800 MHz:
- Die App meldet „ESP32 verbunden“.
- Testrahmen des HackRF: 98 % gesehen, keine Fehler im USB-Strom.
- Echte Rahmen vom OTM-Node, über den HackRF gesendet: 98 % der SPATEM dekodiert.
- Die Ampel erschien im Lagebild.
- Beim Anstecken bietet Android Pedalfunk an, mit „Immer“ ist die Freigabe erteilt.
- Bei ausgeschaltetem Bildschirm kamen 30 s Testrahmen so gut wie vollständig an, die Verbindung
  blieb die ganze Zeit stehen (Wake-Lock).

- **`engine/ItsEngine.kt`, `NativeEngine.kt`:** JNI-Hülle der `ReceiverEngine` (anlegen mit
  Kartenpfaden, USB-Bytes, Client-Nachricht, Karten neu einlesen, Diagnose, schließen). Der
  Rückruf mit CBOR kommt aus dem Thread der Engine. `jni_bridge.cpp` hängt ihn an die JVM und
  löst ihn beim Thread-Ende über einen `pthread_key`. Paket `engine`, weil `native` in Java ein
  Schlüsselwort ist. Der Selbsttest der Debug-Seite bleibt.
- **`link/WarnerLink.kt`:** Schnittstelle aus `WarnerConnection` (`run()`,
  `sendClientMessage()`, `Listener`), dazu `ConnectionState` aus `ble` umgezogen.
- **`usb/EspUsbDevice.kt`:** Gerätefilter `303a:1001`, Freigabe (bei Ablehnung erst nach neuem
  Anstecken wieder gefragt), CDC-Daten-Interface, Bulk-IN mit 500 ms Zeitlimit. Abgezogen heißt:
  das Gerät fehlt in der Liste. DTR/RTS bleiben unberührt.
- **`usb/UsbWarner.kt`:** Bytes in die Engine, deren Nachrichten über `Messages.decode()` an den
  `Listener`, im Takt einer Coroutine statt im Thread der Engine. Wie bei BLE: Lagebild nur bei
  Bedarf, ohne ESP keine Nachrichten. Nach dem Anstecken 5 s Schonfrist, bevor „Funk nicht bereit“
  durchgeht. Die Engine überdauert Abziehen und Wiederanstecken.
- **Mitschnitt und Wiedergabe (`usb/UsbCapture.kt`):** Format `PFUSB001` mit Zeitstempel je Block
  (docs/esp32.md). Die App schneidet mit und spielt ab, esp-sim schreibt dasselbe Format
  (`--capture`). Damit läuft der ganze App-Weg ohne ESP.
- **`WarnerService`:** wählt den Link nach der Einstellung „Empfänger“ (automatisch, Pi per
  Bluetooth, ESP32 per USB), dem gesteckten ESP und einer laufenden Wiedergabe (`selectLink()`)
  und startet ihn bei jeder Änderung neu. Ohne Bluetooth-Berechtigung gilt bei „automatisch“ USB.
  Wake-Lock, solange der ESP verbunden ist. `EgoMessage` und `ConfigMessage` gehen über den
  jeweiligen Link, die Karten-Bestellung entfällt am USB (Status: nicht unterstützt).
- **Karten:** Die Engine liest die Einzelkarte und das Regionsverzeichnis aus `MapStore`, neu bei
  jeder Änderung von `WarnerHub.mapRevision`.
- **Manifest:** `android.hardware.usb.host` und `bluetooth_le` nicht mehr zwingend,
  `USB_DEVICE_ATTACHED` mit `res/xml/usb_device_filter.xml` an `MainActivity`, `WAKE_LOCK`.
  Mitschnitte über den vorhandenen FileProvider (`usb/`).
- **Oberfläche:** Statustexte je Weg („Warte auf ESP32 am USB“, „USB-Freigabe bestätigen“, „ESP32
  verbunden“, „Mitschnitt läuft“). Bluetooth-Berechtigungen nur, wenn der Pi in Frage kommt.
- **Debug-Seite:** Zähler von ESP, USB-Strom, 802.11 und Dekoder (`ReceiverEngine::diagnostics()`),
  Mitschnitt an/aus und teilen, Mitschnitt abspielen.
- **Tests (JVM):** Auswahl des Links, Mitschnittformat (auch eine von esp-sim erzeugte Datei),
  `UsbWarner` mit nachgestellter Engine und Quelle (Zustände, Bytes, Weitergabe, Schonfrist,
  Engine startet nicht). Dazu in C++ `ReceiverEngine::diagnostics()` im Engine-Test.
- **Am Gerät:** alles geprüft (siehe oben). Den Empfang echter Frames auf 5900 MHz unterwegs hat der Fahrtest
  bestätigt (Stufe 6).

### Stufe 6 – Fahrtest, Zeitbasis, Doku

Stand 2026-10-23: Der Fahrtest lief ohne Auffälligkeiten. Gemessen ist davon noch nichts, die Punkte unten
sind offen.

- **Messen:** Empfang am Rad (Platinenantenne, Abschattung), Stromaufnahme des ESP am Smartphone,
  Rechenlast der App, Verhalten bei ausgeschaltetem Bildschirm.
- **Zeitbasis:** Versatz zwischen GNSS-Zeit (`Location.getTime()` mit `elapsedRealtimeNanos`) und
  Systemzeit bestimmen und über die einstellbare Uhr an die Engine geben. `use-generation-time`
  erst einschalten, wenn die Streuung im Fahrtest klein genug ist.
- **Doku:** `docs/esp32.md` (Bau, Flashen, Protokoll, Betrieb), `docs/android.md`, `README.md`.
- **Lizenzen:** Für die native Bibliothek der App erledigt (Lizenzseite mit den Texten, `NOTICE`,
  `docs/lizenzen.md`). Offen sind ESP-IDF samt Funk-Bibliotheken und die Veröffentlichung des
  Quelltexts unter https://pedalfunk.app, auf die die App für Vanetza (LGPL-3.0) verweist.
  `tools/license/spdx_headers.py` auf die Firmware-Quellen erweitern.

## Bekannte Risiken

| Risiko | Umgang |
|---|---|
| Vanetza baut nicht für Android (Boost per `find_package`, C++20 mit libc++ des NDK) | ausgeräumt: baut und läuft auf dem Smartphone seit dem Spike (2026-10-19) |
| PHY-Aufrufe ändern sich | ESP-IDF fest, Status meldet "Funk bereit" nur nach erfolgreichem Umschalten |
| USB-Serial/JTAG setzt den Chip über DTR/RTS zurück | geprüft: Öffnen setzt nicht zurück, ohne DTR und RTS sendet er weiter; die Leitungen bleiben unangetastet |
| Board ist ein Nachbau ohne Schaltplan | Buchsen per `lsusb` bestätigen, Pins per Kconfig, 5-V-Entkopplung vor Doppelbetrieb prüfen |
| Android hält den Lese-Thread nicht wach | Vordergrund-Dienst wie bisher, zusätzlich Wake-Lock, solange der ESP steckt |
| Smartphone speist den ESP und kann nicht laden | messen; Hub mit Power Delivery als Ausweg dokumentieren |
| 1 Hz Smartphone-GNSS | bekannt und hingenommen; `0x10` hält den Weg für ein GNSS am ESP offen |
| Dichte Verkehrslage füllt die Warteschlange | Zähler im Status, Grenze im Fahrtest bestimmen |

## Offen

- Am Board noch zu klären: Kennung der Buchse „UART“ (`lsusb`), Pins der Taster, Entkopplung der
  5-V-Leitungen beider Buchsen.

## Betroffene Dateien

- `src/engine/` (aus `src/its-rx/` verschoben bzw. neu), `src/its-rx/main.cpp`,
  `gpsd_ego_source.{hpp,cpp}`, `serial_esp_reader.{hpp,cpp}`, `ble/ble_transport.{hpp,cpp}`,
  `src/core/crc32`, `dot11_frame`, `usb_stream`
- `tools/esp-sim/`, `config/its-rx.esp-sim.conf`, `docs/esp32.md`
- `src/protocol/map_order{,_json}.{hpp,cpp}`, `src/CMakeLists.txt`, `src/libraries.cmake`
- `tools/mqtt-bridge/its_mqtt_bridge.py`, `test_frames.py`
- `android/app/build.gradle.kts`, `AndroidManifest.xml`, `service/WarnerService.kt`, `WarnerHub.kt`,
  `ble/WarnerConnection.kt`, `map/MapStore.kt`, `link/`, `usb/`, `engine/`, `ui/DebugActivity.kt`,
  `ui/SettingsActivity.kt`, `ui/MainActivity.kt`, `ui/ConnectionStateText.kt`, `src/main/cpp/jni_bridge.cpp`
- `docker/android/Dockerfile`, `build-native-deps.sh`, `docker/build/Dockerfile`, `docker-compose.yml`
