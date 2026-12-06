# ESP32-C5 als Empfänger am USB

Ein ESP32-C5 empfängt ITS-G5 und reicht die rohen 802.11-Frames über USB weiter. Dekodiert und
bewertet wird beim Empfänger des Stroms: in der App (`ReceiverEngine`, [android.md](android.md),
Abschnitt „ESP32 am USB“) oder in its-rx (`link.source = serial`). Plan und Stand:
[plan-esp32.md](plan-esp32.md).

## Firmware bauen und flashen

```
docker compose run --rm build-firmware   # -> dist/pedalfunk-esp32c5/
docker compose run --rm flash-firmware   # über die Buchse "USB" (/dev/ttyACM0; sonst ESP_DEVICE=…)
```

- **Projekt:** `firmware/esp32c5/` (ESP-IDF, eigener Code, Apache-2.0). Version in `main/version.h`.
- **ESP-IDF:** fest auf v6.1, das Image `espressif/idf` per Digest. Die PHY-Aufrufe für 802.11p
  (`phy_11p_set`, `phy_change_channel` aus `libphy.a`) sind undokumentiert und können sich mit jeder
  Version ändern.
- **Gebaut wird nur, was `main` braucht:** Bluetooth, 802.15.4 und TLS sind gar nicht erst in der
  Firmware.
- **Sendeverbot:** `check_no_tx.sh` läuft bei jedem Bau. Keine Sende- oder Anmeldeaufrufe in den
  Quellen, Bluetooth und 802.15.4 aus, Konsole nicht auf USB, keine Sendefunktionen gelinkt.
  Das WLAN läuft in `WIFI_MODE_NULL` (weder Station noch Access Point), der Treiber sendet also nichts
  von sich aus.
- **Kodierung:** `main/usb_record.c` ist reines C und wird in der gtest-Suite gegen dieselben
  Testvektoren geprüft wie its-rx und esp-sim.
- **Konsole:** UART0 an der Buchse „UART“ (115200 Baud): Version, Frequenz, Fehler beim Start.
- **Status-LED** (ab Firmware 0.4): RGB-LED in WS2812-Bauform, **grün** sobald der Funk
  empfangsbereit ist, sonst **gelb** – beim Start, wenn die PHY nicht hochkommt oder der Empfang
  abreißt. Das ist derselbe Zustand, den der Status als „Funk bereit“ meldet, nur ohne Smartphone
  ablesbar. Pin und Helligkeit stehen in `CONFIG_PEDALFUNK_LED_GPIO` (Vorgabe 27, laut Siebdruck des
  Moduls XH-C5E) und `CONFIG_PEDALFUNK_LED_BRIGHTNESS` (Vorgabe 6 von 255 – WS2812 sind grell, 24 blendete im Test
  noch; unter etwa 4 verliert Gelb seinen Grünanteil).
  Boards ohne LED: `CONFIG_PEDALFUNK_LED_ENABLED=n`. Angesteuert über RMT aus ESP-IDF, geschrieben
  wird nur bei einem Wechsel; geht die LED nicht, läuft der Empfang unbeirrt weiter.
- **802.11p erneuern:** `CONFIG_PEDALFUNK_PHY_REAPPLY_S` (Vorgabe 30 s, 0 = aus) setzt die
  Einstellung der PHY regelmäßig neu. Das ist Vorsorge gegen einen tauben Funk, wie er im Labortest
  einmal bis zum Neustart auftrat. Jedes Mal fehlen rund 20 ms Empfang.
- **Frequenz:** `CONFIG_PEDALFUNK_FREQUENCY_MHZ`, im Betrieb 5900. Für den Labortest im SRD-Band baut
  `FIRMWARE_FREQUENCY_MHZ=5800 docker compose run --rm build-firmware` eine Testfirmware nach
  `dist/pedalfunk-esp32c5-test-5800/`. Flashen mit `FIRMWARE_DIST=pedalfunk-esp32c5-test-5800`.
  Der Status meldet die Frequenz, its-rx schreibt sie ins Log.

### Am Rechner geprüft (2026-10-20)

- **Funk:** Flashen über die Buchse „USB“ klappt, der ESP meldet „Funk bereit, 5900 MHz“. its-rx mit
  `link.source = serial` sieht ihn sofort.
- **Öffnen setzt nicht zurück:** Linux setzt beim Öffnen DTR und RTS, die Laufzeit des ESP läuft
  über mehrfaches Öffnen weiter.
- **Ohne DTR und RTS sendet er weiter:** Das ist der Fall der App, Android setzt die Leitungen nie.
  Zum Abschalten erst RTS, dann DTR: „DTR aus, RTS an“ würde den Chip zurücksetzen.
- **Rückstau:** Liest niemand, sammelt der ESP die Daten im Sendepuffer des Treibers (8 KB). Beim
  Öffnen kommen sie zuerst. Erst wenn der Puffer voll ist, zählt der Status „USB voll“.
- **Kein Empfang am Schreibtisch:** Dort funkt niemand auf 5,9 GHz. Den Empfang prüft der Labortest
  im SRD-Band ([rf-test.md](rf-test.md), Abschnitt „ESP32“).

## USB-Protokoll, Version 1

Die Betriebsfirmware sendet über Funk nie etwas; vom USB liest sie ab Firmware 0.6 den Wechsel der
Betriebsart (Typ `0x83`), aber keine Sendebefehle – die sind dort nicht einmal übersetzt. Der Strom besteht aus Datensätzen, jeder
einzeln COBS-kodiert und mit `0x00` abgeschlossen.

Die Sendefirmware (ab 0.5, nur für Tests im SRD-Band, siehe [senden.md](senden.md)) liest zusätzlich
die Typen ab `0x80` vom Smartphone. Das hohe Bit im Typ trennt die Richtungen; dieselbe Rahmung gilt für
beide. Die Protokollversion bleibt dabei 1, denn ältere Leser übergehen unbekannte Typen ohnehin.

```
Datensatz (vor COBS):  Typ (1 Byte) | Nutzlast | CRC-32 (4 Byte, LE)
Auf der Leitung:       COBS(Datensatz) | 0x00
```

- **CRC-32:** wie IEEE 802.3 und zlib, über Typ und Nutzlast.
- **Zahlen:** little-endian.
- **Länge:** Ein Datensatz ist höchstens 2415 Byte lang (Typ, Kopf, 2400 Byte Frame, CRC).
  Längere verwirft der Empfänger.
- **Anfang:** Die Firmware sendet nach dem Start zuerst ein einzelnes `0x00`. Das schließt die
  Bootmeldungen des ROM ab, die auf derselben Buchse erscheinen.

### Typ `0x01`: Frame

| Feld | Größe | Inhalt |
|---|---|---|
| ESP-Zeit | u64 | µs seit dem Start des ESP, beim Empfang gestempelt |
| RSSI | i8 | dBm |
| Flags | u8 | Bit 0: Der Frame endet mit der FCS |
| Frame | Rest | roher 802.11-Frame, wie empfangen |

Gesendet werden nur Datenframes an Broadcast, die der Funk fehlerfrei empfangen hat. Meldet das
Flag eine FCS, prüft der Empfänger sie und verwirft den Frame, wenn sie nicht stimmt.

### Typ `0x02`: Status, jede Sekunde

| Feld | Größe | Inhalt |
|---|---|---|
| Protokollversion | u8 | 1 |
| Firmware | 3 × u8 | Major, Minor, Patch |
| Kanal | u16 | MHz, 5900 |
| Flags | u8 | Bit 0: Funk bereit (auf 802.11p umgeschaltet und im Empfang) |
| Empfangen | u32 | Frames seit Start |
| Warteschlange voll | u32 | verworfen, weil die Warteschlange zum USB voll war |
| USB voll | u32 | verworfen, weil USB nicht abgenommen hat |
| ESP-Zeit | u64 | µs seit Start, gleiche Uhr wie bei den Frames |

Ab Firmware 0.2 hängen fünf Diagnosezähler an (Status dann 47 Byte, Protokoll weiter Version 1). Sie
unterscheiden einen tauben Funk von einem stillen Kanal:

| Feld | Größe | Inhalt |
|---|---|---|
| gesehen | u32 | alle Datenframes, die der Funk meldet, vor jeder Prüfung |
| gestört | u32 | davon mit `rx_state ≠ 0` |
| nicht Broadcast | u32 | fehlerfrei, aber an eine einzelne Adresse |
| falsche Länge | u32 | zu kurz oder zu lang |
| 11p erneuert | u32 | wie oft die Firmware die 802.11p-Einstellung erneut gesetzt hat |

Ab Firmware 0.3 folgt dahinter die Verträglichkeitsangabe (Status dann 51 Byte, Protokoll weiter
Version 1):

| Feld | Größe | Inhalt |
|---|---|---|
| Mindest-App-Version | u32 | kleinster `versionCode` der Android-App, der zu dieser Firmware passt (`FIRMWARE_MIN_APP_VERSION_CODE` in `main/version.h`) |

Ab Firmware 0.5 folgt dahinter der Sendeteil (Status dann 83 Byte, Protokoll weiter Version 1):

| Feld | Größe | Inhalt |
|---|---|---|
| kann senden | u8 | 1: Diese Firmware ist zum Senden gebaut. 0: reine Empfangsfirmware |
| sendet | u8 | 1: Senden ist gerade freigegeben (Typ `0x82`) |
| Kanalauslastung | u16 | geschätzt, in Promille; **Untergrenze**, siehe [senden.md](senden.md) |
| gesendet | u32 | Rahmen, die der Treiber angenommen hat – nicht: abgestrahlt, siehe [senden.md](senden.md) |
| Sendefehler | u32 | der Treiber hat die Anforderung abgelehnt |
| abgelehnt: gesperrt | u32 | Senden war nicht freigegeben |
| abgelehnt: zu früh | u32 | `Toff` war noch nicht um |
| abgelehnt: Duty Cycle | u32 | die Obergrenze wäre überschritten worden |
| abgelehnt: zu lang | u32 | `Ton` über der Grenze |

Die vier Ablehnungszähler sind der Beleg, dass die Grenzen im Gerät greifen und nicht bloß in der
App: Was dort gezählt wird, ist nicht über die Luft gegangen. Fehlt der Block, kann die Firmware
nicht senden – das ist kein Fehler, sondern der Normalfall.

Ab Firmware 0.6 folgt dahinter die Betriebsart (Status dann 89 Byte, Protokoll weiter Version 1):

| Feld | Größe | Inhalt |
|---|---|---|
| Betriebsart | u8 | 0: Normalbetrieb auf dem ITS-Kanal. 1: TX-Testmodus im SRD-Band |
| Flags | u8 | Bit 0: kann die Betriebsart wechseln. Bit 1: kann im Testmodus auch senden |
| Frequenz normal | u16 | MHz des Normalbetriebs |
| Frequenz Testmodus | u16 | MHz des TX-Testmodus |

Die Frequenzen gehen mit, damit die App sie anzeigen kann, ohne sie zu kennen – sie stehen in der
Firmware-Konfiguration und dürfen sich dort ändern, ohne die App anzufassen. Die Frequenz im
Statuskopf ist immer die, auf der der Funk gerade steht, nicht die gebaute.

**Bit 0 und Bit 1 sind unabhängig.** Auch die reine Empfangsfirmware wechselt die Betriebsart, sie
hört dann nur im SRD-Band statt zu senden; Bit 1 bleibt dort 0. Umgekehrt heißt Bit 1 nicht, dass
gerade gesendet wird – das steht im Sendeteil.

Ab Firmware 0.6.1 folgen dahinter die Sendefehler (Status dann 93 Byte):

| Feld | Größe | Inhalt |
|---|---|---|
| erster Sendefehler | u16 | `esp_err_t` des ersten abgelehnten Rahmens, untere 16 Bit, 0 = keiner |
| letzter Sendefehler | u16 | dasselbe für den letzten |

Ab Firmware 0.6.2 folgen dahinter die Sendebestätigungen (Status dann 101 Byte):

| Feld | Größe | Inhalt |
|---|---|---|
| Rückruf gesendet | u32 | Rahmen, die der Treiber nach dem Sendeversuch als gesendet meldet |
| Rückruf gescheitert | u32 | Rahmen, die er aufgegeben hat (bei Unicast auch: kein ACK) |

Die Blöcke stehen in fester Reihenfolge: Ohne die Diagnosezähler gibt es keine Verträglichkeitsangabe,
ohne diese keinen Sendeteil, ohne den keine Betriebsart, ohne die keine Sendefehler und ohne die
keine Sendebestätigungen.
Die App vergleicht die gemeldete Version mit der Firmware, die sie selbst mitbringt, und meldet im
Debug-Menü, ob ein Flash nötig ist (`FirmwareState`); eine Firmware vor 0.3 sagt über die App nichts
und gilt dort nur als veraltet.

Ein noch längerer Status (spätere Version) wird angenommen, unbekannte Felder übergeht der Empfänger.
Der Empfänger gilt als empfangsbereit, solange der letzte Status höchstens 3 s alt ist und
„Funk bereit“ meldet.

### Typ `0x11`: Position des Schreibers

Den sendet **nicht der ESP**, sondern das Gerät, das den Strom mitschneidet (die App). Damit trägt ein
Mitschnitt die eigene Fahrt und ist für sich auswertbar und nachfahrbar.

| Feld | Größe | Inhalt |
|---|---|---|
| Zeit | u64 | µs auf der Uhr des Schreibers, gleiche Basis wie die Blockzeiten des Mitschnitts – der **Gültigkeitszeitpunkt** der Position, nicht der des Schreibens |
| Breite | i32 | 1e-7 Grad |
| Länge | i32 | 1e-7 Grad |
| Höhe | i32 | cm; `-2^31` = unbekannt |
| Tempo | u16 | cm/s; `0xFFFF` = unbekannt |
| Kurs | u16 | 0,01 Grad (0…35999); `0xFFFF` = unbekannt |
| Genauigkeit | u16 | cm; `0xFFFF` = unbekannt |
| Uhrzeit | u64 | ms seit 1970 zum Gültigkeitszeitpunkt, `0` = keine |
| Drehrate | i16 | 0,01 Grad/s um die Hochachse, positiv = nach links (wie ETSI); `-32768` = unbekannt |
| Flags | u8 | Bit 0: Der Kurs gilt auch im Stand (Sensorfusion) |
| Beschleunigung | i16 | 0,01 m/s² in Fahrtrichtung, negativ = bremst; `-32768` = unbekannt |

- **Länge 39 Byte (Fassung 3).** Die ersten 34 sind der Pflichtteil. Mitschnitte von vor der Drehrate
  (Fassung 1, 34 Byte) und von vor der Beschleunigung (Fassung 2, 37 Byte) bleiben lesbar, nur ohne die
  fehlenden Felder. Ein längerer Datensatz (spätere Fassung) wird angenommen, unbekannte Felder übergeht
  der Empfänger.
- **Die Drehrate gehört dazu**, weil die eigene Bahn mit ihr vorausberechnet wird (CTRV, siehe
  `CollisionAssessor`) – und weil die Ego-Position vor der Vorausberechnung noch mit ihr bis „jetzt"
  gedreht wird. Ohne sie ist eine Wiedergabe nicht dieselbe Lage wie unterwegs, und ein Fehlalarm, der
  an ihr hängt, lässt sich nicht nachstellen.
- **Die Beschleunigung** ist die, die die App mit dieser Meldung an die Engine gab (Accelerometer, erst
  nach Bestätigung durch GNSS; sonst unbekannt). Sie geht in die Bewertung ein: Anfahren verschärft,
  Bremsen kann eine neue Warnung verhindern. Ändert sie sich deutlich, schickt die App den letzten Fix
  erneut – mit dessen Gültigkeitszeitpunkt im Feld Zeit. Die Beschleunigung selbst gilt deshalb zur
  **Blockzeit**, ebenso die Drehrate, die die App auch beim Senden misst. So liest beides auch
  `its-record-report`; den Kurs übernimmt er wie die Engine auch im Stand, wenn er als verlässlich
  gemeldet ist.
- **Der Kurs läuft im Kreis:** 359,999 Grad wird zu 0, nicht zur „unbekannt"-Marke.
- **Die Uhrzeit** stammt aus der GNSS-gestellten Uhr des Smartphones. Sie ist der einzige Bezug zur echten
  Uhrzeit; ohne sie sind alle Zeiten eines Mitschnitts relativ zu seinem Beginn.
- **Nur die Wiedergabe nimmt sie an.** its-rx und die App werten den Typ aus, wenn sie ausdrücklich dafür
  verdrahtet sind (`EspLink::setCapturePositionListener`, in der App `LinkKind.REPLAY`). Im Fahrbetrieb
  bleibt das aus: Die eigene Position kommt vom Smartphone, nicht aus dem Strom. Was dann ankommt, zählt
  `positionsIgnored`.

### Typ `0x10` und `0x12`–`0x1F`

Reserviert für ein GNSS am ESP und PPS, bislang unbenutzt. Der getrennte Typ hält die beiden Quellen
auseinander: `0x10` wäre eine Messung des ESP, `0x11` die des Geräts am anderen Ende des Kabels.
Unbekannte Typen zählt der Empfänger und übergeht sie.

### Typ `0x81`: Rahmen zum Senden (Smartphone → ESP)

Nur die Sendefirmware liest ihn. Nutzlast ist ein roher 802.11-Rahmen **ohne FCS** und ohne Kopf –
der ESP soll so wenig wie möglich damit zu tun haben, und die Zeit steht schon in den Blockzeiten
des Mitschnitts. Die FCS ergänzt der Funk selbst.

Vor dem Senden prüft die Firmware Freigabe, `Ton`, `Toff` und Duty Cycle
(`firmware/esp32c5/tx/tx_limits.c`). Ein abgelehnter Rahmen wird verworfen und im Status gezählt.

Steht der Typ in einem Mitschnitt, hält die Datei fest, was das Rad gesendet hat. Der Empfangsweg
übergeht ihn und zählt ihn als `transmittedFrames`.

### Typ `0x82`: Sendeerlaubnis (Smartphone → ESP)

Ein Byte: `1` gibt das Senden frei, `0` sperrt es. **Nach dem Start des ESP ist gesperrt.** Ohne
diesen Datensatz geht nichts über die Luft, auch wenn die Firmware es könnte.

### Typ `0x83`: Betriebsart (Smartphone → ESP)

Ein Byte: `0` schaltet in den Normalbetrieb auf dem ITS-Kanal, `1` in den TX-Testmodus im SRD-Band.
**Nach dem Start des ESP läuft der Normalbetrieb.**

Der Wechsel ändert die Frequenz des Funks und, bei einer Sendefirmware, die Sendeerlaubnis gleich
mit – der Modus *ist* der Schalter (siehe [senden.md](senden.md)). Die Reihenfolge ist dabei
festgelegt: Beim Weg in den Normalbetrieb wird zuerst gesperrt und dann umgeschaltet, beim Weg in
den Testmodus zuerst umgeschaltet und dann freigegeben. So liegt der Funk nie mit offener
Sendeerlaubnis auf dem ITS-Kanal.

Scheitert der Wechsel, kehrt der Funk auf die alte Frequenz zurück und der Status meldet weiter die
alte Betriebsart. Wer umschaltet, muss den Status abwarten – er geht nur jede Sekunde raus, gemessen
sind rund zwei Sekunden bis zur Bestätigung.

Die Status-LED zeigt die Betriebsart: gelb, solange der Funk nicht empfangsbereit ist, sonst grün im
Normalbetrieb und magenta im Testmodus. Gelb hat Vorrang, damit ein Fehler in jeder Betriebsart
sichtbar bleibt.

### Robustheit

Bruchstücke, Bootmeldungen und gestörte Datensätze übersteht der Empfänger über Trennzeichen und
CRC. Er zählt sie (`UsbStreamStatistics`) und verwirft sie. Text ohne Trennzeichen, der länger
als ein Datensatz ist, wird bis zum nächsten `0x00` übersprungen.

### Umsetzungen und Testvektoren

| Seite | Datei |
|---|---|
| C++ (its-rx, App) | `src/core/usb_stream.{hpp,cpp}`, `src/engine/esp_link.{hpp,cpp}` |
| Kotlin (Mitschnitt der App) | `android/app/src/main/java/app/pedalfunk/esp32/usb/UsbCapture.kt` |
| Python (esp-sim) | `tools/esp-sim/usb_stream.py` |
| Leser für Mitschnitte | `src/record/usb_capture.{hpp,cpp}` |
| Testvektoren | `src/tests/fixtures/usb-stream-vectors.json` |

Die Testvektoren erzeugt `python3 tools/esp-sim/usb_stream.py --write-vectors`. Geprüft werden
sie von der gtest-Suite (`build-native`), von den Unit-Tests der App (`build-android`) und von
`cd tools/esp-sim && python3 -m unittest test_usb_stream`, für COBS zusätzlich gegen die
bekannten Beispiele aus der Literatur. Die Positionsdatensätze prüfen alle drei Seiten gegen dieselben
Bytes – sie entstehen in der App, werden am Rechner gelesen und müssen deshalb genau zusammenpassen.

## Firmware aus der App

Ziel: Erstflash und Update ohne Rechner, damit ein Board auch bei jemandem laufen kann, der kein
Docker und kein ESP-IDF hat. Die Firmware liegt dafür als Asset im APK – nicht auf dem Kartenserver,
obwohl die Infrastruktur dafür stünde. So kann die App nie älter sein als die Firmware, die sie
unterstützt, und die Soll-Version ist eine Build-Konstante (`BuildConfig.FIRMWARE_VERSION` aus
`main/version.h`).

Einstieg ist allein das Debug-Menü: mitgelieferte Firmware flashen oder eine Datei wählen. Eine
selbst gebaute Firmware ist ausdrücklich erlaubt – wer eine mit aktiviertem Sender flashen will, kann
das auch ohne die App, und die App selbst hat keine Sendefunktion. Geprüft wird nur der Image-Kopf
(Magic `0xE9`, Chip-ID), damit keine versehentlich falsche Datei das Board lahmlegt.

### Stufen

| Stufe | Inhalt | Stand |
|---|---|---|
| 1 | Mindest-App-Version im Status, Weg bis in die App, Lage im Debug-Menü | fertig |
| 2 | Firmware als Asset im APK (`copyFirmwareAssets`) | fertig |
| 3 | Download-Modus und ROM-Protokoll (SLIP, `FLASH_*`, MD5) | fertig |
| 4 | Anzeige und Bedienung des Flashens | fertig |

Am Board erprobt (2026-10-30): Flash aus der App von Firmware 0.2.0 auf 0.3.0, alle drei Bilder,
MD5 geprüft. Danach meldet der Status von selbst die neue Version.

**Der Android-Build braucht die gebaute Firmware.** `copyFirmwareAssets` holt sie aus
`dist/pedalfunk-esp32c5/` nach `assets/firmware/` und bricht ab, wenn sie fehlt oder nicht zum
Quellstand passt – geprüft wird die Version in der App-Beschreibung des Images (`esp_app_desc_t`)
gegen `version.h`. Also erst `build-firmware`, dann `build-android`. Sonst brächte eine App
Firmware mit, die nicht die ihre ist.

### Flashen

Gefunden wird das Flashen auch ohne Vorwissen: Meldet sich ein angesteckter ESP fünf Sekunden lang
nicht (offenes CDC-Interface, kein Status), legt sich im Lagebild ein Wegweiser über die Anzeige,
der in den ESP-Abschnitt des Debug-Menüs springt. Genau so sieht ein Board aus, das noch nie
geflasht wurde. Der Hinweis sitzt in der App (`ui/FirmwareHint.kt`), nicht in `src/public` – die
Anzeige liefert auch der Pi aus, und dort gibt es kein Debug-Menü.

Drei Knöpfe im Debug-Menü, alle mit Rückfrage vor dem Schreiben:

| Knopf | Was er tut |
|---|---|
| Mitgelieferte Firmware flashen | Bootloader, Partitionstabelle und Anwendung aus den Assets |
| Firmware aus Datei … | eine gewählte Datei an die Adresse der Anwendung (`0x10000`) |
| Nur den ROM-Bootloader fragen | die Diagnose von oben, ohne zu schreiben |

Ablauf (`app/.../firmware/EspFlasher.kt`): Kopf jedes Bildes prüfen, USB-Gerät übernehmen,
Download-Modus, je Adresse `FLASH_BEGIN` (löscht), Blöcke zu 1 KiB mit `FLASH_DATA`, `FLASH_END`,
danach `SPI_FLASH_MD5` gegen die selbst gebildete Prüfsumme. Zuletzt Reset in den Normalbetrieb,
Eingang leeren, Gerät zurückgeben – auch nach einem Abbruch.

Vier Eigenheiten des ROM, jede davon hat beim ersten Versuch gekostet:

- **Blockgröße 1 KiB.** Der Stub von esptool könnte 16 KiB, ist aber GPL und bleibt draußen.
- **Zwei oder vier Statusbytes**, je nach Chip. Welche es sind, verrät die Länge der SYNC-Antwort –
  sie besteht aus nichts anderem. Der Wert wird daraus übernommen, statt ihn zu raten.
- **`FLASH_BEGIN` hat ab ESP32-S2 ein fünftes Wort** (Verschlüsselung aus). Fehlt es, weist der ROM
  den Aufruf als ungültige Nachricht ab. Der Flasher probiert erst die neue Form, dann die alte.
- **`FLASH_END` beendet den Flash-Modus.** Danach beantwortet der ROM weder eine Prüfsumme noch ein
  weiteres `FLASH_BEGIN`. Es steht deshalb hinter allen Bildern, nicht hinter jedem; geprüft wird je
  Bild direkt nach seinen Blöcken.

Alles läuft prozessweit (`FirmwareFlash`), nicht in der Debug-Seite: Der ESP meldet sich beim Reset
neu am USB an, Android legt darauf die Hauptanzeige nach vorn, und eine Coroutine der Seite wäre tot.

Angeboten wird ein Flash nur, wenn er etwas behebt. Die Beurteilung steckt in
`app/.../firmware/FirmwareState.kt`: ohne ESP nichts, bei offenem Weg ohne Status „Firmware fehlt
oder ist defekt", sonst der Vergleich gegen die mitgelieferte Version. Eine Firmware, die eine
neuere App verlangt, geht dem Altersvergleich vor.

### Kein esptool-Stub

Der Stub-Loader von esptool steht unter GPL-2.0 und passt nicht zu Apache-2.0. Gebaut wird deshalb
nur das dokumentierte ROM-Protokoll (`--no-stub`): langsamer, aber eigener Code. Rahmen auf der
Leitung sind SLIP über `Richtung | Kommando | Länge | Prüfsumme | Daten`
(`app/.../firmware/EspBootloader.kt`, mit Unit-Tests gegen die Rahmenform).

### Download-Modus: geprüft am Smartphone (2026-10-30)

Der Weg steht. Geprüft mit **Download-Modus prüfen** im Debug-Menü
(`app/.../firmware/DownloadModeProbe.kt`): Der Knopf gibt das USB-Gerät frei
(`WarnerHub.usbHandover`, das CDC-Interface ist exklusiv), setzt die Leitungsfolge, fragt den ROM
per `SYNC` und setzt den Chip danach zurück, damit die Firmware wieder läuft. Jede Zeile steht in
der Anzeige und im Logcat (`DownloadModeProbe`).

| Frage | Befund |
|---|---|
| Setzt Android DTR und RTS? | Ja, über `UsbDeviceConnection.controlTransfer` (CDC `SET_CONTROL_LINE_STATE`, Bit 0 = DTR an GPIO0, Bit 1 = RTS an EN) |
| Reicht das für den Download-Modus? | Ja, mit der vollständigen Zustandsfolge `(0,0) → (1,0) → (1,1) → (0,1) → (0,0)`. Abgekürzt – ohne den Zustand mit beiden Leitungen – setzt der Chip nur zurück und startet die Firmware |
| Re-Enumeration? | Findet **nicht** statt: Der ROM hält dieselbe USB-Anmeldung, das Gerät behält seinen Namen. Nur beim Reset in den Normalbetrieb meldet es sich neu an |
| Freigabe danach? | Gilt weiter, kein neuer Dialog |
| Antwort des ROM? | `SYNC` beim ersten Versuch beantwortet, Status 0 |

Zwei Dinge, die dabei herauskamen und für Stufe 3 gelten:

- **Die Prüfung darf nicht an einer Activity hängen.** Meldet sich das Gerät neu an, startet Android
  über den Intent-Filter die Hauptanzeige – als neue Instanz über der Debug-Seite, deren Coroutine
  damit stirbt. Deshalb läuft sie prozessweit (`DownloadModeCheck`), und die Hauptanzeige beendet
  sich gleich wieder, solange eine Übergabe läuft.
- **Nach dem Reset den Eingang leeren.** Reste der ROM-Antworten liest der wieder anlaufende Link
  sonst als Datensatz und zählt COBS-Fehler.

Das Rückfallnetz über die Boot-Taste wird damit nicht gebraucht.

## its-rx am ESP

```ini
[link]
source = serial
device = /dev/ttyACM0
```

- **Gerät:** Die Buchse „USB“ des Boards ist das USB-Serial/JTAG des C5 (`303a:1001`, unter
  Linux `/dev/ttyACM0`). Die Buchse „UART“ führt zur Konsole der Firmware und ist nicht gemeint.
- **Öffnen:** its-rx öffnet das Gerät roh (ohne Zeilenbearbeitung) und nur lesend. DTR und RTS
  bleiben, wie der Kernel sie setzt. Ob der ESP dabei zurückgesetzt wird, ist am Gerät zu prüfen
  (Risiko im Plan).
- **Abziehen:** Wird das Gerät abgezogen, meldet its-rx „ESP getrennt“ und versucht alle 2 s,
  es wieder zu öffnen. Der Status zeigt den Funk nach 3 s ohne Lebenszeichen als aus.
- **Log:** Jeder geänderte Status des ESP (Firmware, Kanal, Funk bereit) kommt ins Log.

## Mitschnitt des USB-Stroms

Die App schneidet den Strom auf Wunsch mit (Debug-Seite) und spielt Mitschnitte statt des ESP ab.
Das Format ist für App (`usb/UsbCapture.kt`) und esp-sim (`CaptureWriter` in `usb_stream.py`) gleich:

```
"PFUSB001" (8 Byte)
je Block: Zeit (u64 LE, µs seit Beginn des Mitschnitts) | Länge (u32 LE) | Bytes, wie sie vom USB kamen
```

Die Blöcke sind so geschnitten, wie der USB sie lieferte. Grenzen von Datensätzen spielen keine
Rolle, die Wiedergabe hält den ursprünglichen Takt.

**Die eigene Position steht mit drin.** Solange der Mitschnitt läuft, schreibt die App jede
Positionsmeldung zusätzlich als Datensatz `0x11` in einen eigenen Block. Damit trägt die Datei alles,
was zum Auswerten nötig ist, und braucht keine zweite Spur daneben:

```bash
tools/record/report.sh build/records/esp-20261024-180750.pfusb        # Rolle Rad; sonst car oder pedestrian
```

`its-record-report` liest die Datei wie eine Sitzung des Pi und schreibt `report.txt`, `report.gpx`
und `timeline.csv` daneben (siehe [mitschnitt.md](mitschnitt.md)). Die Signalstärke je Sender kommt
dabei aus dem RSSI der Rahmen, nicht aus `stations.txt`.

Für den Blick in die Rahmen selbst macht `tools/record/pfusb2pcap.py` daraus ein pcap mit
Radiotap-Kopf, in dem Wireshark den Pegel je Rahmen zeigt (siehe [mitschnitt.md](mitschnitt.md)).

Zeiten: Die Blöcke tragen die monotone Uhr des Schreibers. Rahmen bezieht der Leser über die ESP-Zeit
auf diese Uhr – der Versatz kommt aus den Statusdatensätzen (Median), damit auch der Rückstau beim
Anstecken richtig einsortiert wird, bei dem gepufferte Rahmen gemeinsam in einem Block ankommen. Auf
echte Uhrzeit kommt die Spur über die Positionsdatensätze, die beides tragen. Ohne Positionen bleibt
der Mitschnitt auswertbar, dann sind alle Zeiten Sekunden ab Mitschnittbeginn.

**Beim Abspielen gilt die Position aus der Datei**, nicht die aktuelle des Smartphones – sonst würde eine
Fahrt aus Wuppertal mit den Koordinaten des Schreibtischs bewertet und es gäbe nie eine Ampel zu sehen.
Die App schickt dann keine eigene Position mehr, damit sich nicht zwei Quellen um dieselbe Spur
streiten. Im Fahrbetrieb ist das umgekehrt: Dort nimmt die Engine Positionen aus dem Strom nicht an.

## Ohne Hardware: esp-sim

`tools/esp-sim/esp_sim.py` stellt den ESP nach. Es schreibt den USB-Strom (Frames und jede
Sekunde einen Status) in eine FIFO, aus der its-rx liest.

```
docker compose --profile sim-esp up      # its-sim -> esp-sim -> FIFO -> its-rx, Anzeige: http://127.0.0.1:8765/
```

- **Quellen:** `--interface lo` liest die GeoNetworking-Rahmen von its-sim. `--broker`/`--topic`
  liest rohe 802.11-Frames per MQTT, etwa vom OpenTrafficMap-Node. Argumente und
  Umgebungsvariablen (`ITS_MQTT_*`) sind dieselben wie bei der MQTT-Brücke.
- **FIFO statt pty:** esp-sim und its-rx laufen in getrennten Containern, ein pty gehört zur
  devpts-Instanz seines Containers. Am echten ESP ist das Gerät ein TTY. Den Rohmodus stellt its-rx
  nur bei einem TTY ein.
- **Getrennte Netze:** its-sim und esp-sim teilen sich einen Netzwerk-Namespace, its-rx hat einen
  eigenen. Die Frames kommen also nur über den USB-Strom an.

Mitschnitt für die App, 60 s aus its-sim:

```
docker compose --profile sim-esp run --rm -T esp-sim \
    python -u esp_sim.py --interface lo --capture - --duration 60 > build/sim.pfusb
docker compose --profile sim-esp down
```

Mit `--broker`/`--topic` (und `ITS_MQTT_*`, wie bei der MQTT-Brücke) entsteht der Mitschnitt aus
echten Frames, etwa vom OpenTrafficMap-Node. Die Datei kommt aufs Smartphone und wird auf der
Debug-Seite unter „Mitschnitt abspielen“ gewählt.

### Die eigene Position gehört dazu

So ein Mitschnitt trägt nur Frames und Status. Die Wiedergabe hat damit **keinen Fix und bewertet
nichts** – im Lagebild steht „Kein GNSS-Fix“. Die App schreibt unterwegs ihre eigene Position als
Datensatz `0x11` dazu (`usb/UsbCapture.kt`); esp-sim kann dasselbe:

| Argument | Wirkung |
|---|---|
| `--position BREITE,LÄNGE[,KURS]` | feste Position, Tempo 0. Der Kurs gilt auch im Stand (Flag gesetzt), sonst würde its-rx ihn unter 0,8 m/s verwerfen |
| `--scenario zeitleiste.json` | die gefahrene Spur aus derselben Zeitleiste, die its-sim mit `--play` abspielt |

Beides gilt nur mit `--capture`: Im Betrieb nimmt its-rx den Typ `0x11` nicht an, sondern zählt ihn
als `positionsIgnored`.

Ein ganzes Szenario als Mitschnitt, mit Frames **und** Fahrt:

```
docker compose run --rm scenario python tools/scenario/compile_scenario.py \
    tools/scenario/examples/kreisverkehr.yml build/scenarios/kreisverkehr.json --map dist/nrw.cbrm
tools/esp-sim/capture.sh build/scenarios/kreisverkehr.json build/kreisverkehr.pfusb
tools/record/report.sh build/kreisverkehr.pfusb      # Gegenprobe: trägt der Mitschnitt die Lage?
```

- **Der erste Frame ist der Zeitanker.** esp-sim kennt den Nullpunkt von its-sim nicht, also richtet es
  die Spur am ersten empfangenen Frame aus und nimmt an, dass dort das früheste Fahrzeug der Zeitleiste
  losfährt (bei Ampeln: Sekunde 0). its-sim sendet alle 100 ms eine CAM, genauer geht es von außen nicht.
  Daraus folgt zweierlei, worum sich `capture.sh` kümmert: its-sim startet **nach** esp-sim (sonst ist das
  Szenario schon gelaufen) und **ohne `--loop`** (sonst trifft esp-sim es mitten im Durchlauf). Stimmt der
  Anker nicht, liegen Spur und Frames um Meter auseinander und es gibt keine oder die falsche Warnung.
- **Fahrzeuge, die erst später losfahren,** lassen den Anfang der Fahrt fehlen: Vor dem ersten Frame steht
  der Nullpunkt nicht fest, also schreibt esp-sim dort keine Position. Mit `from_standstill: true` steht
  das Fahrzeug von Anfang an sichtbar und sendet ab Sekunde 0 – dann ist die ganze Fahrt dabei.
- **`capture.sh` baut die Container selbst**, statt `docker compose run esp-sim` zu nehmen: Dessen
  `depends_on` startet its-sim-esp mit dem **eingebauten** Szenario, der Mitschnitt enthielte dann die
  Frames aus Berlin statt die der Zeitleiste.
- **Der GeoNetworking-Kopf trägt die Position der sendenden Station**, die Positionen im Bericht stimmen
  also je Sender. Bis Oktober 2026 stand dort die Position des Rads (im eingebauten Szenario der
  Ursprung): Ein Router bedient alle Stationen des Szenarios, und seine Position wurde einmal je Takt
  gesetzt statt je Nachricht. Die Bewertung war davon nie betroffen, weil sie die Position aus der CAM
  nimmt – im Bericht stand aber „Abstand zu dir 0–1 m“.

`tools/scenario/examples/kreisverkehr.yml` ist als Beispiel dabei: ein Kreisverkehr in Münster, aus
`dist/nrw.cbrm` herausgesucht. Dort greift die Wegvorhersage aus der Karte, das Auto blinkt vor der
Ausfahrt – also die Lage, in der das Lagebild im Declutter-Mode die gepunktete Linie zeichnet
([android.md](android.md)). Der Mitschnitt selbst gehört nicht ins Git; er entsteht in zwei Minuten neu.
