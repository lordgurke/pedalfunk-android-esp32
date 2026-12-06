# Empfang mitschneiden

its-rx zählt nur, wie viele Nachrichten angekommen sind. Wo und wie lange ein Sender zu hören war und ob die Anzeige
eine Ampel hätte zeigen müssen, lässt sich daraus nicht nachvollziehen. Dafür schneidet `its-record.service` auf dem
Pi alles mit, was `its0` empfängt, zusammen mit der GNSS-Spur und der Signalstärke je Sender.

Der Dienst ist ein Testwerkzeug und standardmäßig aus. Er sendet nichts: tcpdump lauscht ohne Promiscuous Mode,
`iw` liest nur.

## Einschalten

In `ansible/host_vars/its-pi.yml`:

```yaml
its_pi_record_enabled: true
```

```bash
docker compose run --rm ansible ansible-playbook site.yml --tags record
```

Das Playbook installiert `tcpdump` und bindet den Dienst an `its0`. Er startet, sobald `its0` eingerichtet ist,
also mit ITS-Kernel und Karte oder mit der MQTT-Brücke. Im Stock-Kernel scheitert die OCB-Einrichtung, dann läuft
auch der Mitschnitt nicht.

Abschalten: `its_pi_record_enabled: false` und das Playbook erneut laufen lassen. Die Sitzungen bleiben liegen.

| Variable | Default | Bedeutung |
|---|---|---|
| `its_pi_record_keep_days` | `30` | ältere Sitzungen löscht der Dienst bei seinem Start, `0` = nie |
| `its_pi_record_file_mb` | `100` | Größe einer pcap-Datei im Ringpuffer |
| `its_pi_record_file_count` | `10` | Anzahl der Dateien im Ringpuffer, danach wird die älteste überschrieben |

Ohne Playbook: `/usr/share/its-rx/examples/its-record.example` nach `/etc/default/its-record` kopieren, dann
`systemctl enable --now its-record`.

## Was aufgezeichnet wird

Jeder Start des Dienstes (also auch jeder Neustart des Pi) beginnt eine eigene Sitzung unter
`/var/lib/its-record/<JJJJMMTT-HHMMSS>/`:

| Datei | Inhalt |
|---|---|
| `rx.pcap0` … | alle empfangenen GeoNetworking-Rahmen (EtherType 0x8947), Ringpuffer |
| `gnss.jsonl` | gpsd-TPV (Position, Kurs, Tempo, GNSS-Zeit) einmal je Sekunde, davor die Systemzeit beim Empfang |
| `stations.txt` | `iw station dump` alle 2 s: je Sender-MAC Signal gesamt und je Antenne, empfangene Rahmen |
| `info.txt` | Kernel, Paketversion, Interface und Kanal beim Start |

- **Uhrzeit:** Die pcap-Zeitstempel sind Systemzeit. Startet der Pi ohne Netz, kann die Uhr anfangs falsch gehen,
  bis chrony sie über GNSS gestellt hat. Weil `gnss.jsonl` Systemzeit und GNSS-Zeit nebeneinander hat, lässt sich
  das nachträglich ausgleichen. Der Name der Sitzung kann in dem Fall falsch sein.
- **Signal je Antenne:** Die Zeile `signal: -70 [-72, -75] dBm` nennt Summe und die beiden Antennen der AR9280.
  Fehlt eine Antenne oder ist ihr Stecker lose, liegt ihr Wert deutlich unter dem der anderen.
  Ein Sender verschwindet aus der Liste, wenn er einige Minuten nicht mehr zu hören war.
- **Größe:** Die GNSS-Spur braucht knapp 2 MB je Stunde, auch wenn nichts empfangen wird. Rahmen kosten in ruhiger
  Gegend fast nichts, an einer Kreuzung mit mehreren Ampeln grob 15 MB je Stunde.
  Der Ringpuffer begrenzt eine Sitzung auf `file_mb × file_count` (Standard 1 GB).
- **Die Sitzungen enthalten den gefahrenen Weg.** Sie liegen auf dem Pi nur für root lesbar
  (`/var/lib/private/its-record`) und gehören auf dem Rechner nach `build/records/` (nicht im Git).

## Holen und ansehen

```bash
ssh root@pedalfunk-<mac>.local ls /var/lib/its-record/
scp -r root@pedalfunk-<mac>.local:/var/lib/its-record/20261016-195640 build/records/
```

Läuft der Dienst gerade, ist die neueste Sitzung noch offen. Vorher `systemctl stop its-record` oder in Kauf nehmen,
dass die letzte pcap-Datei mitten in einem Rahmen endet. Das Auswerte-Werkzeug liest dann bis zum letzten
vollständigen Rahmen.

Die Logs von its-rx (Zähler je BTP-Port) bleiben über Neustarts erhalten (`its_pi_journal_persistent`, siehe
`ansible/README.md`). Nach einer Fahrt ohne Netz zeigt `journalctl -b -1 -u its-rx` den vorigen Start. Dessen
Uhrzeiten können falsch sein, bis chrony die Uhr über GNSS gestellt hat.

Wireshark zerlegt GeoNetworking, BTP und die ITS-Nachrichten (CAM, DENM, SPATEM, MAPEM) selbst. Die Position des
Senders steht im GeoNetworking-Kopf, die einer Kreuzung in der MAPEM unter `refPoint`.

## Auswerten

```bash
docker compose run --rm build-native                         # einmal: baut its-record-report
tools/record/report.sh build/records/20261016-195640          # Rolle Rad; sonst als 2. Argument car oder pedestrian
tools/record/report.sh build/records/esp-20261024-180750.pfusb   # oder ein USB-Mitschnitt vom ESP32
```

Statt einer Sitzung des Pi nimmt das Werkzeug auch einen **USB-Mitschnitt des ESP32** (`.pfusb`,
[esp32.md](esp32.md)). Der trägt Rahmen, Signalstärke und die eigene Position in einer Datei; die
Ergebnisse landen daneben. Unterschiede zur Sitzung des Pi:

| | Sitzung des Pi | USB-Mitschnitt |
|---|---|---|
| Rahmen | `rx.pcap*` (Ethernet) | Datensätze `0x01`, roh 802.11 mit RSSI |
| Position | `gnss.jsonl` (gpsd, 1 Hz) | Datensätze `0x11` des Smartphones |
| Signal | `stations.txt`, gesamt und je Antenne | RSSI je Rahmen, nur gesamt |
| Uhrzeit | GNSS-Zeit, Systemuhr korrigiert | aus den Positionen; fehlen sie, Sekunden ab Beginn |

### In Wireshark ansehen

```bash
tools/record/pfusb2pcap.py build/records/esp-20261024-180750.pfusb build/records/esp.pcap
```

Vorgabe ist Linktyp 127 (Radiotap): Dann steht der Pegel je Rahmen als `wlan_radio.signal_dbm`
bereit, also als Spalte, Filter oder I/O-Graph über die Fahrt. `--no-radiotap` schreibt rohes
802.11 (Linktyp 105) wie `tools/rf-test/mqtt_capture.py`.

GeoNetworking, BTP und die ITS-Nachrichten zerlegt Wireshark selbst. Nützliche Filter:

| Filter | Zeigt |
|---|---|
| `wlan_radio.signal_dbm > -50` | nur was nah war |
| `wlan.ta == 04:e5:48:…` | einen einzelnen Sender |
| `dsrc.intersectionState.status` | das Statusfeld der Anlage (Gelbblinken, Handschaltung, …) |
| `dsrc.eventState == 4` | Rot-Gelb-Momente |

Die Positionen kann ein pcap nicht tragen; für Spur und Abstände je Sender dient der Bericht oben.

**Tests:** `cd tools/record && python3 -m unittest test_pfusb2pcap`

Das Werkzeug spielt die Rahmen durch denselben Empfangsweg wie its-rx (GN-Router, BTP, Dekoder), den
Ampel-Tracker **und den SituationTracker** mit der GNSS-Spur der Sitzung. Die Uhr folgt dabei den Zeitstempeln der Rahmen, korrigiert um den
Versatz zwischen Systemzeit und GNSS-Zeit. In die Sitzung schreibt es:

| Datei | Inhalt |
|---|---|
| `report.txt` | Überblick, Warnungen, je Sender und je Kreuzung (auch auf dem Bildschirm) |
| `report.gpx` | eigene Spur, dazu Wegpunkte: Kreuzungen (`refPoint`), Sender laut GN-Kopf, wo ein Sender zuerst zu hören war, wo die Anzeige eine Ampel zeigte |
| `timeline.csv` | je Sekunde Position, Kurs, empfangene Rahmen, angezeigte Ampel und die nächste Kreuzung mit Diagnose |

**Je Sender:** MAC, Stationstyp laut GN-Kopf, Station-IDs aus den Nachrichten, wann und wie lange gehört,
Nachrichtentypen, Signal gesamt und je Antenne (Median, nur Messungen mit neuen Rahmen).

Position und Abstand stehen **je Station**, nicht je MAC: Eine RSU kann unter einer MAC mehrere Anlagen
bedienen und für jede Station die Position der jeweiligen Kreuzung melden (beobachtet an einer
Siemens-RSU mit zwei Kreuzungen, 216 m auseinander). Über die MAC gemittelt sähe das wie ein Sender aus,
der sich bewegt. „… m bewegt" steht nur noch, wenn sich eine Station wirklich bewegt hat – also bei
Fahrzeugen.

**Warnungen:** Je Warnung vor einem Fahrzeug eine Gruppe: Beginn, Ende, Dauer und der knappste Moment
darin. Dort stehen der wirkliche Abstand, der **vorausberechnete** (das ist der, der die Stufe auslöst),
die Zeit bis zum Konflikt, beide Geschwindigkeiten, der Kursunterschied, die Peilung und die eigene
Drehrate. Dazu, was die Bewertung beeinflusst hat: Blinker, Bremse, „bremst für einen" und ob man laut
Karte auf einem Radweg neben der Fahrbahn war.

Damit lässt sich ein Fehlalarm nachvollziehen: Ein großer wirklicher Abstand bei kleinem
vorausberechneten heißt, dass die Vorausberechnung den Konflikt sah, nicht die Lage im Moment.

> **Ohne Karte** (`--map`) fehlen Brückenprüfung, Kreisverkehr-Vorhersage und die Radweg-Regel. Der
> Bericht sagt es dann; die Warnungen können von denen der Fahrt abweichen. `tools/record/report.sh`
> nimmt `dist/nrw.cbrm`, wenn sie da ist.

**Je Kreuzung:** Referenzpunkt, Fahrstreifen, wann gehört, wie lange die Anzeige sie gezeigt hätte. Zeigt sie sie
nie, nennt der Bericht für den Moment, in dem es am knappsten war, die erste nicht erfüllte Bedingung:

| Grund | Bedeutung |
|---|---|
| kein GNSS-Fix | keine Position |
| keine MAPEM | Geometrie fehlt, nur SPATEM gehört |
| SPATEM zu alt | letzte SPATEM älter als 2 s |
| kein Kurs | noch nie schneller als 0,8 m/s, also kein Kurs |
| Kurs weicht ab | mehr als 45° neben jeder Zufahrt |
| vor/hinter der Haltlinie | mehr als 250 m davor oder mehr als 8 m dahinter |
| neben der Zufahrtsachse | zu weit seitlich (15 m plus ein Viertel der Entfernung zur Haltlinie) |

Scheitert es schon an Fix, MAPEM, SPATEM oder Kurs, steht die Lage zur besten Zufahrt dabei. Daran sieht man, ob es
sonst gepasst hätte.

**Grenzen:**
- Die Position kommt immer aus der GNSS-Spur des Pi. Im Betrieb mit `positioning = auto` kann sie vom Smartphone gekommen
  sein, dann sah its-rx eine etwas andere Position.
- Die Spur hat eine Position je Sekunde, its-rx bekommt bis zu fünf.
- Für Fußgänger (Furten) gibt es keine Diagnose, nur die Angabe, ob angezeigt wurde.
- Sitzung und Ergebnisse enthalten den gefahrenen Weg und gehören nicht ins Git.
