# Plan: eigene CAM senden

Pedalfunk ist heute ein reiner Empfänger. Dieser Plan beschreibt den Testaufbau, mit dem sich beantworten lässt,
ob die Informationen, die ein Rad über sich senden *könnte*, für andere Verkehrsteilnehmer brauchbar wären.

Gesendet wird **nicht** auf dem ITS-Kanal, sondern im SRD-Band, das jedermann nutzen darf, und mit Leistungen
weit unter dem dortigen Grenzwert. Empfangbar ist das zunächst nur von anderen Pedalfunk-Geräten mit
entsprechend gebauter Firmware. Parallel läuft die Klärung mit der BNetzA, ob später auf dem originalen
ITS-Kanal gesendet werden darf; die HF-Vorarbeit dazu steht unter
<https://wiki.opentrafficmap.org/emv_test> (EMV-Labor der FH Villach, Klasse B im Bereich 30 MHz bis 1 GHz
bestanden).

Stand: 2026-11-03, Branch `cam-senden`.

- **Stufen 0 bis 2 umgesetzt.** Der Sendepfad läuft am Schreibtisch: `CamSender` entscheidet nach den
  Erzeugungsregeln, `cam_encoder` kodiert, `ItsTransmitter` baut BTP, GeoNetworking, Secured-Hülle und den
  802.11-Rahmen, DCC hängt mit dran. Der eigene Empfangspfad versteht die Rahmen wieder – belegt bis ins
  Lagebild. `its-cam-pcap` schreibt sie als pcap für den HackRF.
- **Trockentest an einer echten Fahrt läuft** (`its-cam-pcap --ride`). Er hat zwei Befunde geliefert: Die
  Senderate hängt an der Positionsrate des Smartphones (1 Hz), und die Obergrenze von 1 s war durch den
  Taktversatz des Smartphones gerissen – behoben. Zahlen in [senden.md](senden.md).
- **Über die Luft gesendet wurde noch nichts.**
- **Stufen 3, 4 und 6 umgesetzt.** Der Weg geht von der Position des Smartphones bis zum Funk: CamSender,
  cam_encoder, ItsTransmitter mit DCC, espWrite über USB, Grenzprüfung im ESP. Der Schalter sitzt auf der
  Debug-Seite, vier Sperren hintereinander stehen nach dem Start auf "nein".
- **Vorher galt:** Stufe 3 und 4 umgesetzt, bis auf die App-Seite. Das USB-Protokoll trägt die Gegenrichtung
  (Typ `0x81` Rahmen, `0x82` Sendeerlaubnis) und einen Sendeteil im Status. Die Firmware 0.5 kann senden,
  mit Grenzprüfung im Gerät. Die Betriebsfirmware bleibt nachweislich sendefrei: 0 von 3 Sendesymbolen
  gelinkt, gegen 3 von 3 in der Sendefirmware.
- **Über die Luft gesendet wurde noch nichts** – es fehlen die Freigabe aus der App (Bulk-OUT) und die
  Messungen.
- **Stufe 5: Werkzeug steht, Messungen offen.** `tools/rf-test/tx_measure.py` wertet das Spektrum aus,
  gegen synthetische Signale geprüft. Die Messungen selbst brauchen Hardware.
- **Stufe 5 am Gerät gefahren, 2026-11-08: Der ESP strahlt nichts ab.** Die Firmware meldet gesendete
  Rahmen, im Band 5600–5950 MHz ist aber nichts. Der Gegentest schließt den Aufbau aus: Der ESP empfängt
  2763 Testrahmen des HackRF auf 5825 MHz fehlerfrei. Damit ist das als höchstes benannte Risiko
  eingetreten – Senden im undokumentierten 11p-Modus funktioniert nicht. Zahlen und die nächsten
  Hypothesen in [senden.md](senden.md).
- **Ursache eingegrenzt (2026-11-08):** Der Chip kann senden – auf einem regulären WLAN-Kanal mit dem
  WLAN-Scan eines Notebooks nachgewiesen –, aber nicht nach `phy_change_channel()`. Die undokumentierte
  Frequenzumstellung wirkt nur auf den Empfänger. Der zweite Parameter von `phy_11p_set()` schaltet
  zwischen Empfang (0) und Senden (1) um; beides zugleich gab es in keiner Kombination. Tabelle aller
  Versuche in [senden.md](senden.md).
- **Ursache gefunden (2026-11-09): Der C5 sendet nicht im Band 5745–5825 MHz.** Auf 5180 MHz sendet er,
  dort auch mit 11p. Es ist weder die Bandbreite (Kanal 165 mit 20 MHz sendet auch nicht) noch
  `phy_change_channel` (der reguläre Weg zur selben Frequenz ebenso nicht). Empfangen tut er auf
  5825 MHz einwandfrei. Vollständige Matrix in [senden.md](senden.md); der Messaufbau ist über die
  Beacon-Erkennung auf Kanal 36 validiert.
- **Länderkennung geprüft: hilft nicht.** „US" macht es schlechter – damit sendet der ESP auch auf
  Kanal 36 nicht mehr.
- **Der EMV-Test von OpenTrafficMap belegt kein Senden von Rahmen.** ESP-IDF hat eine eigene
  Schnittstelle für Zertifizierungsmessungen (`esp_phy_cert_test.h`, Dauersendung mit einstellbarem
  Leistungs-Backoff). Damit lässt sich ein EMV-Test fahren, ohne dass je ein Rahmen über
  `esp_wifi_80211_tx` geht. Dieselbe Schnittstelle würde aber **Messung A lösen**: Der Backoff ist
  der Stellbereich, dessen Monotonie das Gate prüft.
- **Die PHY-Testschnittstelle sendet auch nicht auf 5825 MHz** – sie nimmt nur 2,4-GHz-Kanäle. Auf
  Kanal 6 ist ihre Sendung lupenrein belegt (12,4 dB während, 0,1 dB danach), auf Kanal 165 kommt
  nichts. Damit sind acht Wege geprüft; der Chip sendet in 2,4 GHz und auf 5180 MHz, in 5745 bis
  5825 MHz in keinem.
- **Das `conf`-Byte der Testschnittstelle ist durchprobiert:** Werte 0 bis 4 senden, 5 bis 7 nicht –
  aber alle nur in 2,4 GHz. Mit `chan = 165` angegeben sendet sie messbar auf 2437 MHz, ignoriert den
  Parameter also.
- **Neuer Ansatz aus ESPARGOS/esp-sdr:** `libphy.a` enthält `phy_set_chanfreq`, `phy_band_change`,
  `phy_freq_band_reg_set` und `phy_set_channel_rfpll_freq_new`. esp-sdr stellt die Frequenz des C5 mit
  `phy_set_chanfreq` ein (bis 6000 MHz), wir bisher mit `phy_change_channel` – und genau die stellt
  nur den Empfänger um. `nm` zeigt diese Symbole nicht, `strings` auf das Archiv schon.
- **`phy_set_chanfreq()` geprüft: unbrauchbar.** Sie wirkt, stellt die PHY aber nicht auf einen
  nutzbaren Zustand – der Empfang bricht auf 0 Rahmen ein, wo `phy_change_channel` 2763 liefert, auch
  mit esp-sdrs Nachbehandlung. Es fehlt deren frequenzabhängige Kalibrierung samt Registerblöcken.
  Diesen Weg zu gehen hieße, esp-sdrs Umstimmpfad nachzubauen und dann noch den Sendepfad zu finden,
  den esp-sdr nicht hat: ein eigenes Vorhaben.
- **Der Bandmodus ist die beste Erklärung bisher.** Der C5 ist ein Doppelband-Chip, und im
  gemischten Band nimmt der Treiber laut `esp_wifi.h` weder Protokoll noch Bandbreite an. Das passt
  zu allem: Der Empfang läuft über Promiscuous an der Bandlogik vorbei, der Sender hängt am Treiber.
  `esp_wifi_set_band_mode(WIFI_BAND_MODE_5G_ONLY)` wirft aber in allen drei geprüften Reihenfolgen
  den Access Point auf Kanal 36 ab, der sonst mit Signal 77 bis 82 steht.
- **Die Banddiagnose steht im Status** (vier Byte im Sendeteil: Bandmodus, Protokollmaske,
  Fehlerbits, Fehlercode) und hat die Frage beim ersten Blick beantwortet:
  `esp_wifi_set_band_mode()` wurde mit `ESP_ERR_INVALID_ARG` abgelehnt, weil der Aufruf **vor**
  `esp_wifi_start()` stand. Die Doku nennt genau das. Hinter dem Start läuft er; der Bandwechsel
  setzt den Kanal dabei auf 36, was auch den ersten Versuch erklärt – der AP war nicht weg, sondern
  umgezogen.
- **Faden verfolgt: der Bandmodus ist nicht die Lösung.** Mit gesetztem Bandmodus sendet der Treiber
  nicht mehr, obwohl kein einziger Aufruf einen Fehler meldet – auf Kanal 36 verschwindet der Access
  Point, der ohne ihn mit Signal 77 bis 82 im Scan steht. In ESP-IDF v6.1 trägt er für den C5
  offenbar nicht vollständig.
- **Der Kern in zwei Zahlen:** Im STA-Betrieb auf 5825 MHz, mit sauberer Diagnose, meldet der Treiber
  `framesSent = 275` und `sendErrors = 0` – und am HackRF kommt bei 5 cm nichts an.
  `esp_wifi_80211_tx()` nimmt jeden Rahmen an und strahlt nichts ab. **Damit ist die
  Konfigurationsspur zu Ende**; was bleibt, liegt unterhalb des Treibers.
- **Zwei nützliche Nebenbefunde:** `radio_restore_receive()` scheitert am Umweg über
  `NEARBY_WIFI_CHANNEL 140`, den die Kanalmaske nicht enthält – der direkte Weg auf den Zielkanal
  behebt es und wird vom Empfang ohnehin nicht gebraucht. Und ein Access Point lässt sich auf
  Kanal 165 nicht starten, als Messmittel taugt er nur auf den unteren Kanälen.
- **Offen:** ob der Chip U-NII-3 überhaupt senden kann; danach Stufe 5 und der Fahrtest. Bleibt es
  dabei, ist Stufe 2 (Senden über den HackRF) das Ergebnis, und das Rad bleibt Empfänger.

**Die Betriebsfirmware bleibt nachweislich sendefrei.** `check_no_tx.sh` läuft unverändert weiter und prüft
Quellen, Konfiguration und gelinkte Symbole. Gesendet wird nur mit einer getrennt gebauten Testfirmware, die
auf der Betriebsfrequenz 5900 MHz gar nicht baubar ist.

## Entscheidungen

| Thema | Entscheidung | Begründung |
|---|---|---|
| Nachrichtentyp | CAM mit `stationType = cyclist (2)` | der eigene Stack kennt `cyclist` samt Standardmaßen bereits; echte Fahrzeuge verstehen CAM sicher |
| VAM | zurückgestellt | der eigens für VRU gebaute Typ, aber ohne eigenen Decoder nicht auswertbar und fahrzeugseitig kaum unterstützt |
| Sendeweg | ESP32-Testfirmware sendet selbst | Ziel ist das fahrende Rad, nicht der Schreibtisch |
| Kodierung | in der App, nicht auf dem ESP | spiegelbildlich zu „ESP liefert rohe Frames, die App dekodiert“; kein Vanetza auf dem C5 |
| Frequenz | 5825 MHz, 10 MHz breit | im freien Teil des SRD-Bandes, kein Überlapp mit der Mauterfassung, unter dem ITS-Band |
| Leistung | kleinste einstellbare, Ziel rund 4 dBm EIRP | 10 dB unter dem SRD-Grenzwert und für die Tests mehr als ausreichend |
| Ego-Daten | live aus der App | `EgoMessage` trägt Position, Geschwindigkeit, Kurs, Genauigkeit und Drehrate bereits |
| stationID | 4-Byte-Pseudonym, zufällig je Sitzung | unsere CAMs gehen unsigniert und im Klartext raus; eine stabile ID wäre ein Tracker für den eigenen Fahrer |
| Senden in der App | Einstellung, Vorgabe **aus** | ohne ausdrückliches Einschalten wird nie gesendet |
| Sendeverbot | bleibt für die Betriebsfirmware bestehen | der TX-Code liegt außerhalb von `main/`, damit `check_no_tx.sh` wörtlich unverändert bleibt |

## Normative Grundlagen

### Fahrrad-Kennzeichnung in der CAM

`stationType` im `basicContainer` nach ETSI TS 102 894-2 (in r1 und r2 identisch): `cyclist = 2`. Der eigene
Empfänger kennt das vollständig – `src/core/observations.hpp` (Enum bis `roadSideUnit = 15`) und
`src/core/observations.cpp` (Standardmaße für Radfahrer 1,8 × 0,7 m). Gegenüber dem Simulator, der heute hart
`StationType_passengerCar` setzt, ist es nur ein anderer Wert aus demselben Enum.

Der HF-Container bleibt `basicVehicleContainerHighFrequency`; in Release 1 gibt es für Nicht-RSU keinen anderen,
und so senden Motorräder und Mopeds real. `vehicleLength` und `vehicleWidth` sind Pflichtfelder und passen für
ein Rad semantisch schlecht – 1,8 × 0,7 m ist die etablierte Antwort darauf.

Die VAM (ETSI TS 103 300-3, BTP-Port 2018, `messageID` 16, `VruProfile = bicyclist`) wäre der eigens dafür
gebaute Typ und ist mit Vanetza v26.09 als `asn1::r2::Vam` kodierbar. Sie braucht aber zusätzlich einen
VAM-Decoder, um den Test überhaupt auswerten zu können (`README.md`: „Keine VAM anderer Radfahrer“), und
fahrzeugseitig ist sie kaum unterstützt. Deshalb zurückgestellt.

### Frequenzwahl: Abstand zur Mauterfassung

ETSI EN 302 571, Abschnitt 4.2.9 heißt „Interference mitigation for CEN DSRC and HDR DSRC in the frequency band
5 795 MHz to 5 815 MHz“ – die Mauterfassung liegt also bei **5795–5815 MHz**.

- **5825 MHz mit 10 MHz Bandbreite ergibt den Kanal 5820–5830 MHz.** Die untere Kanalkante hat damit **5 MHz
  Abstand** zum Mautband, es gibt keinen Überlapp.
- 4.2.9 gilt für ITS-Geräte im Band 5855–5925 MHz. Auf 5825 MHz senden wir als SRD, dort gilt EN 300 440
  (5725–5875 MHz, 25 mW EIRP, kein Duty-Cycle-Limit in diesem Band). 4.2.9 ist formal nicht anwendbar, ist aber
  der Maßstab, an dem das Verhalten beurteilt wird.
- Tabelle 4 derselben Norm behandelt 5815–5835 MHz für ITS-Sender als Nebenaussendungsbereich
  (−30 dBm EIRP je MHz). 5825 MHz ist also gerade der Bereich, den ITS-Geräte freihalten müssen – passend dazu,
  dass dort SRD-Nutzung stattfindet.

**Befund zum Bestand:** Die bisherigen Empfangs-Testfirmwares laufen auf **5800 und 5805 MHz**
([rf-test.md](rf-test.md), `dist/pedalfunk-esp32c5-test-5800`, `-test-5805`). Mit 10 MHz Bandbreite sind das
5795–5805 bzw. 5800–5810 MHz – **mitten im Mautband.** Beim Labortest mit Nanowatt über 20 cm ist das praktisch
belanglos, aber es ist derselbe Punkt, der hier geprüft wurde, und er gehört benannt. Für Sendetests ist
5825 MHz die Vorgabe, nicht 5800 oder 5805.

**Falls mehr Abstand gewünscht ist:** Wird keine Gegenprobe mit der AR9280 gebraucht (ath9k kennt im SRD-Band
nur 5745, 5765, 5785, 5805 und 5825 MHz), kann der ESP per `phy_change_channel` jede MHz-Frequenz. 5835–5845 MHz
hätte 20–30 MHz Abstand zur Maut und bliebe 10–20 MHz unter dem ITS-Band. Die Frequenz ist eine Kconfig-Option
und jederzeit änderbar.

### Leistungsbudget

Die 25 mW EIRP (14 dBm) des SRD-Bandes werden nicht gebraucht. Der ESP auf kleinster Leistung (rund 2 dBm) plus
etwa 2 dBi Platinenantenne ergibt **rund 4 dBm EIRP, also 10 dB unter dem Grenzwert**. Die Freiraumdämpfung über
100 m beträgt bei 5825 MHz 88 dB, der Empfang liegt damit bei −82 dBm; der ESP schafft laut eigener Messung
−91 dBm bei 100 % der Rahmen ([rf-test.md](rf-test.md), Vergleichsmessung vom 2026-10-23). Für Tests mit zwei
Rädern reicht das bequem.

Das ist auch die bessere Aussage gegenüber der Behörde: nicht „wir halten 25 mW ein“, sondern „wir liegen 10 dB
darunter“.

**Offen und messpflichtig:** `esp_wifi_set_max_tx_power()` ist dokumentiert, der 11p-Modus läuft aber über die
undokumentierten `phy_11p_set` und `phy_change_channel` (`firmware/esp32c5/main/radio.c`). Ob die
Leistungsbegrenzung in diesem Modus überhaupt greift, ist **nicht belegt** und wird in Stufe 5 gemessen, bevor
zum ersten Mal über die Luft gesendet wird.

### Decentralized Congestion Control (EN 302 571, 4.2.10)

DCC ist für Geräte mit 802.11-Zugangsschicht im ITS-Band **verpflichtend**. Die Grenzwerte:

| Größe | Grenze |
|---|---|
| `Ton` | ≤ 4 ms |
| Duty Cycle | ≤ 3 %, bezogen auf 1 s |
| `Toff` bei CBR < 0,62 | ≥ 25 ms |
| `Toff` bei CBR ≥ 0,62 | ≥ 25 ms und zusätzlich ≥ min{1000 ms, `Ton` × 4000 × (CBR − 0,62) / CBR} |
| CBR | `Tbusy` / `TCBR`, mit `TCBR` = 100 ms und `Tbusy` = Zeit, in der der Empfangspegel **−85 dBm überschreitet** |

Ersatzmechanismen für die CBR sind ausdrücklich erlaubt, aber nur mit **± 3 % Abweichung**.

**Die Rechenlogik ist vorhanden.** Vanetza v26.09 bringt `vanetza/dcc/` vollständig mit: `channel_load`,
`single_reactive_transmit_rate_control` (das Reactive-Verfahren aus TS 102 687), `limeric`, `flow_control`,
`duty_cycle_permit` und die Zustandsmaschinen. Der Simulator nutzt `dcc::RequestInterface` bereits, und Vanetza
liegt über das NDK schon in der App.

**Die Messung ist das Problem.** `Tbusy` ist eine Energiemessung über −85 dBm, keine Frame-Demodulation. Der
Promiscuous-Rückruf der Firmware liefert nur erfolgreich demodulierte Frames, und der Filter ist zusätzlich auf
`WIFI_PROMIS_FILTER_MASK_DATA` eingeengt. Eine Schätzung aus den Luftzeiten der empfangenen Frames unterschätzt
die CBR systematisch: Management- und Control-Frames fehlen, Kollisionen fehlen, und vor allem fehlt jede
Energie, die unter der Demodulationsschwelle, aber über −85 dBm liegt – fremde Systeme, Radar, 20-MHz-WLAN.

**Der ESP32-C5 unterstützt mit den dokumentierten APIs also kein normkonformes DCC.** Daraus folgt eine
dreistufige, ehrlich getrennte Behandlung:

1. **Im SRD-Band ist DCC nicht gefordert.** Dort gilt EN 300 440 ohne Duty-Cycle-Limit. Die Tests sind also auch
   ohne normkonforme DCC zulässig.
2. **Die absoluten Grenzen sind bei CAM mit höchstens 10 Hz von selbst eingehalten.** CAM samt GeoNetworking und
   Secured-Hülle liegt bei etwa 400 Byte, bei 6 Mbit/s also rund 0,6 ms `Ton`. Das ergibt 0,6 % Duty Cycle bei
   10 Hz und `Toff` = 100 ms, gegen erlaubte 4 ms, 3 % und 25 ms. Diese Grenzen werden in der Firmware hart
   verdrahtet, unabhängig davon, was die App schickt.
3. **Die CBR-abhängige Verschärfung ist der Teil, der nicht konform umsetzbar ist.** Dafür liefert der ESP eine
   *geschätzte* CBR im Status, Vanetza fährt damit die echte Zustandsmaschine, und die Schätzung wird als
   Schätzung dokumentiert – nicht als Konformitätsnachweis.

Für den ITS-Kanal bleibt das ein offener Punkt, der vor dem Gespräch mit der BNetzA benannt sein muss. Lösbar
wäre es nur über undokumentierte PHY-Register für die Kanalbelegung – dieselbe Quelle, aus der `phy_11p_set`
stammt (OpenTrafficMap, GLT26). Das ist ein Rechercheauftrag, kein Implementierungsschritt.

### Was für den ITS-Kanal zusätzlich fehlen würde

| Punkt | Stand |
|---|---|
| normkonforme CBR-Messung | nicht möglich mit dokumentierten APIs, siehe oben |
| Signatur mit gültigem Zertifikat | keine; ohne ECTL-Zertifikat verwirft jedes Serienfahrzeug unsere CAMs |
| Protected-Zone-Erkennung nach 4.2.9.3 | keine; gefordert wären Zonendatenbank oder Kurzstrecken-HF-Detektor |
| Leistung und Spektrumsmaske nach EN 302 571 | ungemessen; die EMV-Vorarbeit deckt nur 30 MHz bis 1 GHz ab |

## Architektur

Der ESP bleibt dumm, genau spiegelbildlich zur bestehenden Aufteilung beim Empfang.

```
App (Android, NDK)                                  ESP32-C5 (Testfirmware)
==================                                  =======================
EgoMessage
   |
   v
CamSender          Triggerregeln EN 302 637-2
   |               (4 m, 4 Grad, 0,5 m/s; 100 ms bis 1 s)
   v
CamEncoder  --->   r1::Cam als UPER
   |
   v
ItsTransmitter     BTP-B Port 2001, GN SHB, Secured,
   |               DCC-Flow-Control (Vanetza)
   v
ethernetToDot11()  QoS-Data, Wildcard-BSSID, LLC/SNAP, FCS
   |
   v
USB Typ 0x81  ================================>  usb_rx
                                                     |
                                                     v
                                                 Grenzprüfung
                                                 (Toff, Ton, Duty Cycle, Frequenz)
                                                     |
                                                     v
                                                 esp_wifi_80211_tx()
```

Alle Bausteine existieren einzeln und müssen zusammengesetzt werden:

| Baustein | Vorhanden in |
|---|---|
| CAM-Kodierung r1 samt Blinker, Bremse, Pedalen | `src/its-sim/main.cpp` (`sendCam`, `CamState`) |
| Helfer für BIT STRINGs | `src/its-sim/main.cpp` (`setBits`) |
| GN-Router, BTP-B, Secured, Frame abfangen | `src/tests/fixtures/gn_frame_factory.hpp` (`FrameFactory`) |
| Ethernet nach 802.11 | `src/core/dot11_frame.cpp` (`ethernetToDot11`) |
| DCC-Algorithmik | Vanetza `vanetza/dcc/`, schon im NDK-Build |
| USB-Rahmung mit COBS und CRC-32 | `firmware/esp32c5/main/usb_record.c`, `src/core/usb_stream.cpp` |
| eigene Position live | `location/PhoneLocation.kt`, `EgoMessage` in `protocol/Messages.kt` |
| volle Kette als Testmuster | `src/tests/receiver_engine_test.cpp` |

## Stufen

### Stufe 0 – Branch und Doku

Branch `cam-senden`, dieser Plan und [senden.md](senden.md) als Betriebsdoku. Der Hinweis auf den Mautband-Befund
geht zusätzlich in [rf-test.md](rf-test.md).

### Stufe 1 – CAM-Encoder, ohne Funk — umgesetzt

Die Kodierlogik aus dem Simulator in eine geteilte Komponente heben, damit es sie nicht zweimal gibt.

- **`src/v2x/cam_encoder.{hpp,cpp}`** – `CamState` nach `vanetza::asn1::r1::Cam`, mit `stationType` als Vorgabe
  statt hartem Pkw. `setBits()` wandert mit; es ist das Gegenstück zu `isBitSet()` im Decoder und sollte
  perspektivisch mit ihm zusammengelegt werden.
- **`src/its-sim/main.cpp`** nutzt die neue Komponente, kein zweiter Encoder.
- **`src/core/cam_sender.{hpp,cpp}`** – `EgoReport` nach `CamState`, dazu die Triggerregeln aus EN 302 637-2
  (4 m Position, 4 Grad Kurs, 0,5 m/s Geschwindigkeit, mindestens 100 ms, höchstens 1 s) und eine Güteschwelle,
  die strenger ist als `EgoReportLimits`: Alter bis 1 s, Genauigkeit bis 10 m. Ohne `headingTrusted` kein Kurs.
  Reicht die Güte nicht, wird nicht gesendet.
- **`src/engine/its_transmitter.{hpp,cpp}`** – die produktionsfähige Fassung des `FrameFactory`-Musters:
  Vanetza-Router, BTP-B auf `ports::CAM` mit `aid::CA`, SHB, `dcc::FlowControl` mit
  `single_reactive_transmit_rate_control`, Ausgang über einen abfangenden Link, dann `ethernetToDot11()`.

**Tests:** Rundlauf Encoder nach Decoder mit allen Feldern. Volle Kette nach dem Muster von
`receiver_engine_test.cpp` bis zur CBOR-Situation – unser Rad muss als `cyclist` mit 1,8 × 0,7 m im Lagebild
erscheinen. Triggerregeln und DCC-Grenzen gegen synthetische Zeitachsen. Neue Fixture
`src/tests/fixtures/cyclist_cam.hpp` nach dem Muster von `cam_messages.hpp`, damit auch Kotlin und Python sie
lesen können.

### Stufe 2 – Gegenprobe über die Luft, ohne Firmware-Änderung

Trennt Fehler im Encoder von Fehlern in der Sende-PHY und kostet fast nichts, weil der Sendeweg schon existiert.

- Ein Werkzeug schreibt die erzeugten 802.11-Frames als pcap mit Linktyp 105, Muster `tools/record/pfusb2pcap.py`.
- `tools/rf-test/srd-send.sh replay <pcap> 5825 <tx-vga>` sendet sie mit dem HackRF.
- Empfangen wird mit einer Empfangs-Testfirmware auf derselben Frequenz:
  `FIRMWARE_FREQUENCY_MHZ=5825 docker compose run --rm build-firmware`. Dieser Weg existiert schon.

Ergebnis: Belegt, dass unsere CAMs über die Luft von einem zweiten Pedalfunk-Gerät bis ins Lagebild dekodiert
werden – bevor die Firmware angefasst wird.

### Stufe 3 – Rückkanal App nach ESP — umgesetzt

Heute liest die Firmware nichts vom USB, und die App öffnet nur den Bulk-IN-Endpoint.

- **Firmware:** COBS-Dekoder in `usb_record.c`, bisher gibt es nur den Encoder. Lese-Task in `usb_link.c` über
  `usb_serial_jtag_read_bytes`. Neuer Datensatztyp **`0x81`** für einen rohen 802.11-Frame. Die Richtung steckt
  im hohen Bit, damit die bestehenden Typen 0x01, 0x02 und 0x11 unberührt bleiben.
- **Status erweitern**, Protokollversion auf 2 und ein Bit in `StatusFeatures`: geschätzte CBR, gesendete Frames,
  Sendefehler und **abgelehnte Sendeversuche je Grund** (Frequenz, `Toff`, `Ton`, Duty Cycle, nicht freigegeben).
- **App:** Bulk-OUT in `EspUsbDevice` öffnen, Senderichtung in `UsbWarner` und `WarnerLink`.
- **Sendeschalter** in `AppSettings`, Vorgabe aus, mit deutlicher Anzeige im Lagebild.
- **Tests:** `src/tests/fixtures/usb-stream-vectors.json` um die neuen Typen erweitern. Dieselben Vektoren prüfen
  C++, Kotlin und den Firmware-C-Code.

### Stufe 4 – Senden in der Firmware — umgesetzt

Der Sendecode liegt in **`firmware/esp32c5/tx/radio_tx.c`**, bewusst **außerhalb von `main/`**. Damit bleibt
`check_no_tx.sh` wörtlich unverändert, und der Nachweis, dass die Betriebsfirmware nicht senden kann, bleibt
bitgenau erhalten: Der Quellen-grep läuft über `main/`, die Symbolprüfung über das ELF greift ohnehin.
Eingebunden wird die Datei nur bei TX-Builds.

- Neue Kconfig-Optionen `PEDALFUNK_TX_ENABLED`, `PEDALFUNK_TX_POWER_QDBM`, `PEDALFUNK_TX_MIN_OFF_MS` und
  `PEDALFUNK_TX_MAX_DUTY_PERMILLE`.
- **Harte Kopplung an die Frequenz:** Ein TX-Build ist nur möglich, wenn `PEDALFUNK_FREQUENCY_MHZ` im SRD-Fenster
  liegt. Auf 5900 MHz ist er **nicht baubar**.
- Ablauf: `esp_wifi_set_mode(WIFI_MODE_STA)` und `esp_wifi_start()` – beides fehlt heute – danach
  `switch_to_11p()` **erneut**, weil `esp_wifi_start()` den Kanal zurücksetzt. `esp_wifi_set_max_tx_power()` auf
  das Minimum. Gesendet wird mit `esp_wifi_80211_tx(WIFI_IF_STA, …)`.
- **Grenzprüfung in der Firmware, unabhängig von der App:** `Toff` mindestens so groß wie konfiguriert
  (Vorgabe 100 ms), `Ton` aus der Framelänge höchstens 4 ms, laufender Duty-Cycle-Zähler höchstens 3 %. Ein
  Verstoß führt zum Verwerfen und zum Zählen, nie zum Senden.
- **CBR-Schätzung:** Promiscuous-Filter auf alle Frame-Typen erweitern, Luftzeit je Frame aus Länge und Rate
  rechnen, Anteil über −85 dBm in Fenstern von 100 ms aufsummieren, als `cbr_estimate` in den Status. Der
  systematische Fehler steht in [senden.md](senden.md).
- **`firmware/esp32c5/check_tx_limits.sh`** für TX-Builds: `esp_wifi_connect`, `esp_wifi_scan_start` und
  `esp_now_*` dürfen nicht gelinkt sein, die Frequenz muss im SRD-Fenster liegen, die Leistungsgrenze gesetzt und
  die Grenzprüfung vorhanden sein. `check_no_tx.sh` läuft unverändert für die Betriebsfirmware weiter.
- Firmware-Version 0.5, getrenntes Dist-Verzeichnis `dist/pedalfunk-esp32c5-tx-5825`.

### Stufe 5 – Messung mit dem HackRF, Gate vor dem ersten Senden — Werkzeug steht, Messungen offen über die Luft

Die IPEX-Buchse des Moduls hängt nicht am HF-Pfad ([plan-esp32.md](plan-esp32.md), Abschnitt Board), eine
Kabelmessung ist also ausgeschlossen. Der HackRF ist kein kalibrierter Messempfänger – die beiden
entscheidenden Fragen sind aber rein relativ und brauchen deshalb keine Kalibrierung.

**Messung A – Spektrumform, relativ in dBc.** Neues Werkzeug `tools/rf-test/tx_measure.py`: `hackrf_transfer -r`
auf 5825 MHz, FFT über numpy (die Abhängigkeit steht schon für `dot11p_gen.py`), gemitteltes
Leistungsdichtespektrum, Ausgabe bezogen auf den Träger. Fester Abstand, markierte Lage und Ausrichtung, wie beim
Antennenvergleich in [rf-test.md](rf-test.md) etabliert. Das beantwortet:

- **Greift `esp_wifi_set_max_tx_power` im 11p-Modus?** Die Leistung über den Einstellwert auftragen, vom Minimum
  zum Maximum in Schritten. Die Kurve muss monoton fallen und den erwarteten Hub zeigen. Bleibt sie flach, wird
  die Leistung im 11p-Modus nicht geregelt – dann ist Senden über die Luft gesperrt. Das ist der eigentliche
  Zweck dieses Gates.
- **Belegte Bandbreite:** wirklich 10 MHz, oder sendet die PHY in 20 MHz?
- **Wie viel landet im Mautband 5795–5815 MHz?** In dBc gegen den Träger, direkt mit der OFDM-Maske
  vergleichbar. Genau die Frage aus 4.2.9, und ohne Kalibrierung beantwortbar.

**Messung B – absolute EIRP über das Linkbudget, etwa ± 5 dB.** Für die Frage, ob wir noch im SRD-Rahmen liegen,
braucht es einen absoluten Wert. Der ist ohne Referenzquelle erreichbar, weil die Empfängerempfindlichkeit des
ESP schon gemessen vorliegt: 50 % der Rahmen bei rund −91 dBm ([rf-test.md](rf-test.md), 2026-10-23).

ESP A sendet, ESP B empfängt, der Abstand wird vergrößert, bis die Rahmenrate auf 50 % fällt. Dann gilt

```
EIRP_A = -91 dBm + FSPL(d, 5825 MHz) - Antennengewinn_B
FSPL   = 32,4 + 20*log10(d/m) + 20*log10(f/MHz) - 60
```

Bei den erwarteten rund 4 dBm EIRP liegt die 50-%-Schwelle nach Rechnung bei grob 150 m. Findet sie sich dort,
passt das Budget; findet sie sich erst bei 1,5 km, sind es 20 dB mehr als gedacht und die Leistungsregelung
greift nicht. Die Unsicherheit steckt in der RSSI-Skala des ESP und im Antennengewinn, daher ± 5 dB – bei 10 dB
geplanter Reserve trägt das.

Messung A liefert den relativen Hub über den Stellbereich, Messung B einen absoluten Punkt. Zusammen ergibt das
die EIRP über den ganzen Stellbereich.

**Gate:** Über die Luft wird erst gesendet, wenn A die Monotonie belegt **und** B eine EIRP mit mindestens 10 dB
Abstand zu 14 dBm ergibt. Beides wird mit Rohdaten in [senden.md](senden.md) festgehalten. Für einen
Konformitäts- oder CE-Nachweis bleibt es beim EMV-Labor; diese Messungen belegen die Einhaltung für den
Eigenbetrieb, nicht die Normkonformität.

**Messung C – Stille-Prüfung.** Der STA-Modus könnte von sich aus Probe Requests senden. Mit `tx_measure.py` im
Mitschnittbetrieb und einem zweiten ESP über mehrere Minuten belegen, dass außer unseren CAMs nichts rausgeht –
auch nicht beim Start und nicht nach `radio_reapply()`. Bei einem Verstoß den Weg über `WIFI_MODE_NULL` mit
`esp_wifi_start()` prüfen, notfalls Promiscuous-Modus plus Senden ohne gestartetes Interface.

### Stufe 6 – Live-Position und Fahrtest — Live-Position umgesetzt, Fahrtest offen

`CamSender` an den Live-Ego-Fluss in `WarnerService` hängen, gesendet wird über den Rückkanal. Fahrtest mit zwei
Rädern: Rad A sendet, Rad B zeigt es als Radfahrer im Lagebild. Bewertet werden Reichweite, Positionsgüte, ob
Kurs und Geschwindigkeit brauchbar sind und ob die Kollisionsbewertung der Gegenseite sinnvoll anspringt.

## Risiken

| Punkt | Bewertung |
|---|---|
| `esp_wifi_80211_tx` im 11p-Modus — **eingetreten (2026-11-08)** | Es entsteht keine HF, obwohl der Aufruf ESP_OK liefert. Ursache offen, siehe senden.md. Ursprüngliche Einschätzung: Heute läuft die Firmware in `WIFI_MODE_NULL` ohne `esp_wifi_start()`; Senden braucht beides. Ob die PHY danach noch auf 11p mit 10 MHz steht, ist offen – `switch_to_11p()` nach dem Start ist der Versuch. Fällt das um, ist Stufe 4 blockiert und Stufe 2 bleibt als Ergebnis |
| greift die Leistungsbegrenzung? | unbelegt, deshalb das Gate in Stufe 5. Messung A beantwortet es ohne Kalibrierung über die Monotonie |
| CBR nicht normkonform messbar | bekannt und benannt, im SRD-Band nicht gefordert, für den ITS-Kanal offen |
| STA-Modus sendet eventuell selbst | Stille-Prüfung in Stufe 5 |
| unsignierte CAMs | der eigene Empfänger nimmt sie an (Non-Strict mit Dummy-Verify), echte Fahrzeuge verwerfen sie. Für den ITS-Kanal ohne gültiges Zertifikat nicht nutzbar |
| eigene Position im Klartext | Sitzungs-Pseudonym als stationID, Senden standardmäßig aus, deutliche Anzeige |
| ESP-IDF fest auf v6.1 | die PHY-Symbole sind undokumentiert, der TX-Code darf das nicht aufweichen |

## Betroffene Dateien

**Neu:** `src/v2x/cam_encoder.{hpp,cpp}`, `src/core/cam_sender.{hpp,cpp}`,
`src/engine/its_transmitter.{hpp,cpp}`, `src/tests/fixtures/cyclist_cam.hpp`,
`firmware/esp32c5/tx/radio_tx.{c,h}`, `firmware/esp32c5/check_tx_limits.sh`,
`tools/rf-test/tx_measure.py` samt Unittest, `docs/plan-senden.md`, `docs/senden.md`, dazu die Tests zu jeder
neuen Komponente.

**Geändert:** `src/its-sim/main.cpp`, `src/core/usb_stream.{hpp,cpp}`,
`firmware/esp32c5/main/{usb_record.c,usb_link.c,radio.c,Kconfig.projbuild,version.h}`,
`firmware/esp32c5/build.sh`, `src/protocol/message_cbor.{hpp,cpp}`, `src/engine/cbor_client_session.cpp`,
`android/.../usb/EspUsbDevice.kt`, `usb/UsbWarner.kt`, `link/WarnerLink.kt`, `protocol/Messages.kt`,
`settings/AppSettings.kt`, `service/WarnerService.kt`, `src/tests/fixtures/usb-stream-vectors.json`,
`src/CMakeLists.txt`, `src/libraries.cmake`, `docker-compose.yml`, `docs/rf-test.md`, `docs/esp32.md`,
`docs/plan-esp32.md`, `README.md`.

**Bewusst unverändert:** `firmware/esp32c5/check_no_tx.sh`, `src/its-rx/rx_only_link.cpp` und die
Interface-Sperre in `src/its-sim/main.cpp`, die WLAN-Interfaces ablehnt.
