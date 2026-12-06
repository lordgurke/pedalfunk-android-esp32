# Senden eigener CAM

Pedalfunk kann im Testaufbau eigene CAMs senden, damit sich beantworten lässt, ob die Informationen eines Rades
für andere Verkehrsteilnehmer brauchbar wären. Diese Datei ist die Betriebsdoku dazu: was gilt, wie man es
bedient, was gemessen wurde. Die Begründung der Entscheidungen steht in [plan-senden.md](plan-senden.md).

**Stand: 2026-12-06.** Der Weg steht bis zum Funk: Aus der Position des Smartphones entstehen CAMs,
daraus 802.11-Rahmen, die über USB an den ESP gehen, und die Firmware nimmt sie an. Am 2026-11-09
nachmittags gingen sie mit 11p und 10 MHz auf 5825 MHz über die Luft (HackRF und Pi, 194 von 195).
**Seit dem Abend desselben Tages strahlt der 11p-Pfad nichts mehr ab** – auch nicht mit exakt dem
Binary von damals. Als gewöhnliches 20-MHz-WLAN auf Kanal 165 sendet der ESP dagegen einwandfrei.
Die Eingrenzung steht im letzten Abschnitt; die Ursache ist offen.

## Die Regeln

| Regel | Wert |
|---|---|
| Frequenz | **5825 MHz**, 10 MHz breit, also der Kanal 5820–5830 MHz |
| Niemals | das ITS-Band ab 5855 MHz und das Mautband 5795–5815 MHz |
| Leistung | kleinste einstellbare des ESP, Ziel rund 4 dBm EIRP |
| Grenzwert | 25 mW EIRP (14 dBm) nach EN 300 440 im SRD-Band 5725–5875 MHz |
| Reserve | mindestens 10 dB zum Grenzwert, belegt durch Messung |
| Senderate | höchstens 10 Hz, `Toff` mindestens 100 ms |
| `Ton` | höchstens 4 ms, erzwungen über die Framelänge |
| Duty Cycle | höchstens 3 % je Sekunde |
| Nachricht | nur CAM mit `stationType = cyclist (2)`, BTP-Port 2001 |
| Betriebsfirmware | sendet nie; `check_no_tx.sh` prüft das bei jedem Bau |
| Sendefirmware | getrennt gebaut, auf 5900 MHz **nicht baubar** |
| Senden in der App | Einstellung, Vorgabe aus |

**Das Sendeverbot der Betriebsfirmware bleibt bestehen.** Der Sendecode liegt außerhalb von
`firmware/esp32c5/main/`, deshalb prüft `check_no_tx.sh` die Betriebsfirmware unverändert weiter: Quellen,
`sdkconfig` und gelinkte Symbole. Eine Firmware, die senden kann, ist immer eine ausdrücklich dafür gebaute
Testfirmware mit eigenem Dist-Verzeichnis.

## Warum 5825 MHz

Das SRD-Band 5725–5875 MHz darf jedermann mit 25 mW EIRP nutzen. Darin sind zwei Bereiche zu meiden:

- **5795–5815 MHz** – Mauterfassung (CEN DSRC und HDR DSRC). ETSI EN 302 571, Abschnitt 4.2.9 verlangt von
  ITS-Geräten ausdrücklich Schutzmaßnahmen für dieses Band.
- **ab 5855 MHz** – das ITS-Band, auf dem die echten Stationen senden und auf dem Pedalfunk empfängt.

5825 MHz mit 10 MHz Bandbreite liegt mit dem Kanal 5820–5830 MHz dazwischen: 5 MHz Abstand nach unten zum
Mautband, 25 MHz nach oben zum ITS-Band. Kein Überlapp in beide Richtungen.

**Zu den bestehenden Empfangs-Testfirmwares:** Die Labortests in [rf-test.md](rf-test.md) laufen auf 5800 und
5805 MHz. Mit 10 MHz Bandbreite liegt das im Mautband. Beim Labortest mit Nanowatt über 20 cm ist das belanglos,
für Sendetests ist es nicht zulässig. Deshalb gilt für alles, was sendet, 5825 MHz.

Mehr Abstand wäre möglich: Der ESP kann per `phy_change_channel` jede MHz-Frequenz, also auch 5835–5845 MHz mit
20–30 MHz Abstand zur Maut. Die AR9280 kann das nicht, sie kennt im SRD-Band nur 5745, 5765, 5785, 5805 und
5825 MHz. Solange Gegenproben mit dem Pi möglich bleiben sollen, bleibt es bei 5825 MHz.

## Leistung

Gerechnet mit der kleinsten einstellbaren Leistung des ESP (rund 2 dBm) und etwa 2 dBi Platinenantenne ergibt
sich rund 4 dBm EIRP, also 10 dB unter dem Grenzwert. Das reicht für die Tests mit Abstand: Die
Freiraumdämpfung über 100 m beträgt bei 5825 MHz 88 dB, der Empfang liegt damit bei −82 dBm, und der ESP
empfängt laut [rf-test.md](rf-test.md) bei −91 dBm noch alle Rahmen.

**Ungeklärt bis zur Messung:** Ob `esp_wifi_set_max_tx_power()` im 11p-Modus überhaupt greift, ist nicht belegt.
Der 11p-Modus läuft über die undokumentierten Aufrufe `phy_11p_set` und `phy_change_channel`. Vor dem ersten
Senden über die Luft ist das zu messen.

## Decentralized Congestion Control

DCC nach ETSI EN 302 571, Abschnitt 4.2.10 ist im ITS-Band verpflichtend. Hier gilt dreierlei, sauber getrennt:

| Anforderung | Stand |
|---|---|
| im SRD-Band gefordert? | **nein** – dort gilt EN 300 440 ohne Duty-Cycle-Limit |
| `Ton` ≤ 4 ms, Duty Cycle ≤ 3 %, `Toff` ≥ 25 ms | **eingehalten**, durch Festgrenzen in der Firmware erzwungen |
| CBR-abhängige Verschärfung ab CBR 0,62 | **nicht normkonform umsetzbar** |

Die Rechenlogik ist vorhanden: Vanetza bringt `vanetza/dcc/` vollständig mit und liegt über das NDK in der App.
Die **Messung** der Kanalauslastung ist das Problem. Die Norm definiert CBR als Zeitanteil, in dem der
Empfangspegel −85 dBm überschreitet, gemessen über Fenster von 100 ms, mit höchstens 3 % Abweichung für
Ersatzverfahren. Der ESP32-C5 liefert über den Promiscuous-Rückruf nur erfolgreich demodulierte Frames. Eine
Schätzung aus deren Luftzeiten **unterschätzt die CBR systematisch**, weil Kollisionen fehlen und vor allem jede
Energie fehlt, die unter der Demodulationsschwelle, aber über −85 dBm liegt.

Die Firmware liefert deshalb eine **geschätzte** CBR im Status. Sie ist eine Diagnosegröße und taugt
ausdrücklich nicht als Konformitätsnachweis.

Bei CAM mit höchstens 10 Hz sind die absoluten Grenzen von selbst erfüllt. Gemessen an einem erzeugten
Rahmen (`its-cam-pcap`, siehe unten) sind es **204 Byte ohne FCS, 208 mit**:

| Datenrate | Symbole | `Ton` | Duty Cycle bei 10 Hz |
|---|---|---|---|
| 6 Mbit/s (QPSK ½, ITS-G5-Normalfall) | 36 | **0,33 ms** | **0,33 %** |
| 3 Mbit/s (BPSK ½) | 71 | 0,61 ms | 0,61 % |

Gegen erlaubte 4 ms und 3 % ist das eine Größenordnung Luft, und `Toff` = 100 ms liegt weit über den
geforderten 25 ms. Gerechnet für einen 10-MHz-Kanal: 32 µs Präambel, 8 µs SIGNAL, danach Symbole von je 8 µs.

## Was dem ITS-Kanal noch fehlt

Für Sendeversuche auf dem originalen ITS-Kanal reicht dieser Aufbau nicht. Offen sind:

| Punkt | Stand |
|---|---|
| normkonforme CBR-Messung | nicht möglich mit den dokumentierten APIs des C5 |
| Signatur mit gültigem Zertifikat | keine. Ohne ECTL-Zertifikat verwirft jedes Serienfahrzeug unsere CAMs |
| Protected-Zone-Erkennung nach 4.2.9.3 | keine. Gefordert wären Zonendatenbank oder Kurzstrecken-HF-Detektor |
| Leistung und Spektrumsmaske nach EN 302 571 | ungemessen. Die EMV-Vorarbeit der FH Villach deckt 30 MHz bis 1 GHz ab |

## Datenschutz

Gesendet werden Position, Geschwindigkeit und Kurs des eigenen Rades – unsigniert und im Klartext, für jeden
mitlesbar, der auf der Frequenz hört. Deshalb:

- Die `stationID` ist ein **zufälliges Pseudonym je Sitzung**, nicht gerätegebunden. Eine stabile ID wäre ein
  Tracker für den eigenen Fahrer.
- Senden ist in der App **standardmäßig aus** und muss ausdrücklich eingeschaltet werden.
- Der Sendezustand wird im Lagebild deutlich angezeigt.

## Bedienung

### Eigene CAMs als Datei erzeugen

`its-cam-pcap` erzeugt die CAMs, die ein Rad von sich senden würde, und schreibt sie als 802.11-Rahmen in ein
pcap (Linktyp 105, ohne FCS). Es funkt nichts, es entsteht nur eine Datei.

```bash
docker compose run --rm build-native                      # baut das Werkzeug mit

# gerade Fahrt, 10 s mit 5 m/s nach Osten
build/native/its-cam-pcap -o build/rf-test/cyclist.pcap --seconds 10

# eine aufgezeichnete Fahrt als Quelle, mit den Positionen des Szenario-Werkzeugs
build/native/its-cam-pcap -o build/rf-test/cyclist.pcap --play build/scenarios/kreisverkehr-ausfahrt.json
```

Wichtige Schalter: `--type` (Vorgabe `cyclist`, auch `pedestrian` und die übrigen Stationstypen),
`--accuracy` (Genauigkeit der Position in Metern, 68 %, Vorgabe 4), `--station-id` (Pseudonym, Vorgabe
zufällig), `--speed`, `--heading`, `--interval`. `--help` zeigt alles.

Die Ausgabe nennt, wie viele CAMs aus wie vielen Positionen entstanden sind. Bei 5 m/s sind es rund 12 in 10 s –
der Auslöser ist die Positionsänderung von 4 m, nicht ein festes Raster.

### Trockentest an einer echten Fahrt

`--ride` nimmt eine Fahrt-Aufzeichnung der App als Quelle und wertet aus, was das Rad gesendet
*hätte*. Es geht dabei kein Rahmen über die Luft. Die Aufzeichnung trägt mehr als die Live-Meldung:
auch die Güte von Tempo und Kurs (`speedAccuracy`, `bearingAccuracy`), die in der CAM als
Vertrauensfelder landen.

```bash
build/native/its-cam-pcap --ride build/rides/<fahrt>.csv.gz -o ""      # nur auswerten
build/native/its-cam-pcap --ride build/rides/<fahrt>.csv.gz -o build/rf-test/fahrt.pcap
```

Der Bericht nennt Rate, Auslöser, Unterdrückungen, Abstände, Luftzeit und den Duty Cycle. So sieht
man, ob die Regeln bei Radgeschwindigkeit sinnvoll greifen.

#### Befunde vom 2026-11-03 (Fahrt vom 2026-10-07, 19 min, 5,3 km, OnePlus CPH2747)

| Größe | 1 Hz (wie aufgezeichnet) | 5 Hz (dieselbe Fahrt interpoliert) |
|---|---|---|
| CAMs | 1150 | 1796 |
| Rate im Mittel | 1,00 Hz | 1,57 Hz |
| Auslöser Strecke / Kurs / Tempo / Zeitablauf | 702 / 142 / 37 / 267 | 915 / 464 / 133 / 283 |
| Abstände (kurz / mittel / längste) | 0,98 / 1,00 / 1,50 s | 0,2 / 0,6 / 1,0 s |
| Duty Cycle, Spitze je Sekunde | 0,066 % | 0,164 % |

**Die Senderate hängt an der Positionsrate, nicht an den Regeln.** Die App fordert die Standorte mit
1 Hz an (`PhoneLocation.kt`), und mehr als einen CAM je Standort kann es nicht geben. Bei 5 Hz
Eingabe steigt die Rate nur auf 1,6 Hz – bei Radgeschwindigkeit löst die Strecke von 4 m einfach
nicht häufiger aus. Die Erzeugungsregeln der Norm sind für Autos gemacht: Bei 50 km/h sind 4 m nach
0,29 s erreicht, bei 18 km/h erst nach 0,8 s.

Was das für die Gegenseite bedeutet: Mit 1 Hz sieht sie das Rad mit bis zu 1 s Verzug, also bei
5 m/s mit zusätzlich bis zu 5 m Positionsfehler – mehr als die GNSS-Unsicherheit selbst (3,8 m,
in der CAM als 6,2 m gemeldet). Eine höhere Positionsrate würde den Sendepfad also messbar
verbessern.

**Die Obergrenze von 1 s ist mit 1-Hz-Eingabe nicht sicher zu halten.** Zwei Ursachen, eine davon
behoben:

- Das Smartphone liefert die Standorte mit **985 bis 1018 ms** Abstand, nicht im exakten Sekundentakt.
  Lag `T_GenCam_Max` bei genau 1000 ms, griff der Zeitablauf bei einem Abstand von 985 ms nicht,
  der nächste Standort kam erst 985 ms später, und die Lücke wurde **2,0 s** lang. Behoben: Die
  Obergrenze liegt jetzt bei 900 ms, damit sie unter der Taktzeit des Smartphones bleibt. Häufiger zu
  senden ist erlaubt, die Obergrenze zu reißen nicht. Danach wird zu jedem Standort gesendet
  (0 unterdrückt).
- Es bleibt eine Lücke von **1,50 s**, und die steckt in der Aufzeichnung selbst: Das GNSS hat an
  dieser Stelle 1503 ms keinen Standort geliefert. Dagegen hilft keine Regel – ohne Standort keine
  CAM. Zu beheben wäre das nur mit einer höheren Positionsrate oder einer Koppelrechnung zwischen
  den Standorten; Geschwindigkeit und Drehrate liegen dafür vor. **Offen.**

Die Luftzeit ist in jedem Fall unkritisch: 357 ms über 19 Minuten, Spitze 0,066 % je Sekunde gegen
erlaubte 3 %. Das ist Faktor 45 Reserve.

### Über die Luft senden (HackRF, noch ohne Firmware)

```bash
tools/rf-test/srd-send.sh replay build/rf-test/cyclist.pcap 5825 <tx-vga>
```

Empfangen wird mit einem zweiten Pedalfunk-Gerät auf derselben Frequenz:

```bash
FIRMWARE_FREQUENCY_MHZ=5825 docker compose run --rm build-firmware
FIRMWARE_DIST=pedalfunk-esp32c5-test-5825 docker compose run --rm flash-firmware
```

Damit lässt sich der Inhalt prüfen, ohne die Firmware zum Senden zu bringen: Taucht das Rad im Lagebild des
zweiten Geräts als Radfahrer auf, trägt der ganze Weg.

### Sendefirmware bauen und flashen

```bash
FIRMWARE_TX=1 FIRMWARE_FREQUENCY_MHZ=5825 docker compose run --rm build-firmware
FIRMWARE_DIST=pedalfunk-esp32c5-tx-5825 docker compose run --rm flash-firmware

docker compose run --rm build-firmware          # danach wieder die Betriebsfirmware (5900 MHz)
```

**Die Sperre gegen die Betriebsfrequenz wirkt zweifach.** `FIRMWARE_TX=1` ohne eine Frequenz
zwischen 5820 und 5850 MHz bricht den Bau mit einer lesbaren Meldung ab. Und selbst wer
`CONFIG_PEDALFUNK_TX_ENABLED=y` von Hand mit 5900 MHz in die Konfiguration schreibt, bekommt keine
Sendefirmware: Die Kconfig-Abhängigkeit verwirft die Option, der Sendeteil wird nicht gebaut.

Nachgewiesen am 2026-11-04 über die gelinkten Symbole der beiden ausgelieferten Firmwares:

| Variante | `esp_wifi_80211_tx`, `radio_tx_submit`, `tx_limits_check` |
|---|---|
| `dist/pedalfunk-esp32c5` (Betrieb, 5900 MHz) | **0 von 3 gelinkt** |
| `dist/pedalfunk-esp32c5-tx-5825` | 3 von 3 gelinkt |

Beim Bau prüft `check_tx_limits.sh` statt `check_no_tx.sh`: Frequenz im SRD-Band, Sendeleistung
zwischen 8 und 32 Viertel-dBm, `Toff` mindestens 25 ms, Duty Cycle höchstens 30 Promille,
`esp_wifi_80211_tx` allein in `tx/radio_tx.c` und mit der Grenzprüfung davor, und kein Verbinden,
Suchen, ESP-NOW, Bluetooth oder 802.15.4.

### Senden in der App einschalten

Der Schalter steht auf der **Debug-Seite** („Eigene CAM senden"), nicht in den normalen
Einstellungen – wie das Flashen ist es eine Testfunktion. Vorgabe aus, und Einschalten fragt nach.

Bedienbar ist er nur, wenn ein ESP hängt, der senden kann; sonst nennt die Zeile darunter den
Grund. Woher die App das weiß: Der Status trägt `espTransmitCapable` (Schlüssel 11), gefüllt aus
dem Sendeteil des ESP-Status.

**Vier Sperren hintereinander, alle auf „nein" nach dem Start:**

| Stufe | Ohne sie |
|---|---|
| Firmware zum Senden gebaut | `esp_wifi_80211_tx` ist nicht einmal gelinkt |
| Engine zum Senden eingerichtet (`transmitAvailable`) | kein Sender, kein Feature-Bit im Status, die App bietet nichts an |
| Einstellung in der App | die Engine erzeugt keinen Rahmen |
| Sendeerlaubnis am ESP (Typ `0x82`) | die Firmware verwirft jeden Rahmen und zählt ihn |

Bei der Wiedergabe eines Mitschnitts bleibt das Senden aus: Dort gibt es keinen ESP, und die
Positionen sind fremde.

### Wie die Rahmen entstehen

```
Standort vom Smartphone ──> CamSender ──> cam_encoder ──> BTP/GeoNetworking/Secured ──> 802.11
                       (Regeln)                      (ItsTransmitter, mit DCC)       │
                                                                                     v
                            App  <── espWrite (CBOR) ── fertiger USB-Datensatz ──────┘
                             │
                             v
                         Bulk-OUT ──> ESP ──> Grenzprüfung ──> Funk
```

Die Engine liefert **fertige Datensätze des USB-Protokolls**, die App schreibt sie unverändert auf
den Bulk-OUT-Endpoint. Damit bleibt alles Protokollwissen in C++, wie in der Gegenrichtung auch.
Der Haken sitzt an `submitEgo`, damit der Sendeweg dieselbe Positionsquelle benutzt wie die
Bewertung und nicht eine zweite daneben.

Die Kanalauslastung aus dem ESP-Status speist die Ratensteuerung von DCC.

### Was die Debug-Seite zeigt

Die Diagnose nennt für den Sendeweg:

- **ESP-Senden:** eingebaut/Freigabe/geschätzte Kanalauslastung, gesendete Rahmen, Sendefehler und
  die vier Ablehnungsgründe
- **Eigene CAM:** erzeugte Nachrichten und die Auslöser (Strecke, Kurs, Tempo, Zeitablauf), dazu
  die Unterdrückungen nach Grund
- **Sendeweg:** Rahmen hinaus, vom Router abgelehnt, von DCC verworfen, DCC-Zustand und -Abstand

### Was die Firmware selbst erzwingt

Unabhängig davon, was das Smartphone schickt, prüft `tx/tx_limits.c` jeden Rahmen:

| Grenze | Vorgabe | Norm |
|---|---|---|
| `Ton` | aus der Rahmenlänge gerechnet | höchstens 4 ms |
| `Toff` | 100 ms | mindestens 25 ms |
| Duty Cycle | 30 Promille über ein Schiebefenster von 1 s | höchstens 3 % |
| Sendeleistung | 8 Viertel-dBm (2 dBm) | 25 mW EIRP im SRD-Band |

Jede Ablehnung wird nach Grund gezählt und im Status gemeldet. Diese Prüfung liegt bewusst im
Gerät und nicht in der App – eine fehlerhafte App soll die Grenzen nicht aushebeln können. Sie ist
reines C ohne ESP-IDF und wird von der gtest-Suite mitgeprüft (`src/tests/tx_limits_test.cpp`).

## Messungen vor dem ersten Senden

**Ohne die Gates A und B wird nicht über die Luft gesendet.**

### Messung A – Spektrumform, relativ (dBc)

`tools/rf-test/tx_measure.py` nimmt mit dem HackRF auf und wertet aus. Der HackRF ist kein
kalibrierter Messempfänger, aber die beiden entscheidenden Fragen sind relativ und brauchen deshalb
keine Kalibrierung.

```bash
# Je Einstellung der Sendeleistung eine Aufnahme, 2 s reichen
tools/rf-test/tx_measure.py capture 5825 2 --sample-rate 20 --output build/rf-test/tx-qdbm08.iq

# Eine vorhandene Aufnahme erneut auswerten
tools/rf-test/tx_measure.py analyse build/rf-test/tx-qdbm08.iq --centre 5825 --sample-rate 20 --json
```

**Mitte auf die Sendefrequenz, 20 MS/s.** Das Bild reicht dann von 5815 bis 5835 MHz – und damit
liegt die **Oberkante des Mautbands (5815 MHz) genau am unteren Rand.** Mehr braucht es nicht: Ein
OFDM-Spektrum fällt nach außen weiter ab, die Kante ist also die ungünstigste Stelle. Ist dort schon
nichts mehr, ist im Band dahinter erst recht nichts.

Der HackRF One kann ohnehin nicht mehr als 20 MS/s, und schon dort verliert er Samples
([rf-test.md](rf-test.md)). Das Werkzeug weist größere Werte ab.

Der Bericht nennt:

- **Gesamtpegel in dBFS** – für die Monotonie über den Stellbereich von `PEDALFUNK_TX_POWER_QDBM`.
  Fällt die Kurve nicht, wird die Leistung im 11p-Modus nicht geregelt, und das Gate bleibt zu.
- **Belegte Bandbreite** bei −26 dB unter der Spitze, der ersten Stufe der OFDM-Maske –
  unterscheidet 10 von 20 MHz.
- **Flankenprofil**: der stärkste Pegel jenseits von ±5, ±6, ±7,5 und ±10 MHz, in dBc. Das ist die
  Aussage, die eine Spektrumsmaske macht, und sie zeigt, wie steil es abfällt.
- **Oberkante Mautband (5815 MHz) in dBc** und, wenn im Bild, **Unterkante ITS-Band (5855 MHz)**.

**Was eine Flanke nicht zeigt:** Mischprodukte weiter draußen folgen keiner Maske. Dafür einmal
gezielt auf das fremde Band schauen – bei gleicher Verstärkung, dann sind die dBFS beider Aufnahmen
vergleichbar und `tx_measure.compare` bildet ihre Differenz. Das ist eine Einmal-Prüfung, keine
Messreihe.

Die Auswertung ist gegen synthetische Signale geprüft (`test_tx_measure.py`, 22 Tests): Tonlage auf
der Binmitte, Pegelbezug über Aufnahmen hinweg, Entfernen des Gleichanteils, belegte Bandbreite,
Flankenprofil, Bandkanten und die Monotonie über die Amplitude.

#### Den ESP vom Rechner aus senden lassen

Im Fahrbetrieb gibt das Smartphone die Erlaubnis und schickt die Rahmen. Am Messplatz übernimmt
`tools/rf-test/esp_tx.py` diese Rolle:

```bash
# Rahmen vorbereiten (echte eigene CAMs)
build/native/its-cam-pcap -o build/rf-test/cyclist.pcap --seconds 30

# Erlaubnis geben, 10 Rahmen/s für 20 s schicken, Status zeigen, am Ende sperren
tools/rf-test/esp_tx.py send build/rf-test/cyclist.pcap --seconds 20 --rate 10

tools/rf-test/esp_tx.py status     # nur nachsehen
tools/rf-test/esp_tx.py disable    # nach einem Abbruch aufräumen
```

Das Werkzeug **nimmt die Erlaubnis am Ende immer zurück**, auch bei Abbruch oder Fehler, und
bricht vorher ab, wenn die Firmware nicht senden kann – sonst liefe alles ins Leere. Am Ende gibt
es den Sendeteil des Status aus, also auch die Ablehnungszähler der Grenzprüfung.

#### Burst-Erkennung: warum sie nötig ist

Eine CAM bei 10 Hz dauert 0,33 ms von 100 ms. Über die ganze Aufnahme gemittelt wäre das Signal um
den Kehrwert dieses Anteils verdünnt – bei einem Tastverhältnis von 4 % sind das knapp 14 dB, und
die Flanken erschienen um etwa 5 dB flacher, als sie sind. `tx_measure.py` mittelt deshalb nur über
die Blöcke mit Signal, wie der Gated Sweep eines Spektrumanalysators. Der Bericht nennt, wie viele
Blöcke das waren.

**Ohne Träger gibt es keine Zahlen.** Liegt die Spitze weniger als 20 dB über dem Mittelwert, ist es
Rauschen, und das Werkzeug sagt das statt Bandbreite und Flanken auszugeben. Gemessen am Aufbau vom
2026-11-08 liegt der Rauschboden bei 14,9 dB – also sicher darunter.

#### Was der HackRF dabei nicht kann

| | |
|---|---|
| Absolute Leistung | kein kalibrierter Pegel – alle Werte sind relativ. Dafür ist Messung B da |
| Tiefe der Maske | 8-Bit-Wandler; mit der FFT über 1024 Bins sind etwa 50 bis 60 dBc erreichbar, darunter liegt der eigene Rauschboden |
| Breite Nebenaussendungen | EN 302 571 verlangt sie von 1 GHz bis 18 GHz; der HackRF endet bei 6 GHz und sieht je Aufnahme 20 MHz |
| Konformitätsnachweis | bleibt Laborarbeit (EMV-Labor), auch mit perfekten Zahlen |

Für das Gate reicht es: Beide Fragen, die vor dem ersten Senden offen sind, sind relativ.

### Messung B – absolute EIRP über das Linkbudget

Für die Frage „noch SRD oder schon darüber" braucht es einen absoluten Wert. Der ist ohne
Referenzquelle erreichbar, weil die Empfängerempfindlichkeit des ESP gemessen vorliegt: 50 % der
Rahmen bei rund −91 dBm ([rf-test.md](rf-test.md), 2026-10-23).

ESP A sendet, ESP B empfängt, der Abstand wird vergrößert, bis die Rahmenrate auf 50 % fällt:

```
EIRP_A = -91 dBm + FSPL(d, 5825 MHz) - Antennengewinn_B
FSPL   = 32,4 + 20*log10(d/m) + 20*log10(f/MHz) - 60
```

Bei den erwarteten rund 4 dBm EIRP liegt die Schwelle nach Rechnung bei grob 150 m. Findet sie sich
dort, passt das Budget; findet sie sich erst bei 1,5 km, sind es 20 dB mehr als gedacht. Die
Unsicherheit steckt in der RSSI-Skala und im Antennengewinn, daher ± 5 dB – bei 10 dB geplanter
Reserve trägt das.

### Messung C – Stille-Prüfung

Der Station-Modus könnte von sich aus Probe Requests senden. Mit `tx_measure.py` über mehrere
Minuten und einem zweiten ESP belegen, dass außer unseren CAMs nichts rausgeht – auch nicht beim
Start und nicht nach `radio_reapply()`. Bei einem Verstoß den Weg über `WIFI_MODE_NULL` mit
`esp_wifi_start()` prüfen.

### Messreihe über den Stellbereich

Die Sendeleistung steht in der Firmware (`PEDALFUNK_TX_POWER_QDBM`) und ist bewusst **nicht** zur
Laufzeit änderbar: Sonst könnte sie von außen hochgedreht werden. Für die Monotonie heißt das, je
Stufe einmal zu bauen und zu flashen:

```bash
for qdbm in 8 16 24 32; do
    FIRMWARE_TX=1 FIRMWARE_FREQUENCY_MHZ=5825 FIRMWARE_TX_POWER_QDBM=$qdbm \
        docker compose run --rm build-firmware
    FIRMWARE_DIST=pedalfunk-esp32c5-tx-5825 docker compose run --rm flash-firmware
    # senden und gleichzeitig aufnehmen, dann auswerten
done
```

8 Viertel-dBm sind 2 dBm, 32 sind 8 dBm. Der Gesamtpegel muss über die vier Stufen monoton fallen
und in der Größenordnung von 6 dB je Verdopplung liegen.

### Befund 2026-11-08: Der ESP sendet keine HF

> **Dieser Befund ist widerlegt (2026-11-09).** Der ESP sendet sowohl einen Träger als auch
> Rahmen auf 5825 MHz; siehe die beiden Befunde vom 2026-11-09 am Ende des Dokuments. Die
> Fehlerquellen lagen im Messaufbau: ein Messfenster von 2 s bei effektiv 6 Rahmen je Sekunde,
> eine für so seltene Bursts zu stumpfe Auswertung, und eine fehlende Positivkontrolle. Der
> Abschnitt bleibt als Messprotokoll stehen – er ist die Begründung dafür, warum alles Folgende
> eine Positivkontrolle im selben Aufbau verlangt.

**Messung A ist nicht durchführbar, weil nichts abgestrahlt wird.** Die Firmware meldet gesendete
Rahmen, aber im ganzen Band ist kein Signal. Aufbau: HackRF One und ESP32-C5 unter 5 cm Abstand,
Sendefirmware 0.5.0 auf 5825 MHz mit 8 Viertel-dBm (2 dBm).

| Schritt | Ergebnis |
|---|---|
| Rauschboden auf 5825 MHz, nichts sendet | −33,45 dBFS gesamt, Spitze 14,9 dB über dem Mittelwert |
| ESP sendet 186 Rahmen (eigener Zähler), Aufnahme auf 5825 MHz | −33,47 dBFS – **nicht vom Rauschboden zu unterscheiden** |
| Dieselbe Aufnahme im Zeitbereich, Fenster von 50 µs | Blockleistung flach, Spitze 0,6 dB über dem Median; **keine Bursts** |
| `hackrf_sweep` über 5600–5950 MHz, während gesendet wird | um 5700, 5825 und 5900 MHz nur 1,5 bis 3,3 dB über dem Bandmedian. Stärkstes im Band sind fremde Signale bei 5940–5958 MHz (−24 dB) |
| **Gegentest:** HackRF sendet Testrahmen auf 5825 MHz, ESP empfängt | **2763 Rahmen, alle fehlerfrei, RSSI −82 dBm** |

Der Gegentest schließt den Aufbau als Ursache aus: Beide Antennen arbeiten, beide Seiten stehen auf
5825 MHz, der Weg ist in Richtung HackRF → ESP offen. `esp_wifi_80211_tx()` gibt `ESP_OK` zurück,
ohne dass HF entsteht.

Das ist genau das Risiko, das in [plan-senden.md](plan-senden.md) als höchstes stand: Senden im
undokumentierten 11p-Modus war unerprobt. Der Modus ist durch OpenTrafficMap nur für den **Empfang**
belegt.

#### Ursache: Über den Rahmenweg sendet der C5 nicht im Band 5745–5825 MHz

> **Nachtrag vom 2026-11-09, zweimal überholt:** Die ursprüngliche Überschrift lautete „Der C5
> sendet nicht im Band 5745–5825 MHz". Zuerst widerlegte der Trägertest die Aussage für die
> Hardware, dann die Rahmenmessung auch für `esp_wifi_80211_tx()` selbst: 30 Bursts in 5 s mit
> 24,9 dB über dem Median, in Abständen von genau 100 und 200 ms. Von dieser Matrix bleibt die
> Aussage, dass die jeweilige Konfiguration **im damaligen Messfenster** kein Signal zeigte – nicht
> mehr.

Vollständige Matrix, alles mit derselben Firmware bis auf den genannten Unterschied. Der Messaufbau
ist dabei **validiert**: Auf Kanal 36 erkennt der HackRF die Beacons des Access Points eindeutig –
23,6 dB über dem Median, 5 Bursts im Abstand von exakt 102,3 ms, also das Beacon-Intervall.

| Kanal | Frequenz | 11p | Bandbreite | sendet? | Nachweis |
|---|---|---|---|---|---|
| 36 | 5180 MHz | aus | 20 MHz | **ja** | Scan Signal 77–82; HackRF 23,6 dB, Beacons alle 102,3 ms |
| 36 | 5180 MHz | `arg=1` | 10 MHz | **ja** | Scan Signal 79 |
| 149 | 5745 MHz | `arg=1` | 10 MHz | nein | HackRF 0,4 dB |
| 161 | 5805 MHz | `arg=1` | 10 MHz | nein | HackRF 0,4 dB |
| 165 | 5825 MHz | `arg=1` | 10 MHz | nein | HackRF 0,6 dB |
| 165 | 5825 MHz | aus | **20 MHz** | nein | HackRF 0,4 dB |
| 165 | 5825 MHz | `arg=0` | 10 MHz | nein, **empfängt aber** | 2541 Rahmen fehlerfrei |

Daraus folgt:

1. **Es ist nicht die Bandbreite.** Kanal 165 ohne 11p, also mit den gewöhnlichen 20 MHz, sendet
   genauso nicht.
2. **Es ist nicht der 11p-Modus.** Auf Kanal 36 sendet der ESP mit und ohne ihn.
3. **Es ist nicht `phy_change_channel()`.** Auch über `esp_wifi_set_channel(165)` – den regulären
   Weg zur selben Frequenz – kommt nichts. Nebenbefund: Für den **Empfang** wird
   `phy_change_channel` gar nicht gebraucht, `esp_wifi_set_channel(165)` mit `phy_11p_set` empfängt
   die 10-MHz-Rahmen ebenso (2541 gegen 2763).
4. **Es ist das Band.** In U-NII-1 (5180 MHz) sendet der Chip, in U-NII-3 (5745 bis 5825 MHz) nicht –
   obwohl er dort einwandfrei empfängt.

Die Länderkennung ist dabei notwendig, aber nicht hinreichend: Ohne `esp_wifi_set_country()` mit
`WIFI_COUNTRY_POLICY_MANUAL` und der Kanal-Bitmaske sendet der Treiber überhaupt nicht, auch nicht
auf Kanal 36. Mit ihr sendet er auf 36, auf 165 aber weiterhin nicht.

#### Auch die PHY-Testschnittstelle sendet nicht auf 5825 MHz

Espressifs Zertifizierungsschnittstelle (unten) umgeht den WLAN-Stack vollständig – die PHY sendet
selbst. Sie ist damit der direkteste Weg zur Frage, ob die Hardware 5825 MHz überhaupt kann.

Gemessen mit abgeschalteter Verstärkung (`-l 0 -g 0`), weil erst dann der Rauschboden sauber ist:

| Kanal | Frequenz | Backoff | während der Sendung | danach |
|---|---|---|---|---|
| 6 | 2437 MHz | 0 dB | **12,4 dB über Median** | 0,1 dB |
| 165 | 5825 MHz | 10 dB | 0,0 dB | 0,0 dB |

Der Kontrast auf Kanal 6 – 12,4 dB während, 0,1 dB danach – **validiert den Messaufbau lupenrein**:
Die Schnittstelle sendet, und das Messverfahren erkennt es zeitlich korreliert. Auf Kanal 165 kommt
nichts, bei 8 dB mehr Leistung als zuvor.

Das deckt sich mit der Doku von `esp_phy_wifi_tx()`, die für den Kanal wörtlich „1~14" nennt: Die
Schnittstelle nimmt nur 2,4-GHz-Kanäle. Damit beantwortet sie die Hardware-Frage **nicht** – sie geht
gar nicht erst auf 5 GHz.

**Lehre für die Messtechnik:** Mit 48 dB Verstärkung (`-l 24 -g 24`) zeigte dieselbe Lage 8 bis 10 dB
„Signal" – auch bei der Betriebsfirmware, die nachweislich keine Sendefunktion gelinkt hat. Das war
Fremdverkehr und Eigenrauschen, kein Sender. Ein Zwischenbefund „es sendet" aus einer solchen Messung
war falsch und ist erst durch die Referenzmessung mit der Betriebsfirmware aufgefallen. **Jede
Sendemessung braucht diese Referenz**, und die Verstärkung gehört so weit herunter, dass der Boden
flach ist. Dazu das Rechenargument: Bei 5 cm Abstand hat ein Signal nur rund 22 dB Freiraumdämpfung,
2 dBm kommen also mit −20 dBm an. Was bei dieser Nähe nicht deutlich über dem Boden liegt, ist kein
Sender.

#### Die Testschnittstelle ignoriert den Kanalparameter

Der Sweep über das undokumentierte `conf`-Byte von `esp_phy_rftest_config()`, je Wert 3 s senden und
2 s Pause, ausgewertet über die Spitze in 50-µs-Blöcken:

| `conf` | Kanal 6 (2437 MHz) | Kanal 165 (5825 MHz) |
|---|---|---|
| 0 | **+12,1 dB**, 994 von 1000 Blöcken | 0,1 dB |
| 1 | +9,2 dB | 0,1 dB |
| 2 | +8,6 dB | 0,1 dB |
| 3 | +8,5 dB | 0,1 dB |
| 4 | +8,4 dB | 0,1 dB |
| 5 bis 7 | 0,1 dB | 0,1 dB |
| Gegenprobe | 0,1 dB | 0,1 dB |

Die Werte 0 bis 4 schalten den Testmodus scharf, ab 5 tut sich nichts mehr. Auf 5825 MHz sendet
**kein** Wert.

Der abschließende Beweis: Mit `chan = 165` angegeben, aber **auf 2437 MHz gemessen**, sendet `conf = 0`
mit +11,4 dB. Der Kanalparameter wird also nicht etwa abgelehnt, sondern ignoriert – die Funktion
sendet in 2,4 GHz, was man ihr auch übergibt. Das deckt sich mit der Doku („chan: 1~14") und beendet
diesen Weg.

#### Der Bandmodus ist die beste Erklärung – und bricht den Sender

Der C5 ist ein Doppelband-Chip, und ESP-IDF hat dafür einen **Bandmodus**, den wir nie gesetzt
haben: `esp_wifi_set_band_mode(WIFI_BAND_MODE_5G_ONLY)`. Dazu passen zwei Sätze aus `esp_wifi.h`:

> „Can not set WiFi protocol under band mode 2.4G + 5G (WIFI_BAND_MODE_AUTO)"
> „Can not set WiFi bandwidth under band mode 2.4G + 5G (WIFI_BAND_MODE_AUTO)"

Im gemischten Band – unserem Zustand – nimmt der Treiber also **weder Protokoll noch Bandbreite**
an. Das ist die erste Erklärung, die zu allen Messungen passt: Der Empfang läuft über Promiscuous
und die PHY-Aufrufe an der Bandlogik vorbei, der **Sender** hängt am Treiber. In
[esphome#3861](https://github.com/orgs/esphome/discussions/3861) lief ESP-NOW damit zwischen zwei C5
auf Kanal 36.

Geprüft mit `WIFI_PROTOCOL_11A` (dem OFDM-Standard des 5-GHz-Bands) und `WIFI_BW20`, in drei
Reihenfolgen – gemessen am Access Point auf **Kanal 36**, der ohne diese Aufrufe mit Signal 77 bis 82
im Scan steht:

| Reihenfolge | AP auf Kanal 36 |
|---|---|
| ohne Bandmodus (Bestand) | **Signal 77 bis 82** |
| Bandmodus nach `esp_wifi_start()` | weg |
| Bandmodus vor `esp_wifi_start()`, nach `set_mode` | weg |
| Bandmodus direkt nach `esp_wifi_init()`, vor `phy_11p_set` | weg |

#### Die Banddiagnose im Status – und was sie sofort zeigte

Die drei Reihenfolgen oben waren blind: Rückgabewert und `esp_wifi_get_band_mode()` landen nur im
UART-Log, und UART0 ist am Board nicht herausgeführt (`CONFIG_ESP_CONSOLE_SECONDARY_NONE`). Der
Sendeteil des Status trägt deshalb jetzt vier Byte mehr – angenommener Bandmodus, Protokollmaske,
Fehlerbits je Aufruf und die unteren acht Bit des `esp_err_t`. `esp_tx.py status` macht daraus Text:

```json
{ "mode": "nicht abgefragt", "protocols": ["keine"],
  "rejected": ["Bandmodus"], "reason": "ESP_ERR_INVALID_ARG" }
```

**Beim ersten Blick war die Frage beantwortet:** `esp_wifi_set_band_mode()` wurde mit
`ESP_ERR_INVALID_ARG` **abgelehnt** – es ging also nie um die Reihenfolge, der Aufruf lief nie. Und
die Antwort steht in der Doku, zwei Zeilen unter der Signatur:

> „ESP_ERR_WIFI_NOT_STARTED: WiFi is not started by esp_wifi_start"
> „When a WiFi band mode change triggers a band change, if no channel is set for the current band, a
> default channel will be assigned: channel 1 for 2.4G band and **channel 36 for 5G band**."

Der Aufruf muss **hinter `esp_wifi_start()`** – und er setzt dabei den Kanal zurück. Das erklärt
rückblickend auch den ersten Versuch: Der Bandwechsel lief dort, aber der Access Point war nicht
„weg", sondern auf Kanal 36 gewandert. Nach der Umstellung meldet die Diagnose `"rejected": null`,
alle drei Aufrufe gehen durch.

#### Der Bandmodus bringt den Sender zum Schweigen, fehlerfrei

Der Faden ist bis zum Ende verfolgt, mit der Diagnose als Führung. Die Fehlerbits sind dafür auf acht
erweitert – auch die Abfragen, die Wiederherstellung des Empfangs, die Neueinstellung des Interface
und der Kanal nach dem Bandwechsel melden sich einzeln.

| Schritt | Diagnose | Sendet |
|---|---|---|
| ohne Bandmodus, AP auf Kanal 36 | – | **ja, Signal 77 bis 82** |
| Bandmodus, Umweg über Kanal 140 | `rejected: ["Empfang wiederherstellen"]` | nein |
| Bandmodus, Kanal direkt, alles auf 165 | `mode: 5 GHz`, `11a`, **keine Fehler** | nein |
| dazu AP neu eingestellt und Kanal gesetzt | **keine Fehler** | nein |

Zwei Zwischenbefunde haben dabei je einen eigenen Wert:

**`radio_restore_receive()` scheitert am Umweg.** `switch_to_11p()` geht über
`NEARBY_WIFI_CHANNEL 140`, und die Länderkennung erlaubt per Bitmaske nur den Zielkanal. Im reinen
5-GHz-Band ist 140 damit ungültig, der Aufruf scheitert, und mit ihm der ganze Sendeaufbau. Mit dem
direkten Weg auf den Zielkanal ist der Fehler weg – ein Grund mehr, den Umweg loszuwerden, den der
Empfang ohnehin nicht braucht.

**Ein Access Point lässt sich auf Kanal 165 nicht starten.** `radio_tx_start()` bricht dort schon vor
der Banddiagnose ab, während Kanal 36 trägt. Als Messmittel ist der AP also auf die unteren Kanäle
beschränkt.

**Der eigentliche Befund ist aber der:** Mit gesetztem Bandmodus sendet der Treiber nicht mehr,
obwohl **kein einziger Aufruf einen Fehler meldet**. Auf Kanal 36 steht der Access Point ohne
Bandwechsel mit Signal 77 bis 82 im Scan und verschwindet mit ihm – bei sauberer Diagnose. Der
Bandmodus ist damit nicht die Lösung, sondern verschlechtert die Lage; in ESP-IDF v6.1 scheint er
für den C5 nicht vollständig zu tragen. Das deckt sich mit
[esphome#3861](https://github.com/orgs/esphome/discussions/3861), wo `esp_wifi_config_espnow_rate()`
auf dem C5 `ESP_FAIL` liefert und der Autor auf andere Aufrufe ausweichen musste.

#### Was der Treiber zum Senden meldet – und was ankommt

Der Kern in zwei Zahlen, gemessen im STA-Betrieb auf 5825 MHz mit vollständig sauberer Diagnose
(5-GHz-Band, 802.11a, keine Fehler):

| Was | Wert |
|---|---|
| `framesSent` | **275** |
| `sendErrors` | **0** |
| Energie am HackRF bei 5 cm | 0,1 dB über dem Boden, also keine |

**`esp_wifi_80211_tx()` nimmt jeden Rahmen an und meldet ESP_OK, und es wird nichts abgestrahlt.**
Damit ist die Konfigurationsspur zu Ende: Es gibt keine Einstellung mehr, die noch fehlen könnte –
Band, Protokoll, Bandbreite, Kanal, Länderkennung, 11p und Leistung sind gesetzt, der Treiber
bestätigt jeden Auftrag. Was bleibt, liegt unterhalb des Treibers: in der PHY oder in den
Kalibrierdaten des Chips für dieses Band.

Nebenbei hat die **SRD-Sperre aus Stufe 4 ihren Zweck erfüllt**: Der Gegentest auf 5180 MHz ließ sich
nicht bauen, weil die Frequenz außerhalb von 5725 bis 5875 MHz liegt. `check_tx_limits.sh` hat ihn
verweigert – richtig so, auch wenn er hier gelegen gekommen wäre.

**Die Lehre ist allgemeiner als dieser Fall:** Drei Versuche mit je einem Build-, Flash- und
Messzyklus hätten entfallen können. Wo eine Diagnose nicht sichtbar ist, wird geraten – und Raten
kostet hier jedes Mal eine Viertelstunde.

#### `phy_set_chanfreq()` stimmt nicht nutzbar um

> **Nachtrag vom 2026-11-09, dieser Befund ist entwertet.** `phy_pbus_xpd_tx_on()` war in
> `radio.c` als `void(void)` deklariert, nimmt aber zwei Argumente – der Aufruf lief also mit
> undefinierten Registerinhalten, und der Versuch war nicht der, für den er gehalten wurde. Die
> Deklaration ist korrigiert, der Versuch nicht wiederholt. Hinfällig ist er ohnehin, weil der
> Trägertest zeigt, dass `phy_set_chanfreq()` die Frequenz sehr wohl nutzbar setzt – es fehlten
> `phy_txcal_debuge_mode_new()` und `phy_set_chan_interp()`, nicht die Frequenzumstellung.

Der Versuch mit der Funktion, die esp-sdr für den C5 benutzt, mit und ohne deren Nachbehandlung:

| Aufbau | Empfang auf 5825 MHz | Senden |
|---|---|---|
| `phy_change_channel(5825, 1, 0, 0)` – unser Bestand | **2763 Rahmen** | nein |
| `phy_set_chanfreq(5825, 0)` + `phy_pbus_xpd_tx_on()` | **0 Rahmen** | nein (0,0 dB, Referenz 0,1 dB) |
| dazu `phy_pbus_workmode()`, `phy_pbus_xpd_rx_on(1)`, `phy_set_rxclk_en(1)` | **0 Rahmen** | – |

Die Funktion **wirkt** – sonst bliebe der Empfang unverändert –, aber sie stellt die PHY nicht auf
einen brauchbaren Zustand. Es fehlt, was esp-sdr vor dem Umstimmen tut: `rx_recalibrate(mhz)` mit
frequenzabhängiger Kalibrierung und Registerschreibvorgängen über `phy_chip_i2c_readReg` /
`phy_i2c_writeReg` im Block 0x67. Deren Kommentar sagt es ausdrücklich: „Fresh per-frequency RX
measurements are installed before channel setup."

Ein zweiter Verdacht: Der Modus-Parameter wählt bei esp-sdr den PHY-Zweig nach Bandbreite, 0 für
11 bis 23 MHz. Unsere 10 MHz liegen **unter** diesem Bereich, und `phy_11p_set` könnte mit
`phy_set_chanfreq` kollidieren.

**Bewertung:** Dieser Weg ist nicht mit zwei Funktionsaufrufen zu gehen. Er hieße, den
Umstimmpfad von esp-sdr nachzubauen – Kalibrierung, Registerblöcke, Modus-Kurve – und dann
zusätzlich den Sendepfad zu finden, den esp-sdr gar nicht hat. Das ist ein eigenes Vorhaben, kein
Schritt in diesem.

#### Kein Weg: ESP32-SDR-Transceiver

[jochenhammes/esp32-sdr-trx](https://github.com/jochenhammes/esp32-sdr-trx) sendet tatsächlich über
das WLAN-Radio eines ESP32 – aber auf einem anderen Chip (S3), in einem anderen Band (2,32 bis
2,45 GHz) und in einem anderen Verfahren: Es steuert den **Testton** der PHY in Frequenz und
Amplitude (Polar-Modulation über das RF-PLL-Wort, `LO = 30 MHz × (32 + W / 65536)`, Amplitude über ein
Gain-Feld in Register `0x60006040`) und erzeugt damit FM, SSB und RTTY. Keine OFDM-Rahmen, einige
Mikrowatt, unkalibriert. Eine I/Q-Wiedergabe gibt es nur in einem Forschungszweig und ebenfalls nur
für den S3.

Für uns ist nichts davon übertragbar – lehrreich ist nur, dass der Testtonmodus zur Laufzeit über
das PLL-Wort umstimmbar ist, mit bis zu 40 000 Änderungen je Sekunde. Das zeigt, wie tief man in die
PHY greifen kann, wenn man die Register des jeweiligen Chips kennt.

#### Weitere PHY-Funktionen, die es gibt (Fund über ESPARGOS/esp-sdr)

`nm` liest `libphy.a` nicht – es meldet null Symbole, auch für das nachweislich vorhandene
`phy_11p_set`. **`strings` auf das Archiv** zeigt sie dagegen, und darunter sind Funktionen, die
näher an unserem Problem liegen als `phy_change_channel`:

| Symbol | Warum interessant |
|---|---|
| `phy_set_chanfreq` | Das Projekt [ESPARGOS/esp-sdr](https://github.com/ESPARGOS/esp-sdr) stellt damit beim C5 die Frequenz ein, bis 6000 MHz |
| `phy_band_change` | Ein Bandwechsel – alle Befunde deuten darauf, dass U-NII-3 nie erreicht wird |
| `phy_freq_band_reg_set` | Bandregister |
| `phy_set_channel_rfpll_freq_new` | PLL-Frequenz direkt |
| `phy_chan_to_freq`, `phy_chip_set_chan` | Kanal-Frequenz-Umrechnung und Kanalsetzung der Hardware |

esp-sdr selbst hilft beim Senden nicht: Es ist ausdrücklich ein Empfangsprojekt („turns the
Wi-Fi/Bluetooth radio of an ordinary ESP32 board into a **receive-only** software-defined radio",
„uses PHY library calls to pick a frequency and **disable transmit**"). Der C5 ist dort unterstützt
und empfängt laut Messung von 5180 bis 5800 MHz; zu 5825 MHz, zu 10 MHz Bandbreite und zu Senden
sagt das Repo nichts. Nützlich ist es als **Nachweis, dass diese Funktionen benutzbar sind** – und
als Quelle für die Aufrufkonvention.

#### Der EMV-Test von OpenTrafficMap belegt kein Senden von Rahmen

OpenTrafficMap schreibt, beim EMV-Test auf 5,9 GHz gesendet zu haben – aber nicht, **was**. Für eine
Zertifizierungsmessung braucht es kein funktionierendes Protokoll, nur ein definiertes Signal. Und
ESP-IDF bringt dafür eine eigene Schnittstelle mit, `esp_phy_cert_test.h`:

| Funktion | Zweck |
|---|---|
| `esp_phy_rftest_config(1)`, `esp_phy_rftest_init()` | in den RF-Testmodus gehen |
| `esp_phy_wifi_tx(chan, rate, backoff, length, delay, num)` | Pakete senden; `num = 0` heißt dauernd, `backoff` senkt die Leistung in Schritten von 0,25 dB |
| `esp_phy_tx_contin_en(true)` | Dauersendung, ausdrücklich „can be used for certification testing" |
| `esp_phy_test_start_stop(3 / 0)` | Senden beginnen und beenden |

Damit lässt sich ein EMV-Test fahren, ohne dass `esp_wifi_80211_tx()` je einen Rahmen abstrahlt.
Solange nicht belegt ist, was dort gesendet wurde, ist der Test **kein Nachweis**, dass dieser Chip
ITS-G5-Rahmen senden kann.

**Für uns ist diese Schnittstelle trotzdem wertvoll:** Sie löst Messung A. Der `backoff`-Parameter
ist genau der Stellbereich, dessen Monotonie das Gate prüfen soll, und ein Dauersignal ist im
Spektrum ohne Burst-Erkennung messbar. Damit sind Leistung, belegte Bandbreite und Flanken
bestimmbar – auch wenn das Senden echter CAMs offen bleibt. Ob `chan` beim C5 auch 5-GHz-Kanäle
annimmt, ist zu prüfen; die Doku nennt „1~14".

#### Nebenbefund: „US" ist schlechter als „01"

`esp_wifi_set_country()` mit `cc = "US"` – wo U-NII-3 regulär erlaubt ist – half nicht, weder mit der
Landestabelle noch mit eigener Kanalliste. Der Kontrolltest zeigte mehr: Mit „US" sendet der ESP
**auch auf Kanal 36 nicht mehr**, wo er mit „01" Signal 77–82 hatte. Der Aufruf schlägt dabei nicht
fehl (`capable` bleibt `true`). Ursache unklar; „01" bleibt der bessere Wert.

#### Was noch zu klären ist

| Frage | Weg |
|---|---|
| ~~Unterstützt der ESP32-C5 U-NII-3 zum Senden überhaupt?~~ | **Beantwortet: ja.** Der Trägertest vom 2026-11-09 zeigt eine CW-Linie auf 5825 und 5840 MHz. Es ist nicht die Hardware |
| ~~Hilft eine andere Länderkennung?~~ | **Geprüft: nein.** „US" macht es schlechter, siehe Nebenbefund |
| ~~Nimmt `esp_phy_wifi_tx()` 5-GHz-Kanäle?~~ | **Geprüft: nein.** Auf Kanal 6 sendet sie nachweislich, auf 165 nicht – die Doku nennt „1~14" |
| ~~Gibt es einen 5-GHz-Weg in der Testschnittstelle?~~ | **Geprüft: nein.** Die Werte 0 bis 4 senden, aber nur in 2,4 GHz; der Kanalparameter wird ignoriert |
| ~~Stellt `phy_set_chanfreq()` auch den Sender um?~~ | **Geprüft: nein**, und sie bricht sogar den Empfang. Ohne esp-sdrs Kalibrierung unbrauchbar |
| Den Umstimmpfad von esp-sdr nachbauen? | Eigenes Vorhaben: Kalibrierung, Registerblöcke, Modus-Kurve – und der Sendepfad fehlt dort ganz |
| ~~Lehnt der Treiber den Bandmodus ab?~~ | **Beantwortet: ja, mit `ESP_ERR_INVALID_ARG`** – weil der Aufruf vor `esp_wifi_start()` stand. Danach läuft er |
| ~~Warum sendet der AP nach dem Bandwechsel nicht?~~ | **Verfolgt: der Bandmodus selbst ist es**, fehlerfrei und trotzdem stumm. Nicht die Lösung, sondern eine Verschlechterung |
| Was liegt unterhalb des Treibers? | **Eingegrenzt:** Der Träger läuft, sobald `phy_txcal_debuge_mode_new()` und `phy_set_chan_interp()` davor stehen. Die Spur ist die Sendekalibrierung je Kanal |
| Was hat OpenTrafficMap wirklich gesendet? | Die lohnendste offene Frage, nach allem Gemessenen gezielt stellbar |
| ~~Kann der C5 U-NII-3 senden?~~ | **Beantwortet: ja**, siehe Trägertest. Die acht geprüften Wege sagten nein, weil sie alle über den Rahmenweg liefen |
| Was meldet `esp_wifi_get_country()` wirklich? | Auslesen und in den Status legen – bisher ist nur der Rückgabewert von `set_country` geprüft |
| Weiß OpenTrafficMap mehr? | Sie haben die PHY-Aufrufe gefunden; vielleicht ist Senden mit diesem Chip bekannt unmöglich |

Die erste Zeile ist der einzige Weg, der noch unter dem Treiber ansetzt.

#### Frühere Teilbefunde (überholt, aber belegt)

Dieselbe Sitzung, mit Diagnose-Firmwares systematisch durchprobiert. Als Nachweis diente neben dem
HackRF der WLAN-Scan eines Notebooks – der ist unabhängig und eindeutig: Ein Access Point mit 8 dBm
im selben Raum muss auftauchen.

| Aufbau | Empfang | Senden |
|---|---|---|
| `phy_11p_set(1, 0)`, `phy_change_channel(5825)` – wie im Betrieb | **2763 Rahmen, fehlerfrei** | **nein** |
| ohne 11p, regulärer Kanal 36 über `esp_wifi_set_channel` | – | **ja**, SSID mit Signal 82 |
| `phy_11p_set(1, 1)`, Access Point auf regulärem Kanal 36 | – | **ja**, Signal 79 |
| `phy_11p_set(1, 1)`, `phy_change_channel(5825)` | **0 Rahmen** | nein |
| `phy_11p_set(1, 2)` | – | nein |

Daraus folgt:

1. **Der Chip kann senden.** Auf einem regulären WLAN-Kanal geht es, mit und ohne 11p.
2. **Nach `phy_change_channel()` sendet er nicht.** Die undokumentierte Frequenzumstellung wirkt auf
   den Empfänger – der hört nachweislich auf 5825 MHz – aber nicht auf den Sendeweg.
3. **Der zweite Parameter von `phy_11p_set()` schaltet zwischen Empfang und Senden um.** Mit 0 wird
   empfangen, mit 1 gesendet, mit 2 nichts. Beides zugleich gab es in keiner Kombination.

Das passt dazu, dass OpenTrafficMap diese Aufrufe nur für den **Empfang** belegt hat. Für das Senden
auf einer Frequenz außerhalb des WLAN-Kanalrasters fehlt der Weg.

#### Zwei Nebenwege, die nötig aber nicht ausreichend waren

**Länderkennung.** Ohne `esp_wifi_set_country()` mit `WIFI_COUNTRY_POLICY_MANUAL` und der Bitmaske
des Kanals sendet der Treiber überhaupt nicht: 5725–5875 MHz ist in Europa kein WLAN-Band, die
Regulierungstabelle kennt den Kanal also nicht. Beim Empfang greift sie nicht, deshalb fiel es erst
beim Senden auf. Das steht jetzt in `radio_tx_start()`; zulässig ist es, weil hier nicht als WLAN
gesendet wird, sondern als SRD mit 2 dBm gegen erlaubte 25 mW EIRP.

**Ein eigener Testfehler.** Der erste Versuch „ohne 11p" war keiner: `radio_start()` ruft
`phy_11p_set()` lange vor dem Sendeteil, und übersprungen wurde nur die Wiederherstellung. Erst als
die Umschaltung wirklich ganz ausblieb, kam die SSID im Scan – und damit die Erkenntnis.

#### Was jetzt noch zu probieren wäre

| Ansatz | Aussicht |
|---|---|
| ~~`phy_txcal_debuge_mode_new()` vor dem Rahmensenden~~ | **Geprüft: nicht nötig.** Der Kontrollversuch ohne den Aufruf sendet gleich gut – es sendet ohnehin, der alte Negativbefund war ein Messfehler |
| ~~Trägertest über `phy_start_tx_tone_step` auf 5825 MHz~~ | **Durchgeführt: der Träger steht**, 59 bis 66 dB über der Stille, Positivkontrolle bestanden. Die Hardwarefrage ist beantwortet |
| Bei OpenTrafficMap nachfragen | Offen, und nach allem Gemessenen gezielt stellbar: nicht *ob*, sondern *was* sie auf 5,9 GHz gesendet haben |
| Weitere Parameter von `phy_change_channel(freq, 1, 0, 0)` durchprobieren | Offen, aber die Aussicht ist gesunken: Auch `esp_wifi_set_channel()` ohne `phy_change_channel` sendet im Band nicht. Die Funktion ist also nicht die Ursache |
| ~~Vor jedem Rahmen auf `phy_11p_set(1, 1)` schalten, danach zurück auf 0~~ | **Hinfällig.** Die Annahme, der zweite Parameter schalte zwischen Empfang und Senden um, kam von Kanal 36 – dort sendet der Chip mit **und ohne** 11p. Im Band 5745–5825 MHz sendet keine der drei Einstellungen |
| ~~Auf einem regulären Kanal mit 10 MHz senden~~ | **Geprüft: nein.** Kanal 165 über `esp_wifi_set_channel()` ist 5825 MHz und bleibt stumm, mit und ohne 11p. Damit ist auch die Bandbreite als Ursache ausgeschlossen |

**Diese Tabelle ist mit dem 2026-11-09 erledigt** – es sendet, und zwar ohne jeden der hier
gesammelten Tricks. Was bleibt, steht in „Was jetzt gilt" am Ende: Sendeleistung vermessen und
Stufe 6, der Fahrtest mit zwei Rädern.

Solange das offen ist, bleibt der Weg über den HackRF (Stufe 2): `its-cam-pcap` erzeugt die Rahmen,
`srd-send.sh replay` sendet sie, ein zweites Pedalfunk-Gerät empfängt. Damit lässt sich der Inhalt
prüfen, nur nicht das Senden aus dem Rad selbst.

#### Nebenbefund: QoS-Data geht nicht

`esp_wifi_80211_tx()` ist laut ESP-IDF auf *„beacon/probe request/probe response/action and
non-QoS"* beschränkt. ITS-G5 schreibt QoS-Data vor, und `ethernetToDot11()` baut es so (Frame
Control `0x8800`). Diese Rahmen lehnt der Treiber ab:

| Rahmentyp | gesendet | Fehler |
|---|---|---|
| QoS Data (`0x8800`), wie ITS-G5 | 0 von 30 | 17 |
| Non-QoS Data (`0x0800`) | 24 von 24 | 0 |

Der Zähler steigt also nur mit Non-QoS – abgestrahlt wird trotzdem nichts.

> **Nachtrag vom 2026-11-09:** Abgestrahlt wird inzwischen doch, siehe die Befunde am Ende. Und der
> Sendeweg der App baut seine Rahmen jetzt ohne QoS: `ethernetToDot11()` hat dafür den Schalter
> `Dot11DataFrame`, und `ItsTransmitter` setzt ihn auf `nonQos`. Ohne das hätte der Fahrtest nur
> `sendErrors` hochgezählt, ohne dass ein Rahmen die Antenne erreicht – der Unterschied steckt in
> einem einzigen Byte. Zwei Tests sichern ihn ab, einer an der Funktion und einer an der ganzen
> Kette. **Für den ITS-Kanal ist
das ein weiterer Konformitätsmangel neben DCC und der fehlenden Signatur:** Ein Non-QoS-Data-Rahmen
entspricht nicht EN 302 663, und ein konformer Empfänger darf ihn verwerfen. Der eigene
Empfangspfad nimmt beide an (`dot11_frame.cpp` rechnet den QoS-Versatz nur, wenn das Bit steht).

Für einen Konformitäts- oder CE-Nachweis bleibt es ohnehin beim EMV-Labor; diese Messungen belegen
die Einhaltung für den Eigenbetrieb.

#### Der einzige verbleibende Weg: Testton über die PHY

Die ESP-IDF-Testschnittstelle ist durchprobiert und endet bei 2,4 GHz. Darunter liegt aber noch eine
Ebene: `libphy.a` enthält den Sendepfad als einzelne Funktionen. Gefunden mit `strings` über die
Bibliothek – `nm` liefert für dieses Archiv null Symbole, der erste Suchversuch war deshalb wertlos.

| Gruppe | Symbole in `libphy.a` |
|---|---|
| Testton, Sendekette | `phy_start_tx_tone_step`, `phy_stop_tx_tone`, `phy_txtone_linear_pwr` |
| Leistungsmessung im Chip | `phy_meas_tone_pwr_db`, `phy_pwdet_tone_start`, `phy_get_tone_sar_dout` |
| Frequenz, LO | `phy_set_chanfreq`, `phy_set_channel_rfpll_freq_new`, `phy_rfpll_cal_set`, `phy_correct_rfpll_offset` |
| Sendepfad schalten | `phy_pbus_xpd_tx_on`/`_off`, `phy_pbus_xpd_iq_path`, `phy_pbus_xpd_dpd_path` |
| IQ und DAC | `phy_dac_rate_set`, `phy_dac_scale_set`, `phy_iq_swap_set`, `phy_iq_corr_enable`, `phy_get_txiq_set` |

Die dokumentierte Entsprechung `esp_phy_wifi_tx_tone(start, chan, backoff)` aus `librftest.a` ist ein
echter Dauerträger, aber die Doku nennt wieder *„CW channel setting, 1~14"* – dieselbe
2,4-GHz-Grenze wie bei `esp_phy_wifi_tx()`, und die ist gemessen bestätigt. Interessant ist allein
die undokumentierte `phy_start_tx_tone_step`: Dort kommt die Frequenz nicht aus einem Kanalindex,
sondern vom LO, also aus `phy_set_chanfreq()` oder direkt dem PLL-Wort. Genau so arbeitet
`esp32-sdr-trx` (ESP32-S3): *„The PHY library's test-tone mode switches on the transmit chain with an
unmodulated carrier at the LO."*

**Was das beantworten würde.** Nach allem Messen bleibt genau eine Frage offen: Kann die Hardware
5825 MHz überhaupt abstrahlen? Heute ist nur bekannt, dass der Treiber jeden Rahmen mit `ESP_OK`
quittiert und nichts herauskommt – ob die PHY nicht will oder nicht kann, ist unentschieden. Ein
Träger entscheidet das in einer Messung. Und `phy_meas_tone_pwr_db()` wäre ein Leistungsmesser im
Chip selbst, mit dem die Monotonie des Stellbereichs aus Messung A ohne den unkalibrierten HackRF
prüfbar würde.

**Was es nicht beantwortet.** Keine 802.11p-Rahmen. Der Testtonweg ist Polarmodulation: Frequenz
über das PLL-Wort, Amplitude über ein Gain-Feld. `esp32-sdr-trx` macht damit FM, SSB und RTTY –
schmalbandig, ein Träger, einige Mikrowatt. OFDM braucht echte IQ-Samples; dafür müsste die
IQ-Playback-Engine angesteuert werden (`phy_pbus_xpd_iq_path`, `phy_dac_rate_set`,
`phy_dac_scale_set`), die dort nur in einem Forschungszweig existiert, nur für den S3 und
ausdrücklich unfertig. Dazu käme ein eigener 10-MHz-OFDM-Modulator: IFFT, Scrambler, Faltungscode,
Interleaver, Pilottöne, Präambel, Timing. Das ist ein eigenes Vorhaben über Monate, kein Schritt in
diesem – und am Ende ein Sender ohne jede Konformitätsaussage.

**Auflagen, falls der Trägertest gefahren wird.** Die Signaturen sind unbekannt; ein falscher Aufruf
kann die PHY in einen Zustand bringen, in dem sie unbefristet und mit unbekannter Leistung sendet.
Die Grenzprüfung in `tx_limits.c` greift dabei nicht, weil die PHY von sich aus sendet und kein
Rahmen durch den Treiber geht. Deshalb:

- nur mit Dämpfungsglied oder in abgeschirmter Umgebung,
- harte Zeitbegrenzung im Code, wie sie `tx/rf_test.c` schon hat,
- `phy_stop_tx_tone()` in jedem Fehler- und Abbruchpfad,
- eigener Kconfig-Schalter, Vorgabe `n`, und wie `rf_test.c` außerhalb von `main/`.

Das ist auch der Grund, den ESPARGOS für ihr Schweigen nennt, und der ist sachlich: ein Dauerträger
ohne funktionierende Leistungsregelung, 30 MHz unter dem ITS-Band und 10 MHz über dem Mautband.

**Bewertung.** Der Trägertest kostet einen Bauzyklus und beantwortet die letzte offene
Hardwarefrage; kommt dort nichts, ist die Sache für den C5 entschieden und jede weitere Suche
gespart. Das Projektziel – CAMs, die ein zweites Rad empfängt – erreicht dieser Weg aber nicht.
Dafür bleibt der HackRF, der es heute schon kann.

### Befund 2026-11-09: Der Träger steht – es ist nicht die Hardware

**Der ESP32-C5 strahlt auf 5825 MHz ab.** Nach elf erfolglosen Konfigurationen über den
Rahmenweg kehrt der Trägertest den Befund um: Über den Testtongenerator der PHY entsteht eine
saubere CW-Linie im Band. Was fehlt, liegt also nicht in der Hardware und nicht in der
Frequenzaufbereitung, sondern in der Kette zwischen Treiber und Sendepfad.

#### Die Aufrufkette

Gefunden durch Disassemblieren von `libphy.a` und `librftest.a` (ESP-IDF v6.1). Espressifs
eigener Trägerbefehl `esp_phy_wifi_tx_tone()` ist nur ein Mantel um `wifiscwout()`, und die macht:

```c
rftest_set_chan(chan, 0);
phy_txcal_debuge_mode_new();
gain = phy_set_chan_interp(&phy_param[0x100], chan);
phy_start_tx_tone_step(1, 0, clamp((int8_t)(gain + backoff + 32)), 0, 0, 0);
```

und zum Abschalten

```c
phy_start_tx_tone_step(0, 0, 0, 0, 0, 0);
phy_txcal_work_mode();
```

Die Signatur von `phy_start_tx_tone_step()` ist damit dreifach belegt: aus dem eigenen
Disassemblat, aus dem Aufruf in `phy_meas_tone_pwr_db()` und aus dem in `wifiscwout()`. Es sind
zwei Töne mit je Enable, Schrittweite und Pegel; sind beide Enables 0, räumt die Funktion auf
statt einzuschalten. Die Register liegen bei `0x600A041C` und `0x600A0420`:

```
reg = (enable << 18) | ((-gain & 0xFF) << 10) | (step >> 2)
```

**Die beiden Schritte vor dem Ton sind nicht Beiwerk.** Ein erster Versuch ohne
`phy_txcal_debuge_mode_new()` und ohne die Interpolation blieb auf allen drei Frequenzen stumm,
auch auf der Positivkontrolle – obwohl das Enable-Bit im Register nachweislich stand
(`ctrl` wechselte `07 → 04 → 07`, Pegelfeld korrekt belegt). Der Aufruf allein erreicht die
Register, aber nicht die Sendekette: Ohne den Kalibrier-Debugmodus bleibt sie unter der Kontrolle
des MAC.

#### Die Messung

Aufbau wie bei den Messungen vom 2026-11-08, HackRF One und ESP unter 5 cm, `-l 24 -g 32`. Zwei
Dinge sind diesmal anders und beide sind Pflicht:

1. **Der Träger liegt 2 MHz neben der Mittenfrequenz** des Empfängers. Das LO-Leck des HackRF
   sitzt immer genau in der Mitte – in den Aufnahmen mit 80,5 dB, also weit über allem anderen.
   Ein Träger auf der Mittenfrequenz wäre davon nicht zu trennen.
2. **Peak-over-Median ist für einen Dauerträger untauglich**, weil der Träger im Median steckt.
   Gemessen wird deshalb schmalbandig im gemittelten Spektrum, und jedem Trägerfenster folgt ein
   gleich langes Stillefenster als Gegenprobe mit identischer Einstellung.

| Abschnitt | gesendet | Träger | Stille | Differenz | Ablage |
|---|---|---|---|---|---|
| `esp_phy_wifi_tx_tone`, Kanal 6 (**Positivkontrolle**) | 2437 MHz | 52,3 dB | −5,6 dB | **57,9 dB** | −5,4 kHz |
| `esp_phy_wifi_tx_tone`, Kanal 165 | 5825 MHz | 66,1 dB | 7,0 dB | **59,1 dB** | −15,1 kHz |
| Kette von Hand, `phy_set_chanfreq` | 5825 MHz | 65,9 dB | 0,4 dB | **65,6 dB** | −22,5 kHz |
| Kette von Hand, `phy_set_chanfreq` | 5840 MHz | 62,4 dB | 2,6 dB | **59,8 dB** | −23,7 kHz |

Vier Gründe, warum das kein Artefakt ist – der zweite ist der tragende:

1. **Die Positivkontrolle trägt.** Auf Kanal 6 kommt der Träger mit 57,9 dB – der Messaufbau ist
   nachweislich in der Lage, einen Träger dieser Art zu sehen. Genau diese Kontrolle fehlte am
   2026-11-08 und hat damals zu einem Fehlschluss geführt.
2. **Die Frequenz folgt der Konfiguration.** Mit `FIRMWARE_FREQUENCY_MHZ=5840` wandert die Linie
   auf 5839,9763 MHz, also um 15 MHz. Das ist das **tragende Argument**: Weder ein Artefakt des
   2,4-GHz-Senders noch ein Quarzfehler des Messempfängers verschiebt ein Signal um 15 MHz, wenn
   sich nur eine Zahl in der Firmware ändert.
3. **Die Ablage ist klein und in der erwarteten Größenordnung** – −5,4 kHz bei 2437 MHz, −15 bis
   −24 kHz bei 5825/5840 MHz, also 2 bis 4 ppm. Mehr ist daraus **nicht** zu schließen: Der Quarz
   des HackRF ist deutlich temperaturabhängig, und ein LO-Fehler des Empfängers erzeugt genau
   dieselbe frequenzproportionale Ablage wie einer des Senders. Die Streuung über die Durchläufe
   bei derselben Frequenz (−15,1 / −17,6 / −20,0 / −22,5 / −24,9 kHz auf 5825 MHz) spricht sogar
   dafür, dass der Messempfänger den Hauptteil beiträgt. Als Indiz für die Quelle des Signals
   taugt die Ablage deshalb nicht, nur als Plausibilitätsprüfung.
4. **Es ist eine schmale Linie am rechten Ort.** Auf 5825 MHz: Maximum 103,7 dB bei
   5824,978 MHz, Flanken innerhalb von 200 kHz um 18 dB abfallend. Im Stillefenster an derselben
   Stelle 37,5 dB, flach über das ganze Fenster.

#### Die Leistungsstellung: Stellbereich ja, Monotonie nein

Messung A ist damit erstmals möglich – und fällt durch. Dieselbe Kette auf 5825 MHz, nur mit
verschiedenen Werten des Backoff-Arguments, je 6 s Träger und 6 s Stille:

| Backoff | Pegel-Code | Träger über Stille |
|---|---|---|
| 0 (0 dB) | 40 | 58,8 dB |
| 24 (6 dB) | 64 | **69,9 dB** |
| 48 (12 dB) | 88 | 55,9 dB |
| 72 (18 dB) | 112 | 26,0 dB |
| 96 (24 dB) | 0 (Überlauf) | 18,2 dB |
| 120 (30 dB) | 0 (Überlauf) | 19,9 dB |

Zu lesen ist das so:

- **Der Stellbereich ist groß:** 51,7 dB zwischen dem stärksten und dem schwächsten Punkt. Die
  Leistung ist auf diesem Weg also grundsätzlich stellbar.
- **Die Kennlinie ist nicht monoton.** Von Backoff 0 auf 24 steigt der Pegel um 11 dB, erst danach
  fällt er. Das Argument ist kein Dämpfungswert, sondern ein Gain-Code, der nichtlinear auf
  DAC-Skala und Verstärkerstufen abbildet. **Das Gate-Kriterium aus Stufe 5 ist damit nicht
  erfüllt**, und der Träger bleibt ein Werkzeug für den Labortisch.
- **Die beiden letzten Zeilen sind ungültig.** `gain + backoff + 32` läuft als `signed char` über
  und landet nach der Klemmung bei 0 – derselbe Überlauf steckt in Espressifs eigener Rechnung.
  Dass dort noch 18 bis 20 dB stehen, heißt: Pegel-Code 0 schaltet den Träger nicht ab, er dämpft
  ihn nur.
- **Abschalten geht allein über `phy_start_tx_tone_step(0, …)` oder `phy_stop_tx_tone()`.** Das
  gehört in jeden Fehlerpfad, nicht der Pegel 0.

#### Was das für das Vorhaben heißt

**Die Suche verschiebt sich.** Bisher lautete die offene Frage „kann die Hardware U-NII-3 senden?";
sie ist mit ja beantwortet. Die neue Frage ist, warum die Rahmenkette nicht sendet, obwohl Oszillator
und Sendepfad es nachweislich können. Die Spur liegt jetzt bei dem, was `wifiscwout()` zusätzlich
tut und der Rahmenweg nicht: `phy_txcal_debuge_mode_new()` und `phy_set_chan_interp()` – also bei
der **Sendekalibrierung je Kanal**. Fehlt für 5745–5825 MHz die interpolierte Kalibrierung, schaltet
der MAC den Sender nicht frei, während der Debugmodus genau diese Kontrolle übergeht.

**Ein Träger ist noch keine CAM.** Ein unmodulierter Ton trägt keine Information; für Rahmen
braucht es die OFDM-Modulation, und die kommt auf diesem Weg nicht mit. Der Trägertest beantwortet
eine Diagnosefrage, er ist kein Schritt zum Senden von CAMs.

#### Nächste Schritte, nach Aussicht

| Ansatz | Aussicht |
|---|---|
| `phy_txcal_debuge_mode_new()` vor dem Rahmensenden aufrufen | **Der aussichtsreichste Versuch.** Wenn der Debugmodus den Sender freischaltet, könnte er das auch für `esp_wifi_80211_tx()` tun. Billig zu prüfen |
| `phy_set_chan_interp()` für Kanal 165 auswerten | Liefert sie brauchbare Werte, ist die Kalibrierung vorhanden und die Sperre liegt woanders. Der Pegel-Code 8 aus dem Sweep deutet darauf hin, dass sie etwas liefert |
| Kennlinie des Gain-Codes vermessen | Nötig, bevor der Träger je über die Luft geht. Code 0 bis 127 in Schritten, mit Stillefenster – der Aufbau steht |
| Absolute EIRP bestimmen | Messung B, über das Linkbudget gegen die bekannte Empfängerempfindlichkeit |

#### Werkzeuge

Die Messung ist in `firmware/esp32c5/tx/tone_test.c` und wird so gebaut und gefahren:

```bash
# Drei Abschnitte: Positivkontrolle auf Kanal 6, Kanal 165, Kette von Hand
FIRMWARE_FREQUENCY_MHZ=5825 FIRMWARE_TX=1 FIRMWARE_TONE=1 \
  FIRMWARE_TONE_CARRIER=12 FIRMWARE_TONE_BACKOFF=72 docker compose run --rm build-firmware
FIRMWARE_DIST=pedalfunk-esp32c5-tx-5825-tone-carrier12-carrier72 \
  docker compose run --rm flash-firmware

# Stellbereich durchfahren (Messung A)
FIRMWARE_FREQUENCY_MHZ=5825 FIRMWARE_TX=1 FIRMWARE_TONE=1 FIRMWARE_TONE_SWEEP=1 \
  FIRMWARE_TONE_CARRIER=6 docker compose run --rm build-firmware
```

Die Firmware legt die Konsole auf USB-Serial/JTAG, weil sie kein USB-Protokoll führt – die
Messwerte sind damit ohne UART-Kabel lesbar. Sie meldet `TRAEGER AN` und `TRAEGER AUS` als Marker;
daran synchronisiert das Messskript den HackRF, nimmt je Fenster eine Sekunde auf und vergleicht die
Spektren. **Nach der Messung die Betriebsfirmware zurückflashen** – die Testfirmware sendet nach
jedem Reset erneut.

> **Auflagen.** Nur mit Dämpfungsglied oder in abgeschirmter Umgebung. Die Grenzprüfung aus
> `tx_limits.c` greift hier nicht, weil die PHY selbst sendet und kein Rahmen durch den Treiber
> geht; die Begrenzung steckt allein in der Dauer und im Pegel-Code. Die Kennlinie des Codes ist
> nicht vermessen, die abgestrahlte Leistung also nicht bekannt.

### Befund 2026-11-09, zweiter Teil: Der ESP sendet Rahmen auf 5825 MHz

**Die Sendefirmware strahlt 802.11p-Rahmen im Band ab.** Damit ist der Hauptbefund vom 2026-11-08
– „es kommt keine HF" – widerlegt, und zwar nicht nur für den Träger, sondern für den Rahmenweg
selbst. Der geprüfte Verdacht war, dass `phy_txcal_debuge_mode_new()` den Sender freischaltet; der
Kontrollversuch zeigt, dass es **ohne diesen Aufruf genauso sendet**. Der Debugmodus ist nicht die
Ursache, sondern der Anlass, noch einmal richtig zu messen.

#### Die Messung

Aufnahme über die ganze Rahmenbandbreite: 20 MS/s auf 5825 MHz zentriert, `-l 24 -g 32`, je ein
Fenster von 5 s mit und ohne Sendeerlaubnis. Gesendet werden Fahrrad-CAMs über
`tools/rf-test/esp_tx.py` mit 10 Rahmen/s; die Grenzprüfung lässt wegen `Toff` effektiv 6 bis 7
durch.

| | mit Debugmodus | ohne Debugmodus |
|---|---|---|
| Rahmen gesendet (Zähler der Firmware) | 217, 0 Fehler | 227, 0 Fehler |
| Zeitspitze gegen Median, Sendefenster | **24,9 dB** | **25,1 dB** |
| Bursts in 5 s | **30** | **32** |
| Zeitspitze im Stillefenster | 1,8 dB | 0,6 dB |
| Bursts im Stillefenster | 0 | 0 |

Drei Signaturen, die zusammen keinen Zweifel lassen:

1. **Die Burst-Zahl stimmt.** 30 bzw. 32 Bursts in 5 s bei 6,2 bis 6,5 gesendeten Rahmen je
   Sekunde – das ist die erwartete Zahl, nicht irgendeine.
2. **Die Abstände sind die der eigenen Grenzprüfung.** Median 199,5 ms, kleinster Abstand 99,9 ms,
   größter 200,3 ms: ausschließlich Vielfache von 100 ms, also genau das `Toff` aus `tx_limits.c`.
   Kein fremder Sender hält sich an unsere Konfiguration.
3. **Die Bandbreite passt.** Max-Hold von −4 bis +4 MHz bei 64 bis 69 dB, außerhalb von ±5 MHz bei
   45 dB. Das ist die Form eines 10-MHz-Kanals. Im Stillefenster ist dieselbe Spanne flach bei
   44 dB; was dort bei 0 MHz steht, ist das LO-Leck des HackRF.

#### Warum der Befund vom 2026-11-08 falsch war

Ehrlich gesagt ist das nicht restlos geklärt. Belegt sind zwei Fehlerquellen, beide im Messaufbau,
nicht im Gerät:

**Das Messfenster war zu kurz.** Die Grenzprüfung lässt mit `Toff` = 100 ms höchstens 10 Rahmen je
Sekunde durch, praktisch 6 bis 7. In einem Fenster von 2 s liegen damit rund ein Dutzend Bursts von
je 0,3 ms – ein Tastverhältnis von 0,2 Promille. Noch heute fand die erste Messung mit 2 s **nichts**
(Spitze 1,3 dB, null Bursts), dieselbe Firmware mit 5 s dann 30 Bursts mit 24,9 dB. Dazu kam, dass
in jenem ersten Lauf 86 der Rahmen mit Fehler abgewiesen wurden, offenbar gehäuft am Anfang – genau
dort, wo das Fenster lag.

**Die Auswertung passte nicht zum Signal.** Peak-over-Median über 50-µs-Blöcke der Gesamtleistung
ist für so seltene Bursts zu stumpf. Was trägt, ist Max-Hold im Spektrum: Für jeden Frequenzbin das
Maximum über alle FFT-Blöcke von 102 µs. Ein Rahmen von 300 µs füllt drei Blöcke vollständig und
erscheint mit voller Leistung, während das Rauschen nur um wenige dB hochgeht.

**Wahrscheinlich, aber nicht isoliert geprüft:** Beide heutigen Messungen liefen mit
`FIRMWARE_TX_PLAIN_CHANNEL=1`, also mit der direkten Kanalroute. Ohne sie kommt `radio_tx_start()`
gar nicht durch – das Konsolenlog zeigt `radio_tx_start(288): Empfang`, weil
`radio_restore_receive()` über den Umweg `NEARBY_WIFI_CHANNEL 140` scheitert, den die
Länder-Bitmaske nicht erlaubt. Dann bleibt `ready` false, und `radio_tx_submit()` verwirft **stumm,
ohne jeden Zähler**. Für die Betriebsfirmware heißt das: Die direkte Route ist Pflicht, nicht
Diagnose.

**Die Lehre, zum zweiten Mal in diesem Dokument:** Ein Negativbefund braucht eine Positivkontrolle
im selben Messaufbau. Beim Träger hat sie funktioniert und sofort einen untauglichen Messweg
entlarvt. Hier war sie schwer zu bauen – auf 5180 MHz ist die Luft dauerhaft belegt, das Signal
steckt also im Median und taugt nicht als Burst-Referenz. Was sie ersetzt hat, ist die
**Selbstkontrolle des Signals**: Burst-Zahl, Burst-Abstand und Bandbreite waren alle drei
vorhergesagt, bevor gemessen wurde, und alle drei trafen zu.

#### Was jetzt gilt

| Frage | Stand |
|---|---|
| Kann der C5 im Band senden? | **Ja**, Träger und Rahmen, beides gemessen |
| Gehen die eigenen CAMs über die Luft? | **Ja**, als Bursts mit dem konfigurierten `Toff` |
| Braucht es `phy_txcal_debuge_mode_new()`? | **Nein.** Der Kontrollversuch sendet ohne ihn gleich gut |
| Braucht es die direkte Kanalroute? | Ja – ohne sie scheitert `radio_tx_start()` schon am Empfang |
| Müssen die Rahmen Non-QoS sein? | Ja, unverändert. QoS-Data lehnt der Treiber ab: 0 von 250 gesendet, und das bleibt ein Konformitätsmangel für den ITS-Kanal |
| Ist die Sendeleistung belegt? | **Nein.** Messung B steht aus; der Stellbereich des Treibers ist über den Rahmenweg noch nicht vermessen |
| Empfängt ein zweites Rad die CAMs? | Offen, und das ist jetzt der nächste Schritt – Stufe 6 |

> **Nachtrag 2026-11-15:** Die ersten beiden Zeilen galten für den 9. November nachmittags. Seitdem
> sendet der 11p-Pfad nicht mehr, siehe [den letzten Abschnitt](#der-11p-pfad-sendet-nicht-mehr-2026-11-14-bis-2026-12-06).

#### Werkzeuge

```bash
# Sendefirmware mit direkter Kanalroute (Pflicht, sonst kommt radio_tx_start nicht durch)
FIRMWARE_FREQUENCY_MHZ=5825 FIRMWARE_TX=1 FIRMWARE_TX_PLAIN_CHANNEL=1 \
  docker compose run --rm build-firmware
FIRMWARE_DIST=pedalfunk-esp32c5-tx-5825-plainch docker compose run --rm flash-firmware

# Senden lassen; das pcap muss Non-QoS enthalten (Frame Control 0x08, nicht 0x88)
python3 tools/rf-test/esp_tx.py send <pcap> --seconds 35 --rate 10
```

Mit `FIRMWARE_CONSOLE_USB=1` legt der Bau die Konsole auf USB-Serial/JTAG. Der Protokollstrom ist
dann unbrauchbar, aber das Log lesbar – genau damit kam `radio_tx_start(288): Empfang` heraus, nach
zwei Messungen, die nur „alle Zähler null" zeigten. **Bei einer Firmware, die stumm verwirft, ist
das der erste Griff, nicht der letzte.**

## Betriebsart umschalten: ITS-Kanal oder TX-Testmodus

Seit Firmware 0.6 steht die Frequenz nicht mehr fest im Bau, sondern wird zur Laufzeit gewählt.
Damit lässt sich unterwegs entscheiden, ob echte Fahrzeuge gehört oder eigene CAMs gesendet werden –
beides zugleich geht nicht, denn auf dem ITS-Kanal darf ohne Zulassung nicht gesendet werden, und im
SRD-Band sendet niemand sonst.

| | Normalbetrieb | TX-Testmodus |
|---|---|---|
| Frequenz | `PEDALFUNK_FREQUENCY_MHZ`, Vorgabe 5900 | `PEDALFUNK_TEST_FREQUENCY_MHZ`, Vorgabe 5825 |
| Empfang | echte Fahrzeuge auf dem ITS-Kanal | nur andere Pedalfunk-Geräte |
| Senden | **nie**, auch mit Sendefirmware | nach Freigabe, mit Sendefirmware |
| Status-LED | grün | magenta |

**Der Modus ist der Schalter.** Der Wechsel in den Testmodus gibt bei einer Sendefirmware das Senden
gleich mit frei; zwei Handgriffe wären unterwegs einer zu viel. Die Reihenfolge liegt fest und steht
in `apply_mode()` wie in der Engine: hinein erst umschalten, dann freigeben – hinaus erst sperren,
dann umschalten. So liegt der Funk nie mit offener Sendeerlaubnis auf dem ITS-Kanal.

### Zwei Firmwares, beide mit Moduswahl

Der bitgenaue Nachweis bleibt erhalten, und das war die Bedingung:

| Firmware | Moduswechsel | Senden | Nachweis |
|---|---|---|---|
| `pedalfunk-esp32c5` | ja | **nein** | `check_no_tx.sh`: keine Sendefunktion gelinkt |
| `pedalfunk-esp32c5-tx-5825` | ja | im Testmodus | `check_tx_limits.sh` plus `tx_limits.c` |

Die Betriebsfirmware liest dafür ab 0.6 den Rückkanal – aber nur den Typ `0x83`. Die Sendebefehle
sind in ihr nicht übersetzt, `radio_tx_submit()` existiert dort nicht. Wer nur umschalten will, um
im SRD-Band zu *hören*, braucht also keine Sendefirmware; was sie kann, meldet sie im Modusblock
(`switchable` und `canTransmit` getrennt).

**Drei Sperren, unabhängig voneinander:**

1. `PEDALFUNK_TX_ENABLED` hängt an der **Testfrequenz**, nicht an der des Normalbetriebs. Mit einer
   Testfrequenz außerhalb von 5820 bis 5850 MHz lässt sich der Sendeteil nicht bauen. Dass der
   Normalbetrieb auf dem ITS-Kanal liegt, ist dabei ausdrücklich erlaubt – dort wird nie gesendet.
2. `radio_tx_submit()` lehnt jeden Rahmen ab, solange der Funk nicht im Testmodus steht. Das hängt
   nicht daran, dass sich das Smartphone richtig verhält, und wird als `rejectedDisabled` gezählt.
3. Die Grenzprüfung aus `tx_limits.c` gilt unverändert darüber hinaus (`Toff`, `Ton`, Duty Cycle).

### Bedienung

In der App unter **Debug → TX-Testmodus**. Einschalten fragt nach, weil der ESP dabei den ITS-Kanal
verlässt und die eigene Position über Funk ausgibt. Die Anzeige darunter nennt Betriebsart und
Frequenz, und zwar die **gemeldete**: Wechselt die Firmware nicht um, bleibt der Schalter stehen, wo
der ESP wirklich steht.

Vom Rechner aus:

```bash
python3 tools/rf-test/esp_tx.py status          # Betriebsart, Frequenzen, Sendeteil
python3 tools/rf-test/esp_tx.py mode txtest     # ins SRD-Band, Senden frei
python3 tools/rf-test/esp_tx.py mode normal     # zurück auf den ITS-Kanal
```

Das Werkzeug wartet auf den Status, der den Wechsel bestätigt, und bricht ab, wenn er ausbleibt.
Nötig ist das, weil der Status nur jede Sekunde rausgeht – gemessen sind rund zwei Sekunden. Ein
`send` im Normalbetrieb lehnt es von sich aus ab und nennt den Befehl zum Umschalten.

### Der Weg auf die Frequenz richtet sich nach ihr selbst

`switch_to_11p()` entscheidet nicht mehr über eine Bauoption, sondern fragt den Treiber:

- Nimmt er die Frequenz als WLAN-Kanal an, geht es direkt. 5825 MHz ist Kanal 165 – und **nur so
  sendet er auch**, siehe den Befund vom 2026-11-09.
- Lehnt er ab, bleibt der Umweg über einen Kanal, den er kennt, und `phy_change_channel()`. Der
  ITS-Kanal 5900 MHz liegt außerhalb des Rasters und braucht ihn. Zum Empfangen genügt das
  nachweislich.

Abgefragt wird der Treiber und nicht eine nachgebaute Kanaltabelle: Nimmt er den Kanal, ist er
gültig **und** von der Länderkennung freigegeben. Deren Bitmaske enthält deshalb beide Kanäle – den
Sendekanal und den Umweg-Kanal 140. Fehlt letzterer, scheitert die Rückkehr in den Normalbetrieb;
genau das war am 2026-11-09 als `radio_tx_start(288): Empfang` zu sehen.

### Gemessen am Gerät (2026-11-09)

| Prüfung | Ergebnis |
|---|---|
| Sendefirmware nach dem Start | 5900 MHz, Betriebsart normal, Senden gesperrt |
| Wechsel in den Testmodus | 5825 MHz, Senden frei, nach rund 2 s im Status |
| Rückweg | 5900 MHz, Senden gesperrt |
| `send` im Normalbetrieb | vom Werkzeug abgelehnt, mit Hinweis auf `mode txtest` |
| `send` im Testmodus | 39 Rahmen über die Luft, 0 Fehler, 21 vom `Toff` abgelehnt |
| Empfangsfirmware | wechselt ebenso auf 5825 MHz, meldet `canTransmit: false` |

## Messung B: die abgestrahlte Leistung über das Linkbudget

Ein kalibrierter Messempfänger fehlt dem Projekt, ein absoluter Bezug ist aber vorhanden: die über
die Luft **gemessene** Empfindlichkeit der eigenen Empfänger (`docs/rf-test.md`, Vergleichsmessung
2026-10-23). Damit gilt für einen bekannten Abstand

```
EIRP = RSSI + FSPL(d, f) − G_rx        mit FSPL = −27,56 + 20·log₁₀(d/m) + 20·log₁₀(f/MHz)
```

und, ohne auf ein kalibriertes RSSI angewiesen zu sein, über den Abstand, bei dem die Rahmenrate auf
50 % fällt:

```
EIRP = Empfindlichkeit + FSPL(d₅₀, f) − G_rx
```

Die zweite Form ist die belastbarere, die erste kommt mit wenigen Metern aus. Beide zusammen sind
die Querprüfung. Gerechnet und bewertet wird in `tools/rf-test/eirp.py`, geprüft gegen handrechenbare
Werte in `test_eirp.py` (13 Tests, darunter die 87,75 dB über 100 m aus [plan-senden.md](plan-senden.md)).

### Warum der Pi der Messempfänger ist

| Empfänger | 50 % bei | 10 MHz / OCB | taugt als |
|---|---|---|---|
| ESP32-C5 mit Platinenantenne | −91 dBm | ja | Messempfänger, braucht ein zweites Board |
| Pi mit AR9280 und Kyocera | **−75 dBm** | ja | Messempfänger, vorhanden |
| Laptop mit iwlwifi | – | **nein** | nur als Referenz**sender**, siehe unten |

Die −75 dBm sind die −91 dBm des ESP plus die gemessenen 16 dB Unterschied – und zwar für genau
diesen Aufbau mit den Kyocera-Antennen. Der um 16 dB unempfindlichere Empfänger ist hier ein
Vorteil: Die 50-%-Schwelle rückt von rund 150 m auf 41 bis 103 m, je nach wirklicher Sendeleistung.

**Die Laptop-Karte fällt als Empfänger aus.** `iw list` zeigt für iwlwifi keinen OCB-Modus und keine
5/10-MHz-Bandbreite; ein 10-MHz-OFDM-Rahmen ist damit nicht demodulierbar, und ohne Demodulation
gibt es kein RSSI. Senden *darf* sie auf 5825 MHz – die Regulierung erlaubt dort 22 dBm ohne
DFS und ohne Passive-Scan – und als Referenzsender für eine Substitutionsmessung mit dem HackRF
wäre sie brauchbar. Dagegen steht ihr unbekannter Antennengewinn samt Richtcharakteristik, der mit
±3 dB die ganze Messung dominieren würde. Deshalb bleibt sie die Reserve, nicht der Hauptweg.

### Was zu erwarten ist

Pegel am Pi, je nach wirklicher EIRP des ESP:

| EIRP | −40 dBm bei | −50 dBm bei | −60 dBm bei | 50-%-Schwelle |
|---|---|---|---|---|
| 0 dBm | 0,7 m | 2,3 m | 7,3 m | 41 m |
| 4 dBm (erwartet) | 1,2 m | 3,7 m | 11,6 m | 65 m |
| 8 dBm | 1,8 m | 5,8 m | 18,3 m | 103 m |

**Empfohlen sind 2 bis 5 m** mit freier Sichtlinie und Antennen auf gleicher Höhe. Darunter wird es
nicht genauer: Das Fernfeld beginnt bei 5825 MHz (λ = 5,1 cm) schon ab etwa 20 cm, aber Reflexionen
an Tisch und Wand verschieben den Pegel über kurze Strecken um mehrere dB. Der erwartete Wert liegt
bei rund 4 dBm EIRP – 2 dBm am Chip plus etwa 2 dBi Platinenantenne.

### Durchführung

```bash
ITS_PI_HOST=pedalfunk-xxxxxx.local tools/rf-test/eirp-measure.sh 3        # Abstand in Metern
```

Das Skript stellt `its0` am Pi auf 5825 MHz im OCB-Modus, schaltet den ESP in den TX-Testmodus,
lässt ihn CAMs senden, liest Paketzahl und Empfangspegel (`iw dev its0 station get`) und rechnet die
EIRP. Danach geht der Pi in jedem Fall in den Betrieb zurück und der ESP in den Normalbetrieb – auch
bei Abbruch.

Zwei Fallen, die das Skript selbst abfängt:

- **Die Rahmen müssen Non-QoS sein** (Frame Control `0x08`, nicht `0x88`). QoS-Data lehnt der
  Treiber des ESP ab, es ginge nichts über die Luft.
- **Die Station wird vorher am Pi gelöscht** (`iw station del`), sonst steht dort noch der Pegel
  einer früheren Messung und die Zahl wäre falsch, ohne falsch auszusehen.

### Bewertung gegen den Grenzwert

Das Gate aus [plan-senden.md](plan-senden.md) verlangt mindestens 10 dB Abstand zu 14 dBm (25 mW
EIRP, EN 300 440), also eine EIRP von höchstens 4 dBm. Das ist der **nominale** Wert, und so wird
auch bewertet.

Zusätzlich nennt das Werkzeug immer die obere Kante des Unsicherheitsbereichs, denn eine Reserve,
die nur im Mittel besteht, ist keine:

| gerechnete EIRP | Bewertung |
|---|---|
| −2 dBm | Gate bestanden, 16 dB Reserve, im schlechtesten Fall noch 11 dB |
| 4 dBm (erwartet) | Gate **nominal** bestanden, 10 dB Reserve – im schlechtesten Fall aber nur 5 dB |
| 4,5 dBm | durchgefallen, 9,5 dB |
| 12 dBm | über dem Grenzwert, im schlechtesten Fall um 3 dB. Nicht senden |

Die erwarteten 4 dBm liegen also genau auf der Kante: nominal bestanden, mit der Unsicherheit nicht
mehr. Wer die Reserve auch im schlechtesten Fall belegen will, braucht entweder eine kleinere EIRP –
der Treiber lässt ab 2 dBm am Chip nicht weiter herunter, es bliebe ein Dämpfungsglied – oder eine
genauere Messung, also eine kleinere Unsicherheit.

Die ±5 dB stecken in der RSSI-Skala des Empfängers (±3 dB), im Antennengewinn (±2 dB) und darin,
dass der Freiraum keiner ist. Für einen Konformitäts- oder CE-Nachweis bleibt es ohnehin beim
EMV-Labor; diese Messung belegt die Einhaltung für den Eigenbetrieb.

### Erster Versuch am 2026-11-09: der Empfang gilt, die Leistungsangabe nicht

Aufbau: ESP mit der Sendefirmware 0.6.0 im TX-Testmodus auf 5825 MHz, Pi mit AR9280 und Kyocera im
OCB-Modus auf derselben Frequenz, 10 MHz. 30 s mit 10 Rahmen/s.

| Größe | Wert |
|---|---|
| Gesendet (Zähler des ESP) | 195 |
| Empfangen (`rx_packets` am Pi) | **194** |
| Empfangspegel (`iw station get`) | −58 dBm |
| Abstand | **rund 10 cm** |

**Was damit belegt ist:** Die eigenen CAMs gehen über die Luft und werden von einem fremden,
unabhängigen Empfänger **dekodiert** – 194 von 195, und das ist eine Rahmenzahl am Netdev, keine
Energiemessung. Der Empfänger ist ein anderer Chip, ein anderer Treiber, ein anderer Rechner. Damit
ist die Funkseite von Stufe 6 erledigt, unabhängig von jeder Leistungsfrage.

**Was damit nicht belegt ist: die EIRP.** Bei 10 cm ist die Rechnung ungültig, und zwar aus zwei
Gründen gleichzeitig:

1. **Kein Fernfeld.** λ ist 5,15 cm, 10 cm sind knapp 2λ. Die Fraunhofer-Grenze 2·D²/λ liegt für
   die Kyocera-Stabantenne bei etwa 40 cm. Darunter ist die Richtcharakteristik nicht ausgebildet,
   der Antennengewinn von 5 dBi gilt nicht, und die Antennen koppeln direkt.
2. **Der Empfänger war übersteuert.** Bei den erwarteten 2 bis 4 dBm EIRP hätte der Pegel über
   10 cm bei etwa **−19 dBm** liegen müssen; ein WLAN-Frontend arbeitet linear bis rund −30 dBm.
   Gemessen wurden −58 dBm, es fehlen also 39 dB. Dass die Rahmen trotzdem ankamen, verrät den
   Fehler nicht – übersteuert dekodieren WLAN-Chips weiter.

**Der Widerspruch, der die Zahl erledigt:** Rechnet man die 10 cm ein, kommen −35 dBm EIRP heraus,
also 0,3 µW. Ein Sender mit 0,3 µW läge über 2 m bei −84 dBm – unter der Schwelle des Pi von
−75 dBm. Derselbe Aufbau hätte dann bei zwei Metern **nichts** mehr empfangen. Eine Messung, die
sich selbst widerspricht, ist keine.

Dazu kommt als weitere mögliche Ursache die Polarisation: Platinenantenne und Stabantenne orthogonal
zu halten kostet allein 20 bis 30 dB.

**Daraus sind zwei Prüfungen geworden**, in `eirp.py` als `plausibility()` und im Messskript vor dem
Senden: Abstände unter 1 m und Pegel über −30 dBm führen zu keiner Leistungsangabe, sondern zu einer
Begründung. Eine falsche Zahl ist schlimmer als keine – ihr ist nicht anzusehen, dass sie falsch ist.

**Die Wiederholung braucht:**

- **2 bis 5 m** mit freier Sichtlinie, Antennen auf gleicher Höhe und **gleicher Polarisation**
  (Stabantenne senkrecht, ESP-Platine so drehen, dass ihre Antenne ebenso steht).
- **Zwei verschiedene Abstände**, etwa 2 m und 4 m. Unterscheiden sich die gerechneten EIRP um mehr
  als die Messunsicherheit, stimmt am Aufbau etwas nicht; fallen sie zusammen, ist das Linkbudget
  selbst bestätigt und nicht nur eine Einzelmessung. Die Verdopplung muss genau 6,02 dB kosten.

### Messung bei 1,50 m (2026-11-09): Messung A bestanden, Messung B nicht belastbar

Derselbe Aufbau, nur mit ordentlichem Abstand, und zusätzlich mit zwei Leistungseinstellungen.

| Leistung am Chip | Empfangspegel am Pi | empfangen | gerechnete EIRP |
|---|---|---|---|
| 8 Viertel-dBm (2 dBm) | −85 dBm | 194 von 195 | −38,7 dBm |
| 32 Viertel-dBm (8 dBm) | −80 dBm | 182 von 194 | −33,7 dBm |

#### Messung A ist bestanden

**Die Leistungsstellung greift im 11p-Modus:** 6 dB mehr Einstellung bringen 5 dB mehr Pegel. Damit
ist das höchste offene Risiko aus [plan-senden.md](plan-senden.md) erledigt – dort stand, dass
`esp_wifi_set_max_tx_power()` im undokumentierten 11p-Modus unbelegt ist und die Monotonie das Gate
entscheidet. Sie ist belegt, und zwar mit echten Rahmen statt mit dem Testton.

Dass es 5 statt 6 dB sind, liegt innerhalb der Messunsicherheit; eine Kennlinie über den ganzen
Stellbereich ist das noch nicht, aber die Richtung stimmt und die Größenordnung auch.

#### Die Abstandsabhängigkeit stimmt ebenfalls

| | 10 cm | 150 cm | Differenz |
|---|---|---|---|
| gemessener Pegel | −58 dBm | −85 dBm | **27 dB** |
| erwartet nach FSPL | | | 23,5 dB |

3,5 dB Abweichung über eine 15-fache Entfernung: Der RSSI des Pi ist über diese Dynamik also
**linear**, und die Messung bei 10 cm war entgegen der ersten Vermutung nicht übersteuert. Ein
Kalibrierfehler wäre damit ein konstanter Offset, kein Skalenfehler.

#### Messung B trägt die Zahl trotzdem nicht

Beide Abstände ergeben dieselbe EIRP, rund **−37 dBm, also 0,2 µW**. Das Gate wäre damit mit 52 dB
Reserve bestanden – und genau das ist der Grund, der Zahl nicht zu glauben:

- Gegenüber den eingestellten 2 dBm fehlen **41 dB**. Eine Fehlanpassung der Platinenantenne an der
  Bandkante oder Kreuzpolarisation zur Stabantenne erklären einiges davon, aber kaum alles.
- **Der Selbstwiderspruch:** Aus −37 dBm folgt eine Reichweite von 0,5 m gegen den Pi. Gemessen
  wurde bei **1,5 m** mit 99,5 % Empfang. Die Rechnung widerspricht der Beobachtung um rund 20 dB.

Eine der Eingangsgrößen ist falsch, und es ist nicht die Linearität – die ist geprüft. In Frage
kommen der absolute Offset der RSSI-Skala des ath9k und die hinterlegte Empfindlichkeit von
−75 dBm, die keine Messung ist, sondern eine Ableitung (die −91 dBm des ESP plus die 16 dB
Unterschied aus der Vergleichsmessung). Dass der Pi bei gemeldeten −85 dBm noch 99,5 % der Rahmen
dekodiert, spricht dafür, dass eine von beiden Zahlen um etwa 20 dB daneben liegt.

#### Was aus der Messung dennoch folgt

**Die Reichweite ist nach unten abgeschätzt, nicht gerechnet.** Bei 1,5 m und der kleinsten
Sendeleistung kommen 99,5 % der Rahmen an, der Pegel liegt also noch deutlich über der Schwelle.
Nimmt man 10 dB Reserve an, reicht die Strecke bis etwa **5 m** – als Untergrenze, allein aus der
Beobachtung. Mehr ist ohne größeren Abstand nicht zu belegen.

**Offen bleibt die absolute EIRP.** Dafür braucht es eine Referenz, die das Projekt noch nicht hat:
einen zweiten ESP als Messempfänger, dessen RSSI-Skala über die eigene Vergleichsmessung besser
verankert ist, oder einen kalibrierten Messempfänger. Für den Eigenbetrieb im SRD-Band ist die
Richtung eindeutig – alles spricht für sehr kleine Leistungen, nicht für zu große –, aber als
belegte Zahl gilt sie nicht.

### Irrweg 2026-11-09, abends: „Der Moduswechsel landet auf 20 MHz" – stimmte nicht

> **Dieser Abschnitt hielt einen Fehlschluss fest und bleibt als Warnung stehen.** Der Schluss von
> „der ESP liest fremdes 20-MHz-WLAN mit" auf „er sendet 20 MHz breit" ist falsch: Sende- und
> Empfangspfad sind getrennt konfiguriert. Der Beleg stand die ganze Zeit in diesem Dokument – am
> Nachmittag empfing der Pi mit 10 MHz 194 von 195 Rahmen, während derselbe ESP nebenher fremdes
> WLAN mitlas. Der „Fix" rief `phy_11p_set(1, 0)` nach dem Kanalwechsel und schaltete damit das
> Senden ab, was in der Kconfig-Hilfe ausdrücklich steht. Er ist zurückgenommen.

#### Was beobachtet wurde

Nach dem Umbau auf die Laufzeit-Umschaltung (Firmware 0.6) sendete der ESP im TX-Testmodus
**20 MHz breit statt 10**. Der Pi hörte deshalb nichts, obwohl die ganze Kette darüber einwandfrei
lief: 1097 CAMs erzeugt, 1097 an den ESP, 1097 gesendet, 0 Fehler, 0 vom Router abgelehnt, 0 von
DCC verworfen.

**Verraten hat es ein Zähler, der mit dem Senden nichts zu tun hat:**

```
ESP: 8167 empfangen
ESP-Funk: 8167 gesehen, 0 gestört, 0 nicht Broadcast
Dekoder: 8167 Rahmen, 0 CAM … 8167 vom Router verworfen
```

Das sind nicht die eigenen Rahmen – davon gab es nur 1097 – und auch keine CAMs. Es ist fremder
WLAN-Broadcast, denn 5825 MHz ist Kanal 165 und damit ein regulärer WLAN-Kanal. Entscheidend ist
das **fehlerfrei**: Ein 802.11p-Empfänger mit 10 MHz kann 20-MHz-OFDM nicht sauber demodulieren.
Wer dort fremdes WLAN mitliest, läuft selbst auf 20 MHz.

#### Die Ursache: Reihenfolge

`switch_to_11p()` rief `phy_11p_set()` **vor** `esp_wifi_set_channel()`. Der Treiberaufruf richtet
den Kanal regulär ein und stellt die PHY dabei auf 20 MHz zurück – die 11p-Umschaltung davor war
damit wirkungslos.

Beim Umweg auf den ITS-Kanal fällt das nicht auf, weil dort `phy_change_channel()` **nach**
`esp_wifi_set_channel()` steht und die PHY danach umstimmt. Und beim Erststart auf 5825 fiel es
ebenfalls nicht auf – die Messungen vom Nachmittag liefen mit genau dieser Reihenfolge und wurden
vom Pi empfangen. Erst der **Wechsel** von 5900 auf 5825 nimmt im Treiber einen anderen Pfad, bei
dem die Rekonfiguration die 11p-Einstellung mitnimmt.

Der Fix ruft `phy_11p_set()` zusätzlich nach dem Kanalwechsel.

#### Die Probe

Der Empfangszähler misst die Bandbreite indirekt, und zwar ohne jedes Messgerät:

| „ESP: N empfangen" auf Kanal 165 | Bandbreite |
|---|---|
| steigt | 20 MHz – fremdes WLAN wird mitgelesen |
| steht | 10 MHz – 802.11p, wie gewollt |

Nach dem Fix steht der Zähler bei 0. **Für jede künftige Änderung an `switch_to_11p()` ist das der
schnellste Test**, den es gibt: Kein HackRF, kein zweites Gerät, ein Blick in die Diagnose.

## Der 11p-Pfad sendet nicht mehr (2026-11-14 bis 2026-12-06)

Am Abend des 2026-11-09 ging nichts mehr über die Luft, mit derselben Firmware, die nachmittags
gesendet hatte. Dieser Abschnitt grenzt das ein. Ergebnis vorweg: **Mit `phy_11p_set(1, …)` meldet
der Treiber jeden Rahmen als gesendet, und es kommt nirgends HF heraus. Ohne 11p sendet derselbe
ESP auf demselben Kanal einwandfrei.** Warum es am 9. nachmittags ging, ist ungeklärt.

### Zuerst die Hardware: der Träger ist da

Trägertest über die PHY (`tools/rf-test/traeger_messen.py`, Auswertung `traeger_auswerten.py`;
beide lagen vorher nur im Scratchpad und sind jetzt im Projekt):

| Abschnitt | Träger über Stille |
|---|---|
| 2437 MHz, Positivkontrolle | 65,1 dB |
| 5825 MHz, Kanal 165 | **64,7 dB** |
| 5825 MHz, Handkette | 28,4 dB |

Das ist der beste Wert, der je auf 5825 gemessen wurde – besser als am 9. nachmittags (59,1 dB) und
weit über den 46 dB vom Abend. Sendezweig, Antenne und Kopplung zum HackRF sind in Ordnung.

### Der Treiber lehnt nichts ab

Firmware 0.6.1 meldet den ersten und letzten `esp_err_t` von `esp_wifi_80211_tx()` im Status
(eigener Block `USB_STATUS_SEND_ERROR_SIZE` hinter der Betriebsart, `esp_tx.py status` zeigt ihn im
Klartext). In allen Läufen unten: **0 Fehler, Code `0x0000`.** Ein erster Lauf hatte 107 Fehler
gezählt; das ließ sich nicht wiederholen. Ablehnungen wegen `Toff` bei 10 Rahmen/s sind die eigene
Grenzprüfung (100 ms, Jitter genügt), deshalb liefen die Messungen mit 8 Rahmen/s.

### Die Eingrenzung

Alle Läufe: 240 Non-QoS-Rahmen (`build/rf-test/cyclist-nonqos.pcap`, Frame Control `0x08`) in 30 s,
HackRF neben dem ESP, 10 s Mitschnitt auf 5825 MHz mit 20 MS/s, Auswertung über Zeitspitze und
Max-Hold wie im Abschnitt zum Befund vom 9. November.

| Variante | Treiber | HackRF |
|---|---|---|
| 0.6.1, 11p, `PHY_11P_ARG` 0 | 240 OK | 0 Bursts, 0,6 dB |
| 0.6.1, 11p, `PHY_11P_ARG` 1, 2, 3 | je 240 OK | je 0 Bursts |
| 0.6.1, 11p, beide Frequenzen 5825 (`phy_change_channel` läuft nie) | 240 OK | 0 Bursts |
| dieselbe nach Stromlos-Machen (Kabel gezogen) | 240 OK | 0 Bursts |
| dieselbe nach Löschen der NVS-Partition (volle RF-Kalibrierung) | 240 OK | 0 Bursts |
| dieselbe mit LNA 40, VGA 50 | 480 OK | kein Takt, ein Ausreißer |
| 0.6.1, 11p, **ganzes Band** 5730–5930 MHz in 20-MHz-Fenstern | 760 OK | **nirgends** etwas |
| Trägertest, dann ohne Stromunterbrechung 0.6.1 (Reihenfolge vom 9.11.) | 240 OK | 0 Bursts |
| **Binary vom 9.11. 19:58** (`dist/…-tx-5825-plainch`, 0.5.0) mit `esp_tx.py` aus `c747363` | 240 OK | **0 Bursts** |
| **0.6.1 ohne 11p** (`FIRMWARE_TX_NO_11P=1`), 20-MHz-WLAN auf Kanal 165 | 240 OK | **80 Bursts, 26,4 dB** |

Die letzte Zeile ist die Positivkontrolle im selben Aufbau: Abstände genau 125 ms (die eingestellten
8 Rahmen/s), Max-Hold über ±8 MHz, also 20 MHz breit. Ein 10-MHz-Rahmen gleichen Inhalts dauert
doppelt so lange und wäre leichter zu fassen. Die Messmethode übersieht also nichts, was abgestrahlt
wird.

Ausgeschlossen sind damit: QoS-Header, Ablehnung durch den Treiber, der zweite Parameter von
`phy_11p_set`, ein Nachwirken von `phy_change_channel`, eine Ablage auf eine andere Frequenz im
Band, ein PHY-Zustand, der einen Soft-Reset überlebt, gespeicherte Kalibrierdaten, die Reihenfolge
mit dem Trägertest davor – und **Änderungen am Code**: Zwischen 0.6.0, mit der der Pi 194 von 195
empfing, und 0.6.1 hat sich in `radio.c` nur ein Kommentar geändert, und das Binary vom 9.11.
verhält sich heute genauso stumm.

### Zweiter Kanal und Gegenprobe mit gqrx (2026-11-15)

**Kanal 169 (5845 MHz)**, der zweite reguläre Kanal innerhalb der Sendesperre 5820–5850 MHz, zeigt
dasselbe Bild:

| Kanal | ohne 11p (20 MHz) | mit 11p |
|---|---|---|
| 165 / 5825 MHz | 80 Bursts, 26,4 dB | 0 Bursts |
| 169 / 5845 MHz | 80 Bursts, 27,9 dB | 0 Bursts |

Der Treiber meldet in allen vier Fällen 240 gesendet und 0 Fehler. Die Regulatory Domain lässt beide
Kanäle zum Senden zu, das belegt die 20-MHz-Spalte; am Kanal liegt es nicht. Die Rahmen tragen als
Quelle eine lokal verwaltete Adresse (`02:00:50:7d:3f:fc`), nicht die MAC des Boards – ein MAC-Filter
im Treiber scheidet trotzdem aus, weil genau diese Rahmen mit 20 MHz abgestrahlt werden.

**Gegenprobe ohne die eigenen Werkzeuge:** Der Projektinhaber hat mit gqrx am selben HackRF selbst
nachgesehen, je 20 Minuten Dauerversand mit knapp 9 Rahmen/s auf 5825 MHz. Die 20-MHz-Rahmen sind
sichtbar, die 11p-Rahmen nicht. Damit ist ausgeschlossen, dass die eigene Auswertung der
Mitschnitte (Zeitspitze und Max-Hold) den Befund erzeugt.

Zwei Fallen dabei: **Die AGC in gqrx übersteuert die manuellen Verstärkungen** – mit ihr war auch die
20-MHz-Variante nicht zu sehen. Und gqrx rechnet pro Bild nur eine FFT über einen kurzen Ausschnitt
(bei 8192 Punkten und 20 MS/s 0,4 ms, bei 60 fps gut 2 % der Zeit); Bursts von 0,3 ms mit 0,3 %
Tastverhältnis fallen größtenteils zwischen zwei FFTs. Peak Hold und eine hohe FFT-Rate helfen; für
einen lückenlosen Blick ist eine IQ-Aufnahme in inspectrum das bessere Werkzeug.

### Software-Ursachen, die außerdem ausscheiden (2026-11-15)

**ESP-IDF-Version.** `docker-compose.yml` zieht das Image über den Digest
(`espressif/idf:v6.1@sha256:81893c71…`), ein anderes nähme Docker nicht an; lokal liegt es seit
2026-11-08 22:27 UTC, also schon vor dem erfolgreichen Nachmittag. Entscheidend ist aber: Das
Binary vom 9.11. bleibt heute stumm, und `libphy` und `libnet80211` sind statisch hineingelinkt.
Kein Neubau, keine Toolchain kann daran etwas ändern.

**Ländertabelle und PHY-Init-Daten.** Der Treiber führt eine Ländertabelle (geschlossen in
`libnet80211`, gesetzt mit `esp_wifi_set_country()`), die PHY eine Tabelle der Höchstleistung je
Datenrate (`components/esp_phy/esp32c5/phy_init_data.c`, für den C5 14 bis 20 dBm). Bandbreiten kennt
keine von beiden; 10 MHz gibt es in der öffentlichen API gar nicht. `radio_tx.c` setzt bewusst `01`
mit `WIFI_COUNTRY_POLICY_MANUAL` und eigener Bitmaske – das liegt im RAM und wird bei jedem Start neu
gesetzt, das Binary vom 9.11. tut genau dasselbe, und die 20-MHz-Rahmen gehen damit raus. Die
länderabhängigen PHY-Tabellen (`ESP_PHY_MULTIPLE_INIT_DATA_BIN`) brauchen
`ESP_PHY_INIT_DATA_IN_PARTITION`; beides ist aus, die Tabelle steckt im Binary.

**WLAN-Einstellungen im NVS.** Der Treiber kann Modus, Protokoll, Bandbreite und Land im NVS
(`nvs.net80211`) ablegen und lädt sie in `esp_wifi_init()`. Unsere Firmware setzt seit dem ersten
Commit (2026-10-20) `WIFI_STORAGE_RAM`, alle Bandaufrufe kommen danach. Keine Firmware des Projekts
hat dort etwas abgelegt, und das NVS ist ohnehin gelöscht.

**Reihenfolge der Firmwares.** Die ganze Kette vom 9.11. 19:09 bis 19:58 aus `dist/` in der
damaligen Reihenfolge eingespielt, ohne Stromunterbrechung: Trägertest (vollständig), Sweep,
`chanfreq`, `txcal-perframe`, `txcal`, `consoleusb-txcal`, dann die beiden Binaries, die damals
gesendet haben – gemessen mit `esp_tx.py` aus `c747363`:

| Firmware | 9.11. | 15.11. |
|---|---|---|
| `tx-5825-txcal-plainch` (19:51) | 217 gesendet, 30 Bursts | 88 gesendet, **152 Fehler**, 0 Bursts |
| `tx-5825-plainch` (19:58) | 227 gesendet, 32 Bursts | 240 gesendet, 0 Fehler, 0 eigene Bursts |

Im letzten Lauf lagen zwei Bursts mit 18 bis 20 dB im Mitschnitt, 0,5 ms lang, 7 s auseinander und
**20 MHz breit** – fremdes WLAN auf Kanal 165, nicht unsere 10-MHz-Rahmen im 125-ms-Takt.

Auffällig bleiben die Treiberfehler der `txcal`-Variante: 86 im ersten Lauf am 9.11., 107 am
14.11., 152 heute. Den Code meldet erst 0.6.1, und dort traten sie bisher nicht auf.

Dass das IDF-Image zwischendurch mehrfach lokal gelöscht und neu gezogen wurde, ändert daran nichts:
Ein Digest bezeichnet unveränderlichen Inhalt, ein neuer Pull liefert dieselben Bytes, auch wenn
Espressif den Tag `v6.1` neu belegt. Der Digest steht so seit dem ersten Firmware-Commit `f1446a5`
(2026-10-20); beide Binaries melden im App-Descriptor „ESP-IDF: v6.1“.

### Der Zustand am Chip scheidet aus (2026-12-06)

Außer dem Flash behält der Chip über einen Stromlos-Zyklus nur seine eFuses; RTC-Speicher und
Register sind mit dem Kabelziehen erledigt, das ROM ist fest.

**eFuses** (`espefuse summary`, nur lesend): gebrannt sind nur Werkskalibrierung, MAC
`10:bd:a3:f0:d6:78`, Chip-Revision v1.2, `PA_TRIM_VERSION` 1 und `XTAL_48M_SEL` – der Chip läuft
per eFuse fest mit **48-MHz-Quarz**. Keine Sperrbits (`WR_DIS` 0), kein Secure Boot, keine Keys,
`BLOCK_USR_DATA` und `BLOCK_SYS_DATA2` leer, `PKG_VERSION` 0. Eine eFuse für die
Regulierungsdomäne gibt es beim C5 nicht; die Ländertabelle liegt nur in Software, und 20 MHz auf
5825 MHz strahlt ja ab. Reservierte Bits zeigt nur `espefuse dump`; als Ursache taugten sie
ohnehin nicht, denn am 9.11. lief derselbe Chip mit denselben Fuses.

**Flash komplett gelöscht** (`esptool erase-flash`, also auch Bootloader, Partitionstabelle,
otadata, `phy_init`), danach 0.6.1 frisch geschrieben, volle Kalibrierung beim ersten Start:

| Lauf (5825 MHz, 240 Rahmen, 8/s) | Treiber | HackRF |
|---|---|---|
| 0.6.1 mit 11p | 240 gesendet, 0 Fehler | 0 Bursts, Spitze 1,0 dB |
| gleich danach `rx5825-tx-5825-no11p` | 240 gesendet, 0 Fehler | 80 Bursts, 20,2 dB, 125 ms, ±8 MHz |

Damit ist jeder dauerhafte Zustand am Chip ausgeschlossen. esptool lief dabei aus einem venv
(v5.7.0), weil das IDF-Image gerade nicht lokal lag; für Löschen und Schreiben ist das gleichwertig.

### War der 9. November echt?

Die Frage liegt nahe, wenn nichts davon mehr reproduzierbar ist. Die HackRF-Bursts allein wären ein
schwacher Beleg; getragen wird der Befund vom Pi:

- Der Pi lief als **10-MHz-OCB** (`deploy/scripts/its-ocb-setup`: `ocb join … 10MHZ`). Ein ath9k bei
  halbem Takt dekodiert keine 20-MHz-OFDM-Rahmen, ein Stationseintrag entsteht nur aus dekodierten
  Rahmen – der Sender war also ein 10-MHz-Sender.
- `eirp-measure.sh` löscht den Stationseintrag der Absender-MAC `02:00:50:7d:3f:fc` vorher und fragt
  danach genau diese ab. Die Adresse ist lokal verwaltet und steht nur in unserem pcap.
- Die Zahlen passten zu dem, was der ESP gesendet hatte (194/195, 182/194), und der Pegel folgte
  dem Leistungssteller (6 dB eingestellt, 5 dB gemessen).
- Der HackRF passt dazu: ±4 MHz breit (die 20-MHz-Rahmen heute ±8 MHz), Abstände als Vielfache von
  `Toff`, Stillefenster leer.

Ein fremder 10-MHz-OCB-Sender auf 5825 MHz mit unserer Zufalls-MAC, unserer Rahmenzahl und unserem
Leistungsverlauf ist nicht ernsthaft denkbar. Es fehlt nur der dekodierte Inhalt (CAM, stationID).
Die rund 20 dB zu niedrige EIRP vom selben Nachmittag spricht eher dafür, dass der 11p-Zweig damals
schon schwach sendete, als dafür, dass er nie lief.

### Die MAC meldet „gesendet“, und es kommt nichts (2026-12-06, Firmware 0.6.2)

`esp_wifi_80211_tx()` gibt mit `ESP_OK` nur zurück, dass der Rahmen in der Warteschlange liegt. Ob
die MAC ihn je gesendet hat, sagt erst der Rückruf `esp_wifi_register_80211_tx_cb()`. Firmware
0.6.2 zählt ihn und hängt die beiden Zähler als eigenen Block hinter die Sendefehler
(`USB_STATUS_TX_DONE_SIZE`, in `esp_tx.py` als `txDone`).

Alle Läufe mit 11p auf 5825 MHz, 240 Rahmen, 8/s, HackRF wie oben:

| Variante | Rückruf gesendet / gescheitert | HackRF |
|---|---|---|
| Broadcast, 2 dBm (Standard) | 240 / 0 | 0 Bursts, 0,7 dB |
| Broadcast, 8 dBm (`FIRMWARE_TX_POWER_QDBM=32`) | 240 / 0 | 0 Bursts, 0,7 dB |
| Unicast an `02:11:22:33:44:55`, BSSID Wildcard | 0 / 240 | 0 Bursts |
| Unicast, BSSID gleich Ziel | 0 / 240 | 0 Bursts |
| Absender = echte MAC des ESP (`10:bd:a3:f0:d6:78`) | 240 / 0 | 0 Bursts |
| feste Rate 6, 12, 24, 54 Mbit/s (`FIRMWARE_TX_RATE_MBIT`) | je 240 / 0 | je 0 Bursts |
| HackRF 12 MHz neben der Kanalmitte (5837 MHz), obere Kanalkante ausgewertet | – | 0 Bursts |

Der Rückruf unterscheidet wirklich: Bei Unicast meldet er „gescheitert“ (kein ACK), bei Broadcast
„gesendet“. **Die MAC arbeitet die Rahmen also ab, und im 11p-Zustand gibt die PHY trotzdem nichts
auf den PA** – unabhängig von Leistung, Ziel, BSSID, Absender und Rate. Das LO-Leck des HackRF auf
Kanalmitte ist als Störer des Kanalzugriffs unwahrscheinlich.

Zur Rate: Vor `esp_wifi_start()` lehnt der Treiber `esp_wifi_config_80211_tx()` mit `ESP_FAIL` ab,
obwohl der Kopf der IDF genau diese Stelle vorschreibt; danach nimmt er sie an. Ob die Rate auf
der Luft wirkt, ist nicht belegt – es wird ja nichts abgestrahlt, und eine Gegenprobe ohne 11p
steht aus.

### Das Dreieck ESP, Pi, HackRF (2026-12-06)

Mit dem Pi als zweitem Empfänger, alle Antennen höchstens 2 cm auseinander, 5825 MHz:

| Strecke | Signal | Ergebnis |
|---|---|---|
| HackRF → ESP | 10 MHz (`srd-send.sh frames`, TX-VGA 40) | 924 Rahmen in 5 s, −75 dBm |
| HackRF → Pi | 10 MHz, TX-VGA 40 | 550 Pakete in 3 s, −83 dBm |
| HackRF → Pi | 10 MHz, TX-VGA 10 und 25 | 0 Pakete |
| ESP → Pi | 20 MHz (ohne 11p), Pi auf `ocb join 5825 20MHZ` | 159 von 160, −70 dBm |
| ESP → Pi | 20 MHz, Pi auf 10 MHz (Kreuzprobe) | 0 Pakete |
| ESP → HackRF | 20 MHz | 80 Bursts, 20 dB |
| **ESP → Pi** | **11p**, Pi auf 10 MHz, zwei Läufe | **0 Pakete, kein Stationseintrag, 0 PHY-Fehler** |

Damit sagen zwei unabhängige Empfänger dasselbe, und beide hören nachweislich den jeweils anderen
Sender. `iw dev its0 info` meldet nach `its-ocb-setup` „width: 10 MHz“, und in diesem Modus
empfängt der Pi keine 20-MHz-Rahmen – der Empfang vom 9.11. war also echter 10-MHz-Empfang.

Der HackRF sendet bei 5,8 GHz sehr leise: Bei 15 cm Abstand hörte der Pi ihn gar nicht, erst bei
2 cm und voller Verstärkung mit −83 dBm. Eine Positivkontrolle HackRF → Pi braucht diese Nähe.

### Der Kalibrier-Debugmodus schaltet den Sender nicht frei (2026-12-06)

Der erste Erfolg am 9.11. kam direkt nach der Firmware mit `phy_txcal_debuge_mode_new()`, und der
damalige „Kontrollversuch ohne den Aufruf“ wurde ohne Stromunterbrechung darübergeflasht – ein
Chip-Reset, den analoger Zustand überleben kann. Der Schluss „ohne den Aufruf sendet es genauso“
weiter oben trägt deshalb nicht. Geprüft mit 0.6.2:

| Lauf (11p, 240 Rahmen geschickt) | angenommen | abgelehnt | Rückruf gesendet / gescheitert | HackRF |
|---|---|---|---|---|
| mit Debugmodus (`FIRMWARE_TX_TXCAL=1`), drei Läufe | 79–87 | 153–161 (`ESP_ERR_NO_MEM`) | 0 / 55–80 | 0 Bursts |
| normale 0.6.2 direkt danach, ohne Stromunterbrechung | 97 | 143 | 17 / 49 | 0 Bursts |
| Debugmodus mit direkter Kanalroute (`txcal-plainch`), zwei Läufe | 0 | 0 | 0 / 0 | 0 Bursts |
| normale 0.6.2 direkt danach | 159 | 81 | 107 / 27 | 0 Bursts |

Der Debugmodus nimmt der MAC den Sendeweg: nichts wird als gesendet gemeldet, die Warteschlange
läuft voll. Das erklärt die Fehlerhäufungen der `txcal`-Varianten (86, 107, 152). Ein Rest davon
macht die normale Firmware nicht sendefähig. `txcal-plainch` kommt mit dem heutigen Code gar nicht
in den Sendezustand (stumm verworfen), die Kombination vom 9.11. ist so nicht nachgestellt. Dass
ein Zustand aus den rund 40 Diagnose-Firmwares jenes Tages mitgespielt hat, bleibt möglich.

**Nebenbefund, nicht weiter verfolgt:** Seit die Antennen und die USB-Kabel von Pi und HackRF dicht
am ESP liegen, stolpert auch die normale Firmware im 11p-Modus (`ESP_ERR_NO_MEM`, gescheiterte
Rückrufe, sprunghaft). Vorher waren es stets 240 von 240. Der Kanalzugriff reagiert im 11p-Modus
offenbar auf die Umgebung; „Rückruf gesendet“ ist kein Beweis für abgestrahlte HF.

### Stolperfallen dabei

- **Die 0.5 verwirft stumm.** Scheitert ihr Sendestart, bleibt `ready` false, und Rahmen
  verschwinden ohne jeden Zähler (0 gesendet, 0 Fehler, 0 abgelehnt). Zwei Läufe mit dem alten
  Binary waren deshalb ungültig. Mit dem heutigen `esp_tx.py` kommt bei der 0.5 außerdem die
  Freigabe nicht an (`rejectedDisabled` 300); mit dem Werkzeug aus `c747363` schon.
- **Der erste Moduswechsel nach einem Kaltstart griff einmal nicht** – 0 gesendet, keine Ablehnung.
  Ein zweiter `mode txtest` half. Nicht weiter untersucht.
- **Auf 5825 MHz ist gelegentlich fremder Verkehr.** In einem Lauf ohne einen einzigen gesendeten
  Rahmen sah der HackRF einen Burst mit 14,9 dB und über ±7 MHz erhöhte Energie. Für die
  Negativbefunde oben spielt das keine Rolle, für künftige Positivbefunde schon: Sie brauchen den
  `Toff`-Takt als Signatur, nicht bloß Energie.
- **Die AX210 im Laptop taugt nicht als Gegenempfänger.** `iwlwifi` kennt weder 10-MHz-Kanäle noch
  OCB, und `iw survey dump` liefert keine Kanalbelegung.

### Was offen bleibt

Am 9. November nachmittags ist das Senden mit 11p durch zwei unabhängige Empfänger belegt. Wenn das
gleiche Binary heute nicht mehr abstrahlt – auch nach der Kette von damals und nach komplett
gelöschtem Flash –, hat sich etwas außerhalb von Firmware, IDF, NVS, eFuses und Konfiguration
geändert.
Kandidaten, keiner belegt:

- **Das Board selbst** – Exemplar, Antenne, Stromversorgung. Am Abend des 9.11. fiel auch der Träger
  um 13 bis 20 dB ab; heute steht er dagegen besser als je zuvor, und 20 MHz sendet einwandfrei. Ein
  klassischer Defekt im HF-Pfad ist damit unwahrscheinlich; übrig bleibt etwas, das nur der 11p-Zweig
  braucht (Basisband und Takt auf halber Rate).
- **Ein Schwelleneffekt im 11p-Zweig** (Temperatur, Versorgung). Die EIRP-Rechnung vom 9.11. kam auf
  rund 20 dB weniger als erwartet – der Zweig lief womöglich schon damals am Rand.

Seit 2026-12-06 steht außerdem fest: Die MAC führt die Rahmen als gesendet, der Fehler liegt
dahinter, in der PHY im 11p-Zustand.

Der schnellste Trenner ist ein **zweites ESP32-C5-Board** mit demselben Binary im selben Aufbau.
Daneben lohnt die Frage an OpenTrafficMap bzw. GLT26, woher `phy_11p_set` stammt und ob dort je ein
C5 mit 11p **gesendet** hat oder nur empfangen – und ob mit 40- oder 48-MHz-Quarz; unser Chip hat
48 MHz per eFuse fest gewählt. Ist es nur Empfang, war der 9. November womöglich ein
undokumentierter Zustand, und für den Sendepfad fehlen weitere PHY-Aufrufe.

