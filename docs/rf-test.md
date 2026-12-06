# Labortest der Funkkarte

Unterwegs lässt sich nicht sagen, ob nichts empfangen wurde, weil nichts gesendet hat oder weil der Empfänger taub
ist. Der Labortest beantwortet das am Schreibtisch: Ein HackRF One sendet selbst erzeugte 802.11p-Rahmen per Kabel
in einen Antennenanschluss des Pi, der Pi zählt, was ankommt. So lassen sich Karte, Treiber und OCB-Empfang prüfen,
eine neue Karte oder Antenne einordnen und die Empfindlichkeit messen. Mit echten Rahmen, die ein entfernter Empfänger
per MQTT liefert, lässt sich zusätzlich prüfen, ob its-rx sie bis zur Nachricht dekodiert. Im SRD-Band geht das
auch über die Luft, etwa um Antennen zu vergleichen (siehe [Über die Luft](#über-die-luft-im-srd-band-pi)).

## Aufbau

- **HackRF One** am Rechner (USB), `hackrf_transfer` installiert
- **SMA-Kabel Stecker/Stecker** (oder Adapter) vom HackRF an eine SMA-Buchse des Pi, also an Port 1 (Kette 0)
  oder Port 2 (Kette 1). Am anderen Port darf eine Antenne bleiben. Mit `--air` statt Kabel eine Antenne für
  5,8 GHz am HackRF.
- auf dem Rechner `python3` mit numpy, `tshark`, SSH-Zugang zum Pi als root (`build/ssh/known_hosts` wie beim Playbook)
- nur für echte Rahmen: Docker mit dem Image der MQTT-Brücke (`docker compose --profile sim-mqtt build mqtt-bridge`),
  `.env` mit `ITS_MQTT_*` und `build/mqtt/password` wie in [mqtt-bridge.md](mqtt-bridge.md)

**Pegel:** Am Kabel sendet das Werkzeug ohne Verstärker (`-a 0`) und mit höchstens 40 dB TX-VGA. Bei 5,9 GHz kommen
damit grob −55 dBm oder weniger an der Karte an. Dämpfungsglieder braucht es nicht, der Pegel wird über die TX-VGA
eingestellt.

**Ohne `--air` nur am Kabel:** Der HackRF sendet auf der eingestellten Frequenz, auch auf 5,9 GHz. Deshalb ohne
`--air` nie eine Antenne an den HackRF schrauben. Mit Kabel und diesen Pegeln (Nanowatt) strahlt praktisch nichts ab. Der Pi sendet bei keinem
der Tests (das Werkzeug zeigt den TX-Zähler von its0 an).

## Aufruf

```bash
export ITS_PI_HOST=pedalfunk-<mac>.local      # ITS_PI_ADDRESS=<ip> zusätzlich, falls mDNS nicht auflöst

tools/rf-test/rf-test.sh monitor 5900 10 24   # Monitor auf 5900 MHz, 10 MHz breit, TX-VGA 24 dB, 10 s
tools/rf-test/rf-test.sh ocb 30               # Betriebsweg: its0 bleibt im OCB-Modus

tools/rf-test/rf-test.sh capture-mqtt 120     # 2 min echte Rahmen per MQTT -> build/rf-test/mqtt-<zeit>.pcap
tools/rf-test/rf-test.sh replay build/rf-test/mqtt-<zeit>.pcap 30   # einmal senden, its-rx vorher/nachher
```

| Modus | Was passiert | Ergebnis |
|---|---|---|
| `monitor <MHz> <10\|20> <tx-vga> [s]` | its-rx und its-record anhalten, frisches `mon0` mit `fcsfail` auf der Frequenz, mitschneiden, danach OCB wiederherstellen | Rahmen mit gültiger und falscher FCS, Pegel je Kette, Datenrate |
| `ocb <tx-vga> [s]` | nichts umstellen, auf Frequenz von its0 senden | empfangene Pakete an its0, Pegel je Kette |
| `capture-mqtt [s]` | echte 802.11-Rahmen vom MQTT-Topic mitschneiden, nur lesend | pcap (802.11) unter `build/rf-test/` |
| `replay <pcap> <tx-vga> [qpsk\|bpsk]` | die Rahmen je einmal auf der Frequenz von its0 senden, its-rx-Statistik vorher und nachher | Erwartung je BTP-Port gegen angekommen und dekodiert |

Gesendet werden 50 Rahmen je Durchlauf (BPSK, Coderate ½: 3 Mbit/s bei 10 MHz, 6 Mbit/s bei 20 MHz), in Schleife
für die angegebene Dauer, rund 187 Rahmen pro Sekunde bei 10 MHz. Absender ist `02:00:00:00:be:ef`. Die Rahmen sehen
aus wie ITS-G5 (Broadcast, Wildcard-BSSID, EtherType 0x8947, echte CAM als Nutzlast). its-rx zählt sie unter
„vom Router verworfen“, weil der GeoNetworking-Kopf fehlt.

Alles landet in `build/rf-test/<zeit>-<test>/` (`summary.txt`, `rx.pcap`, Logs). Das erzeugte Signal liegt als
`build/rf-test/gen-<breite>mhz-bpsk.iq` daneben und wird wiederverwendet.

## Echte Rahmen: Mitschnitt und Replay

`capture-mqtt` abonniert genau das Topic aus `.env` (ohne Wildcards, es wird nichts veröffentlicht) und schreibt die
rohen 802.11-Rahmen als pcap. **Der Mitschnitt enthält Daten fremder Stationen** (Kennungen, Positionen, bei
Fahrzeugen deren Weg) und gehört nur nach `build/`, nie ins Git.

`replay` moduliert jeden Rahmen bitgleich, ergänzt die FCS und sendet die Datei **einmal** mit 6 Mbit/s (QPSK ½, wie
ITS-G5 im Normalfall). Eine Schleife wäre sinnlos: Die Duplikaterkennung des GN-Routers verwirft Wiederholungen. Der
Pi bleibt im normalen Betrieb, gezählt wird an its0 und in der Statistik von its-rx (WebSocket, wie die Anzeige).

Die Auswertung rechnet die Erwartung aus dem pcap vor:

| Spalte | Bedeutung |
|---|---|
| eindeutig | Nachrichten mit eigener GN-Quelle und Sequenznummer (CAMs haben keine und zählen immer) |
| Wiederh. | gleiche Quelle und Sequenznummer noch einmal, zum Beispiel weil der entfernte Empfänger sie doppelt gehört hat – verwirft der GN-Router |
| an Port | was its-rx auf dem BTP-Port bekommen hat |
| dekodiert | erfolgreich dekodierte CAM, DENM, MAPEM, SPATEM |
| ohne BTP | vor allem GN-Beacons, die verarbeitet der Router selbst |

Stimmen „eindeutig“ und „dekodiert“ bis auf die wenigen unterwegs verlorenen Rahmen überein, läuft der ganze Weg:
Frontend, ath9k, OCB, GeoNetworking, BTP, Dekoder. GeoBroadcasts kommen auch an, wenn ihr Zielgebiet weit weg liegt,
weil its-rx sie als reiner Empfänger immer hochreicht.

## Deutung

- **Frequenz gegen Bandbreite trennen:** `monitor 5180 20`, `monitor 5900 20`, `monitor 5180 10`,
  `monitor 5900 10`. Fällt nur 5,9 GHz aus, liegt es am Frontend der Karte. Fällt nur 10 MHz aus, liegt es an der
  Demodulation bei halber Rate.
- **Empfindlichkeit:** die TX-VGA in Schritten senken, bis die Rahmen ausbleiben. Interessant ist der Pegel, den
  die Karte an der Schwelle anzeigt, und wie viel TX-VGA es an verschiedenen Frequenzen braucht.
- **Rahmen ab einer Stelle bis zum Ende kaputt** (gültiger Anfang, danach Müll): fehlende Samples im Sendestrom,
  nicht der Empfänger. Siehe Fallstricke.

## Fallstricke

- **20 MS/s über USB:** Bei 20 MHz verliert der HackRF Samples, je nach Rechner ein Drittel der Rahmen und mehr.
  20-MHz-Tests taugen deshalb nur als Ja/Nein. Bei 10 MHz (10 MS/s) läuft der Strom sauber.
- **Kein umgewandeltes its0 als Monitor:** Wird its0 aus OCB in den Monitor-Modus geschaltet, verwirft mac80211
  (6.18) alle Rahmen, weil im Interface noch die OCB-Frequenz steht. Das Werkzeug legt deshalb ein eigenes `mon0` an.
- **Die Pegelanzeige ist keine Messung:** ath9k rechnet mit einem festen Rauschpegel von −95 dBm. Für Vergleiche
  am selben Aufbau taugt sie, als absoluter Wert nur grob.
- **Ausgangsleistung des HackRF fällt mit der Frequenz:** Gleiche TX-VGA heißt bei 5,9 GHz weniger Pegel als bei
  5,2 GHz. Ein Unterschied in der nötigen TX-VGA verteilt sich also auf HackRF und Karte und lässt sich mit einem
  einzelnen HackRF nicht aufteilen.

## Referenz: AR9280 (Fujitsu `10cf:147c`), Kernel 6.18.53-its3, HackRF an Port 2 (2026-10-18)

| Test | Ergebnis |
|---|---|
| `monitor 5900 10 26` | 1493 von ~1495 Rahmen, keine FCS-Fehler, −88 dBm |
| `ocb 30` | 1492 von ~1495 Rahmen über its0, −81 dBm |
| Schwelle bei 5900 MHz, 10 MHz | zwischen TX-VGA 24 (99 %) und 20 (8 %), angezeigt −89 bis −91 dBm |
| Schwelle bei 5180 MHz, 10 MHz | zwischen TX-VGA 14 (96 %) und 10 (6 %), angezeigt −90 bis −92 dBm |
| Port 1, Port 2 offen, `ocb`: beide Ketten gegen nur Kette 0 | 50-%-Schwelle bei TX-VGA ~24,5 bzw. ~22,7; bei TX-VGA 24 kamen 33–45 % bzw. 94–96 % an. Nur Kette 0 ist rund 2 dB empfindlicher |
| `replay` 2 min MQTT (2 Ampelanlagen), QPSK, TX-VGA 30 | 2155 von 2157 Rahmen an its0; 1636 SPATEM und 217 MAPEM dekodiert, also alle 1638 bzw. 217 eindeutigen bis auf die 2 verlorenen; 0 nicht dekodierbar, 0 verworfen |

**Nur eine Antenne:** an Port 1 (Kette 0) anschließen und die offene Kette 1 abschalten, im Playbook mit
`its_pi_ocb_rx_chainmask: 1` (setzt `ITS_RX_CHAINMASK` für `its-ocb-setup`). Die offene Kette liefert nur Rauschen
und Leckage vom Pi und kostet bei der Paketerkennung rund 2 dB. Kette 1 allein geht bei der AR9280 nicht.

Karte, Treiber und OCB-Empfang sind damit in Ordnung. Bei 5,9 GHz braucht es rund 10 dB mehr TX-VGA als bei
5,18 GHz. Ein Teil davon geht auf den HackRF, siehe oben.

## Über die Luft im SRD-Band (Pi)

Für Antennenvergleiche oder um zu sehen, ob eine Antenne am Pi überhaupt etwas aufnimmt, sendet der HackRF mit
eigener Antenne. Das geht nur mit `--air` und nur im SRD-Band:

```bash
tools/rf-test/rf-test.sh --air --amp monitor 5805 10 40    # Testrahmen, Pegel je Kette
tools/rf-test/rf-test.sh --air --amp ocb 5805 40           # Betriebsweg, its0 dafür auf 5805 MHz
tools/rf-test/rf-test.sh --air --amp replay build/rf-test/mqtt-onair.pcap 5805 40   # bis zur Dekodierung
```

- **Frequenz:** nur 5800–5850 MHz, nur 10 MHz breit. Der Kanal bleibt damit im SRD-Band (5725–5875 MHz,
  25 mW EIRP) und unter dem ITS-Band (ab 5855 MHz). Unter 5800 MHz nimmt `its-ocb-setup` nichts an.
- **Mautband 5795–5815 MHz:** Bei 5800 und 5805 MHz liegt der 10-MHz-Kanal in dem Band, das die
  Mauterfassung nutzt (CEN DSRC, siehe ETSI EN 302 571, Abschnitt 4.2.9). Beim Labortest mit Nanowatt über
  wenige Zentimeter ist das belanglos. Sobald wirklich gesendet wird, gilt 5825 MHz – siehe
  [senden.md](senden.md).
- **Kanäle der Karte:** ath9k kennt im SRD-Band nur 5745, 5765, 5785, 5805 und 5825 MHz, im erlaubten Bereich
  also **5805 und 5825**. Andere Frequenzen lehnt die Karte ab („Unknown channel“), dann wird nicht gesendet.
- **Frequenz ausdrücklich:** `ocb` und `replay` übernehmen sie nicht von its0, sie steht im Aufruf. Unmittelbar
  vor dem Senden prüft das Werkzeug sie noch einmal. Steht its0 nach dem Umschalten woanders, wird nicht gesendet.
- **its0:** `ocb` und `replay` stellen its0 per `its-ocb-setup` auf die Frequenz, die Empfangsketten aus
  `/etc/default/its-ocb` bleiben. Am Ende geht its0 per `systemctl restart its-ocb` zurück auf die Betriebsfrequenz,
  auch nach einem Fehler oder Abbruch. its-record hält so lange an und startet danach wieder, falls es lief.
  `monitor` stellt wie am Kabel selbst zurück.
- **`--amp`:** schaltet den Sendeverstärker des HackRF zu, rund 10 dB mehr. Laut Hersteller liefert der HackRF
  zwischen 4 und 6 GHz damit höchstens −10 bis 0 dBm, mit ein paar dBi Antennengewinn weit unter 25 mW. Nur
  zusammen mit `--air`.
- **Ergebnis:** wie am Kabel, die Verzeichnisse enden auf `-air` bzw. `-air-amp`.

### Reichweite

Am Kabel liegt die Schwelle der AR9280 bei TX-VGA ~22 (5900 MHz, siehe Referenz). Bis zur Obergrenze von 40
bleiben 18 dB. Über die Luft kommt die Freiraumdämpfung dazu, abzüglich der Antennengewinne:

| Abstand | Freiraumdämpfung bei 5800 MHz |
|---|---|
| 10 cm | 28 dB |
| 30 cm | 37 dB |
| 1 m | 48 dB |
| 2,5 m | 56 dB |

Geschätzt, nicht gemessen: Ohne `--amp` reicht es für 10–20 cm, mit `--amp` für 30–40 cm. Für mehrere Meter
fehlen 20 dB und mehr. Deshalb im Nahbereich anfangen und den Abstand erst vergrößern, wenn Rahmen ankommen.

### Antennen vergleichen

- HackRF-Antenne fest, Abstand und Ausrichtung markiert, beide Antennen gleich polarisiert.
- Je Antenne mit `--air monitor` die TX-VGA in Schritten von 2 dB senken, bis weniger als die Hälfte der Rahmen
  ankommt. Der Unterschied der Schwellen ist der Unterschied der Antennen in dB. Die Pegelanzeige von ath9k taugt
  dafür nicht (siehe Fallstricke).
- Mit zwei Antennen auch die Empfangsketten vergleichen: `ITS_RX_CHAINMASK` 1 gegen leer (alle), im Playbook
  `its_pi_ocb_rx_chainmask`.
- Am selben Platz misst `esp-test.sh 5805` den ESP32 (Testfirmware für 5805 MHz, siehe unten). Das vergleicht die
  beiden Empfänger bei gleichem Signal.

### Befunde, AR9280 mit Kyocera-Antennen, 5805 MHz, HackRF ~20 cm vor Antenne 2 (2026-10-23)

Antenne 1 (Port 1) wird dabei vom Pi selbst und vom LAN-Kabel abgeschattet.

| Lauf (10 s, BPSK, beide Ketten) | Testrahmen | Pegel je Kette |
|---|---|---|
| ohne `--amp`, TX-VGA 30 und 40 (20–30 cm, nur Kette 0) | 0 % | – |
| `--amp`, TX-VGA 40 | 100 % | −87 / −86 dBm |
| `--amp`, TX-VGA 38 | 98 % | −88 / −86 dBm |
| `--amp`, TX-VGA 36 | 71 % | −89 / −87 dBm |
| `--amp`, TX-VGA 34 | 5 % | −94 / −92 dBm |
| `--amp`, TX-VGA 28 | 0 % | – |

- **Schwelle:** 50 % bei TX-VGA ~35 mit Verstärker. Am Kabel lag sie bei ~22 ohne Verstärker, die 20 cm Luft
  kosten also rund 23 dB. Das ist weniger als die Freiraumdämpfung (~34 dB), die Antennen holen den Rest herein.
- **Replay** `mqtt-onair.pcap`, QPSK, TX-VGA 40 mit `--amp`: 2138 von 2157 Rahmen an its0, 1622 von 1638 SPATEM und
  216 von 217 MAPEM dekodiert. Die Kyocera-Antennen empfangen über die Luft bis zur Dekodierung.
- **Streuung:** In der Lage davor schwankte Kette 0 allein bei gleicher Einstellung zwischen 1 % und 99 %.
  Bewegung im Raum macht bei 20 cm und 5,8 GHz leicht ±5 dB. Schwellen deshalb mehrfach messen.

### Vergleich mit dem ESP32, gleichzeitig gemessen (2026-10-23)

Der ESP32 (Modul XH-C5E, Platinenantenne, Testfirmware für 5805 MHz) steht hochkant, seine Antenne parallel zu der
des HackRF, im selben Abstand (~20 cm) wie Antenne 2 des Pi. Der HackRF sendet mit
`rf-test.sh --air --amp monitor 5805 10 <vga> 10`, parallel liest `esp_status.py --seconds 40` den ESP. Beide sehen
also dasselbe Signal zur selben Zeit. Der Pi empfängt mit beiden Ketten.

| TX-VGA (`--amp`) | Pi | Pegel Pi je Kette | ESP | RSSI ESP (Median) |
|---|---|---|---|---|
| 40 | 100 % | −93 / −89 dBm | 100 % | −77 dBm |
| 36 | 68 % | −90 / −87 dBm | 100 % | −81 dBm |
| 32 | 0 % | – | 100 % | −84 dBm |
| 28 | 0 % | – | 100 % | −87 dBm |
| 24 | 0 % | – | 100 % | −91 dBm |
| 20 | 0 % | – | 70 % | −93 dBm |
| 16 | 0 % | – | 0 % | – |

- **Schwelle (50 %):** Pi bei TX-VGA ~35, ESP bei ~19. Der ESP ist samt Antenne **rund 16 dB empfindlicher**. Das
  passt dazu, dass der ESP am Fenster Fahrzeuge hört und der Pi nicht.
- **Pegelanzeigen taugen nicht zum Vergleich:** Beim selben Signal (TX-VGA 36) zeigt der Pi −90/−87 dBm, der ESP
  −81 dBm. Jede Anzeige hat ihre eigene Skala.
- **Rauschboden der AR9280** unauffällig (`dump_nfcal` im Debugfs: −110 / −115, Rohwerte). Störungen vom Pi oder
  vom LAN-Kabel heben ihn nicht messbar an.
- **Offen:** ob der Abstand an der Antenne (Kyocera gegen Platinenantenne) oder am Empfänger liegt. Per Kabel
  lässt sich das nicht trennen, die IPEX-Buchse des ESP hängt nicht am HF-Pfad (siehe
  [plan-esp32.md](plan-esp32.md#board)).
- **Lage:** Allein die Lage der Platinenantenne macht beim ESP bis zu 15 dB aus. Bei TX-VGA 40 (ohne `--amp`)
  zeigte er je nach Lage −86 oder −71 dBm. Vergleiche deshalb nur im selben Aufbau.

## ESP32 im SRD-Band

Die IPEX-Buchse auf dem Modul des ESP32-Boards hängt nicht am HF-Pfad (siehe
[plan-esp32.md](plan-esp32.md#board)), es empfängt nur die Platinenantenne. Deshalb läuft sein Labortest über die
Luft, aber **nur im SRD-Band** (5725–5875 MHz, 25 mW EIRP), nie im ITS-Band. Der HackRF sendet ohne
Vorverstärker mit wenig TX-VGA, das liegt weit unter der Grenze. An den HackRF kommt dafür eine Antenne,
für 5,9 GHz bleibt es beim Kabel.

```bash
FIRMWARE_FREQUENCY_MHZ=5800 docker compose run --rm build-firmware
FIRMWARE_DIST=pedalfunk-esp32c5-test-5800 docker compose run --rm flash-firmware

tools/rf-test/esp-test.sh 5800 10 10          # 5800 MHz, TX-VGA 10 dB, 10 s

docker compose run --rm flash-firmware          # danach wieder die Betriebsfirmware (5900 MHz)
```

- **Was gesendet wird:** dieselben Testrahmen wie oben (BPSK, 10 MHz, Absender `02:00:00:00:be:ef`).
- **Grenzen des Skripts:** nur Mittenfrequenzen 5730–5850 MHz, damit der Kanal ganz unter dem
  ITS-Band (ab 5855 MHz) bleibt. Und nur, wenn der ESP laut Status auf derselben Frequenz hört und
  „Funk bereit“ meldet.
- **Mautband:** Die Testfirmwares für 5800 und 5805 MHz senden nicht, aber ihre Frequenz liegt im Band der
  Mauterfassung (5795–5815 MHz). Für Sendetests ist das nicht zulässig, dort gilt 5825 MHz – siehe
  [senden.md](senden.md).
- **Mitlesen:** `esp_status.py` liest den USB-Strom über die ganze Sendezeit. Die Zusammenfassung
  zeigt die geschätzt gesendeten Rahmen, was der ESP empfangen hat (Zähler im Status), was er
  verworfen hat und wie viele Rahmen des Testsenders am Rechner ankamen.
- **Ergebnis:** landet unter `build/rf-test/<zeit>-esp-<MHz>-x<vga>/`.
- **ESP am Smartphone:** `tools/rf-test/srd-send.sh` sendet nur, ohne den ESP zu lesen. Den Empfang zeigt
  dann die Debug-Seite der App.
  - `srd-send.sh frames 5800 20 30` sendet 30 s Testrahmen.
  - `srd-send.sh replay build/rf-test/mqtt-onair.pcap 5800 20` sendet die echten Rahmen eines
    MQTT-Mitschnitts je einmal (QPSK, 6 Mbit/s). Die App dekodiert sie bis zur Ampel im Lagebild,
    sofern die feste Position nahe der Kreuzung liegt.
- **Grenze der Aussage:** Ob die PHY-Umschaltung abseits von 5900 MHz genauso arbeitet, ist nicht
  belegt. Kommt im SRD-Band nichts an, ist das noch kein Befund für 5900 MHz.
- **Diagnose:** Ab Firmware 0.2 zeigt die Zusammenfassung zusätzlich die Diagnosezähler des Funks
  (gesehen, gestört, nicht Broadcast, falsche Länge, 11p erneuert). Dazu die Lücken zwischen den
  Testrahmen über 20 ms, nach der ESP-Zeit.

### Befunde, ESP32-C5 N16R8 DevKit, 5800 MHz, HackRF wenige cm neben der Platinenantenne (2026-10-20)

| Lauf (TX-VGA 20, 10 s) | empfangen von ca. 1870 |
|---|---|
| nach Neustart, dann über 15 min alle 2,5 min | 1825–1847 (98 %) |
| nach 30 s Dauersignal mit TX-VGA 40 aus nächster Nähe | 1842, eine Minute später 1839 |
| direkt nach erneutem Flashen | 1831 |
| Firmware 0.2 über 70 s (gut 13 000 gesendet) | 12855, alle fehlerfrei; zwei Lücken von gut 20 ms beim Erneuern der 11p-Einstellung |

- **Tauber Funk, einmal:** In der ersten Sitzung nach dem ersten Flashen der Testfirmware kamen nur
  3 von rund 1870 an, danach gar nichts mehr. Das galt für jeden Pegel (TX-VGA 0–40), jeden
  Frequenzversatz (±150 kHz) und überstand einen Antennenwechsel. Erst ein Neustart des ESP hat es
  behoben.
- **Nicht nachstellbar:** Weder über die Laufzeit (15 min) noch über starkes Dauersignal noch über
  ein erneutes Flashen. Die Ursache ist unbekannt, am ehesten eine Umschaltung beim Start, die nicht
  vollständig gegriffen hat.
- **Gegenmittel:** Seit Firmware 0.2 erneuert die Firmware die 802.11p-Einstellung alle 30 s, und
  die Diagnosezähler zeigen, ob der Funk überhaupt etwas sieht.
- **Am Smartphone (App, Debug-Seite):**
  - 30 s Testrahmen: 5484 von rund 5600 gesehen (98 %), alle fehlerfrei, 0 Fehler im USB-Strom.
  - Echte Rahmen vom OTM-Node (`mqtt-onair.pcap`, 1869 SPATEM): 1832 SPATEM dekodiert (98 %).
  - Die Ampel der Kreuzung erschien im Lagebild, solange gesendet wurde.

## Werkzeug

| Datei | Zweck |
|---|---|
| `tools/rf-test/rf-test.sh` | Ablauf am Pi und am HackRF, Auswertung, mit `--air` auch über die Luft |
| `tools/rf-test/dot11p_gen.py` | 802.11a/p-Sender: OFDM-Basisband als int8-IQ für `hackrf_transfer -t` |
| `tools/rf-test/rf_summary.py` | wertet den Monitor-Mitschnitt über tshark aus |
| `tools/rf-test/mqtt_capture.py` | MQTT-Mitschnitt als pcap, läuft im Image der MQTT-Brücke |
| `tools/rf-test/its_rx_stats.py` | Statistik von its-rx über den WebSocket, läuft per SSH auf dem Pi |
| `tools/rf-test/replay_summary.py` | Erwartung aus dem pcap gegen its0 und its-rx |
| `tools/rf-test/esp_tx.py` | lässt den ESP vom Rechner aus senden – die Rolle des Smartphones am Messplatz (siehe [senden.md](senden.md)) |
| `tools/rf-test/tx_measure.py` | Spektrum eines Senders mit dem HackRF als Empfänger, relativ in dBc (siehe [senden.md](senden.md)) |
| `tools/rf-test/test_dot11p_gen.py` | prüft SIGNAL-Feld, Faltungscode und Interleaver gegen das Beispiel aus IEEE 802.11, Annex I, dazu pcap-Einlesen und FCS |

```bash
cd tools/rf-test && python3 -m unittest test_dot11p_gen
```

Der Generator ist so weit geprüft, wie die Tests und die Empfangsversuche oben reichen: BPSK ½ bei 10 und 20 MHz,
QPSK ½ bei 10 MHz (Replay). 16-QAM (`--rate qam16`) ist eingebaut, aber nicht am Kabel getestet.
