# ESP32-C5 als Empfänger am Smartphone (Bewertung)

Stand: 2026-10-12. Reine Bewertung, nichts davon ist umgesetzt. Der Pi bleibt die Referenzplattform
(`docs/plan-android.md`), der ESP wäre eine zweite, leichtere Variante.

Der Umsetzungsplan für den USB-Weg steht in [plan-esp32.md](plan-esp32.md).

## Idee

Ein ESP32-C5 empfängt die ITS-G5-Frames und hängt per USB am Smartphone (Strom und Daten). Die App
übernimmt alles, was heute `its-rx` auf dem Pi erledigt.

Vorbild ist der Empfänger von opentrafficmap.org
([Folien GLT26](https://pretalx.linuxtage.at/media/glt26/submissions/SRQ3M9/resources/C-ITS__Mit_einem_ESP32_Ampeln_2eRw7Fx.pdf),
Seite 17, Quellen unter <https://codeberg.org/opentrafficmap>):

- Der C5 kann offiziell kein 802.11p. OTM ruft zwei undokumentierte Funktionen aus `libphy.a` auf:
  `phy_11p_set(1, 0)` und `phy_change_channel(5900, 1, 0, 0)`.
- Die Firmware dekodiert nichts. Sie reicht rohe 802.11-Broadcast-Frames per MQTT weiter, dekodiert
  wird serverseitig mit Wireshark.
- Reichweite laut OTM mit der Platinenantenne des C5-WROOM: einige 100 m über Reflexionen, über 1 km
  bei Sichtlinie im Stadtgebiet.

Das Frame-Format kennen wir bereits: `tools/mqtt-bridge/its_mqtt_bridge.py` verarbeitet genau diese
Frames aus dem OTM-Feed (`docs/mqtt-bridge.md`).

## Frage

Wo lebt die Logik?

- **Variante A:** ESP dekodiert und bewertet (Decoder und Kollisionserkennung in der Firmware), die
  App bekommt fertige Ereignisse.
- **Variante B:** ESP dekodiert, die App bewertet.
- **Variante C:** ESP liefert rohe Frames, die App dekodiert und bewertet mit dem bestehenden
  C++-Code als NDK-Bibliothek.

## Ergebnis

**Variante C.** Der ESP bleibt ein dummes Funkmodul, die komplette Logik läuft in der App, und zwar
als derselbe C++-Code wie auf dem Pi. Keine Übersetzung nach Kotlin.

### Gegen A und B

- **Vanetza auf dem C5:** Boost, der asn1c-Code und der GN-Router müssten auf einen
  RISC-V-Mikrocontroller mit wenigen hundert KB RAM. Machbarkeit ungeprüft, Aufwand hoch, Nutzen keiner.
- **Die Bewertung braucht Daten aus dem Smartphone:** Ego-Position, Heading-Fusion und Karte
  (`EgoFeed.kt`, `HeadingFusion.kt`, `RoadMapFile.kt`) müssten zum ESP hinunter. Das wäre die
  heutige Aufteilung Pi/Smartphone, nur auf schwächerer Hardware.
- **Updates:** Logik in der Firmware heißt ESP flashen. In der App reicht ein App-Update.
- **Tests:** Die gtest-Suite deckt Kern, Karte und Decoder ab. Sie gilt für Variante C unverändert,
  für A nur mit eigener Testumgebung für die Firmware.
- **OTM-Firmware:** Sie liefert bereits rohe Frames. Für C ist nur der Ausgang zu tauschen (USB
  statt MQTT), für A und B wäre es eine Neuentwicklung.

## Wiederverwendbarkeit des Pi-Codes

| Teil | Android (NDK) | Anmerkung |
|---|---|---|
| `citsbike-core` (`src/core`, ca. 3000 Zeilen) | ja, unverändert | nur Standardbibliothek |
| `citsbike-map` (`src/map`) | ja, unverändert | braucht zlib, im NDK vorhanden |
| `citsbike-v2x` (`src/v2x`) und Vanetza | ja, mit Build-Aufwand | Boost, GeographicLib und Crypto für Android bauen |
| `citsbike-protocol` | teilweise | CBOR ja. Challenge-Auth, Fragmentierung und OpenSSL entfallen im selben Prozess |
| `ItsReceiver` | nach Umbau | hängt an der konkreten Klasse `RxOnlyLink` (AF_PACKET) |
| `TimeTrigger` | voraussichtlich ja | braucht einen asio-`io_context` in einem nativen Thread |
| `GpsdEgoSource`, `its-rx/ble`, `ui_server`, `websocket_sink`, `main.cpp` | nein | Pi-spezifisch |

Der Android-Build von Vanetza samt Abhängigkeiten ist nicht ausprobiert. Das ist der größte
offene Posten beim Aufwand.

### Nötige Umbauten

1. **Link-Schicht abstrahieren.** AF_PACKET gibt es auf Android ohne Root nicht. `ItsReceiver`
   bekommt eine Schnittstelle statt `RxOnlyLink&`, mit zwei Implementierungen: Raw-Socket (Pi) und
   Einspeisung per Funktionsaufruf (App). Nebeneffekt: Die MQTT-Brücke bräuchte kein veth-Paar mehr.
2. **802.11-Header entfernen in C++.** FCS, QoS-Feld und LLC/SNAP abschneiden, Ethernet-Frame mit
   EtherType `0x8947` bilden. Die Logik steht in `its_mqtt_bridge.py` und ist dort getestet.
3. **Ego-Quelle für die App.** Entspricht `RemoteEgoSource`, nur ohne BLE dazwischen.
4. **Verdrahtung.** Das, was `main.cpp` zusammensteckt, als Bibliothek ohne gpsd, BlueZ und HTTP.

### Schnittstelle zur App (JNI)

Schmal halten:

- hinein: rohe Frames, Ego-Meldungen, Konfiguration
- heraus: dieselben CBOR-Nachrichten wie heute über BLE (`message_cbor`)

Damit ist der ESP-Pfad für `WarnerHub` nur ein zweiter Transport neben `WarnerConnection`.
Ansagen, Töne und Anzeige bleiben, wie sie sind.

## USB

- **Schnittstelle:** Der C5 hat nur den fest verdrahteten USB-Serial/JTAG-Controller (CDC-ACM). Er
  ist laut
  [Espressif](https://docs.espressif.com/projects/esp-idf/en/v6.0/esp32c5/api-guides/usb-serial-jtag-console.html)
  reine Hardware und nicht umkonfigurierbar. Der C5 ist damit nur USB-Gerät, nie USB-Host.
- **Android:** USB-Host-API, Bulk-Endpoints, Geräte-Filter auf VID/PID, Freigabe durch den Nutzer,
  Vordergrund-Dienst.
- **Rahmung:** COBS oder SLIP mit CRC, vorneweg ein Typ-Byte (ITS-Frame, GNSS, Status). Pro
  ITS-Frame Länge, RSSI und Empfangszeit des ESP.
- **Datenmenge:** unkritisch. OTM nennt über 3 Mio. Pakete pro Tag an einem ortsfesten Empfänger,
  also rund 40 pro Sekunde mit je wenigen hundert Byte.
- **Latenz:** wenige Millisekunden, gegenüber CAM-Abständen von 100 bis 1000 ms belanglos.

## Ego-Position und Zeitbasis

### Smartphone-GNSS

Die Latenz selbst ist kein Problem, Rate, Genauigkeit und Zeitbasis schon.

- **Latenz:** Jeder Fix trägt `elapsedRealtimeNanos`. Die App bildet daraus das Fix-Alter
  (`PhoneLocation.kt`), der Tracker rechnet die Ego-Position bis zu 2 s hoch
  (`maxEgoExtrapolationSeconds`). Läuft die Logik in der App, entfällt zudem der Weg über BLE zum Pi.
- **Rate:** Angefordert wird 1 Hz, mehr liefern die meisten Smartphones nicht. Bei 25 km/h liegen 7 m
  zwischen zwei Fixes. Geradeaus fängt die Hochrechnung das ab, in Kurven hängt es an `HeadingFusion`.
- **Genauigkeit:** 3 bis 10 m in der Stadt und die Glättung im Smartphone wiegen schwerer als die Latenz.
  Nur per Fahrtest gegen den u-blox zu klären.
- **Zeitbasis:** `generationDeltaTime` braucht absolute Zeit. 100 ms Uhrenfehler sind bei einem Pkw
  mit 50 km/h bereits 1,4 m. Deshalb die GNSS-Zeit nehmen (`Location.getTime()` zusammen mit
  `elapsedRealtimeNanos`), nicht die Systemzeit des Smartphones.

### u-blox am ESP

Ein GNSS-Modul am ESP holt die 5 Hz des Pi zurück und löst die Zeitbasis gleich mit. Die Daten
laufen im selben USB-Strom wie die ITS-Frames.

- **Hardware:** Modul mit UART-Ausgang (NEO-M8N, M9N, M10 als Breakout) samt Antenne mit freier
  Sicht nach oben. Der vorhandene USB-Stick (`1546:01a8`) passt nicht, weil der C5 kein USB-Host ist.
- **Daten:** Nur `UBX-NAV-PVT` einschalten. Die Nachricht hat feste Länge und enthält Position,
  Geschwindigkeit, Kurs, Genauigkeiten, UTC und Gültigkeit. Der ESP reicht sie ungeparst durch.
- **Einrichtung:** Die Firmware setzt Rate und Nachrichtenauswahl bei jedem Start. Module ohne
  Flash vergessen die Einstellung (`docs/plan-android.md`).
- **Zeitbasis über PPS:** Den TIMEPULSE-Ausgang auf einen GPIO legen. Der ESP stempelt die Flanke
  und jeden ITS-Frame mit derselben eigenen Uhr. Die App bildet daraus ESP-Zeit auf UTC ab und ist
  damit unabhängig von USB-Jitter und Smartphone-Uhr. Ohne PPS bleibt nur die Ankunftszeit der
  UBX-Nachricht, die um einige 10 ms schwankt.
- **App:** Neue Ego-Quelle mit UBX-Parser in C++. Auswahl wie auf dem Pi (`SelectingEgoSource`):
  externes GNSS zuerst, Smartphone als Rückfall. Das Smartphone-GNSS kann dann aus bleiben.

Offen:

- Ob der Empfangszeitstempel des WLAN-Treibers (`rx_ctrl.timestamp`) und der Zeitstempel der
  PPS-Flanke aus derselben Uhr kommen. Sonst beim Empfang selbst stempeln.
- Stromaufnahme des Moduls zusätzlich zum ESP, beides aus dem Smartphone.

## Bluetooth statt USB

Möglich, aber nicht mit dem C5 allein.

- **BLE im C5:** vorhanden, nachzurüsten ist dafür nichts. Bluetooth Classic (SPP) kann der C5 nicht.
- **Ein Funkmodul für alles:** Laut
  [Espressif](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c5/api-guides/coexist.html)
  teilen sich WLAN, BLE und 802.15.4 ein RF-Modul im Zeitmultiplex. Solange BLE sendet, ist der
  Empfang auf 5,9 GHz taub. Je mehr Frames ankommen, desto länger sendet BLE.
- **Undokumentierter 11p-Modus:** Ob die Koexistenz-Steuerung nach dem Umschalten den Zustand aus
  `phy_11p_set()` und `phy_change_channel()` wiederherstellt, ist ungeprüft. Der WLAN-Treiber weiß
  von beiden Aufrufen nichts.
- **Durchsatz:** 40 Frames pro Sekunde mit je rund 300 Byte sind etwa 12 kB/s. Das passt bei 2M-PHY
  und MTU 517. Im dichten Verkehr mit einem Vielfachen davon wird es eng, gemessen ist das nicht.
- **Latenz:** grob 15 bis 50 ms je nach Verbindungsintervall, ebenfalls unkritisch.
- **Zweiter Funkchip:** Der C5 empfängt nur, ein zweiter Baustein hängt per UART daran und funkt
  zum Smartphone. Mit ESP32-C3, C6 oder nRF52 per BLE, mit einem klassischen ESP32 per SPP (auf Android
  ein RFCOMM-Socket).
- **Strom:** Ohne USB braucht der ESP einen eigenen Akku. Dafür kann das Smartphone laden.

USB bleibt der erste Weg. Bluetooth lohnt nur mit zweitem Funkchip.

## Risiken und offene Punkte

| Punkt | Bewertung |
|---|---|
| Ego-Position | Nur mit Smartphone-GNSS der größte Verlust gegenüber dem Pi (1 Hz statt 5 Hz, `docs/plan-android.md`). Ein u-blox am ESP gleicht das aus, siehe "Ego-Position und Zeitbasis". |
| Zeitbasis | Die Latenz aus `generationDeltaTime` braucht eine genaue Uhr. Mit u-blox und PPS am ESP gelöst, sonst GNSS-Zeit aus der Location-API statt Systemzeit. Genauigkeit der Location-API nicht gemessen. |
| Strom | Das Smartphone speist den ESP und kann dabei ohne Hub mit Power Delivery nicht laden. Der Vorteil "nur BLE" beim Akku entfällt. Stromaufnahme des C5 im Dauerempfang nicht gemessen. |
| Undokumentierte PHY-Funktionen | Können mit jeder ESP-IDF-Version brechen. IDF-Version festschreiben. |
| Sendeverbot | Die Firmware darf nie senden. In der OTM-Firmware zu prüfen, nicht anzunehmen. |
| Empfang am Fahrrad | Platinenantenne, Abschattung durch den Körper, Montageort. Nur per Fahrtest zu klären. |
| Signaturen | Werden auch auf dem Pi nicht geprüft (`ItsReceiver`), also kein Unterschied. |
| Rechenlast im Smartphone | Nicht gemessen. Auf dem Pi unauffällig. |

## Mögliche Reihenfolge

1. Link-Abstraktion in `ItsReceiver`, Header-Entfernung in C++ (nützt auch der MQTT-Brücke).
2. Vanetza und `citsbike-v2x` für Android bauen, Decoder-Tests auf dem Gerät oder im Emulator.
3. Logik als Bibliothek ohne Pi-Abhängigkeiten, JNI-Anbindung, Einspeisung zunächst aus einer
   Aufzeichnung oder dem OTM-Feed.
4. ESP-Firmware mit USB-Ausgang, USB-Transport in der App.
5. u-blox mit PPS am ESP, UBX-Ego-Quelle in der App.
6. Fahrtest im Vergleich zum Pi, mit Smartphone-GNSS und mit u-blox.

Schritt 1 bis 3 kommen ohne ESP-Hardware aus.
