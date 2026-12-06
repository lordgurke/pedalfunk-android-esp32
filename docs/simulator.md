# Szenario-Simulator

Spielt eine aufgezeichnete Radfahrt (GPX) nach und lässt dabei Fahrzeuge an vorgegebenen Stellen auftauchen.
its-rx bekommt Position und Funknachrichten auf denselben Wegen wie im echten Betrieb – getestet wird die echte
Kette vom Dekoder bis zur Warnung.

> **Stand 2026-10-06:** Fahrt, Fahrzeuge, Ampeln und die Auswahl am Display des Pi funktionieren. Geprüft im
> Container und auf dem Pi mit echten GPX-Fahrten und der NRW-Karte (Einmündung, Kreisverkehr mit Radweg, eine
> erfundene Ampel); Start und Stopp auf dem Pi über denselben Weg wie das Menü. Das Menü selbst ist nur im Container
> bedient worden, die Kennzeichnung in der App ist ungetestet.

## Aufbau

| Teil | Aufgabe |
|---|---|
| `tools/scenario/` (Python) | übersetzt eine Szenario-Datei in eine **Zeitleiste**: Fahrt des Rads und alle Fahrzeuge fertig im Zeitraster |
| `its-sim --play` (C++) | spielt die Zeitleiste in Echtzeit ab: CAMs, MAPEM und SPATEM aufs Interface, Position des Rads an den WebSocket von its-rx |

Die Fahrt des Rads steht durch die Aufzeichnung fest. Deshalb lässt sich alles vorab berechnen, auch wann ein Auto
losfahren muss, um dem Rad zu begegnen, und wie es vor ihm bremst. Der Übersetzer sagt beim Lauf, was herauskam:

```
Einmündung, Auto wartet: Fahrt 69 s, 1 Fahrzeug(e)
  Auto aus der Seitenstraße: Start 31.8 s, Ende 56.2 s, Weg 120 m, an der Kreuzungsstelle +3.9 s gegenüber dem Rad, hält vorher an
```

## Szenario-Datei

YAML, daneben die GPX-Datei. Ein lauffähiges Beispiel mit erfundenen Koordinaten liegt in `tools/scenario/examples/`.
Szenarien mit echten Koordinaten gehören nach `build/scenarios/` (nicht im Git).

```yaml
name: Kreisverkehr mit Radüberweg
track: fahrt.gpx                    # Dateiname, liegt neben der Szenario-Datei
section:                            # optional: nur ein Ausschnitt der Fahrt
  from: [51.2700, 7.2030]           # ab dem Trackpunkt, der dieser Koordinate am nächsten liegt
  to: [51.2720, 7.2060]             # (oder start/end in Sekunden ab Aufzeichnungsbeginn)
vehicles:
  - name: Auto im Kreisverkehr
    type: car                       # car, van, truck, bus, motorcycle, emergency, cyclist
    route:                          # Stützpunkte [Breite, Länge]; dazwischen folgt das Fahrzeug der Straße
      - [51.2701, 7.2040]
      - [51.2705, 7.2046]
      - [51.2709, 7.2043]
    speed: 30                       # Wunschtempo in km/h
    trigger: {meet: 0}
    yield_to_ego: true
```

### Route

- **`follow_roads: true`** (Standard): Die Stützpunkte werden auf die nächste Straße der Karte gesetzt (höchstens
  40 m entfernt) und über den kürzesten erlaubten Weg verbunden. Einbahnstraßen und Kreisverkehre werden in ihrer
  Richtung befahren, Brücken und Straßen darunter sind nicht verbunden. Braucht die Karte (`--map`).
- **Ein Stützpunkt je Entscheidung reicht:** Start, Ziel und dazwischen einer, wo der kürzeste Weg nicht der gemeinte
  ist (z.B. im Kreisverkehr oder auf der richtigen Fahrbahn einer geteilten Straße).
- **`follow_roads: false`:** gerade Linien zwischen den Stützpunkten, ohne Karte.
- Fahrzeuge fahren 1,6 m rechts der Straßenmitte, auf Einbahnstraßen auf der Linie. Ecken werden ausgerundet,
  in Kurven wird gebremst (Querbeschleunigung höchstens 2 m/s²).

### Auslöser

| `trigger` | Bedeutung |
|---|---|
| `{meet: 0}` (Standard) | So losfahren, dass das Fahrzeug **gleichzeitig mit dem Rad** an der Stelle wäre, an der sich die Wege kreuzen. Der Wert verschiebt das in Sekunden: `-3` = drei Sekunden vor dem Rad, `2` = zwei danach. |
| `{ego_distance: 80}` | Losfahren, sobald das Rad dem Startpunkt des Fahrzeugs auf 80 m (Luftlinie) nahe kommt. |
| `{time: 12}` | Fester Zeitpunkt ab Szenario-Beginn. |

`meet` braucht Wege, die sich kreuzen. Müsste das Fahrzeug vor Szenario-Beginn losfahren, meldet der Übersetzer das.

### Vorfahrt gewähren

Mit `yield_to_ego: true` bremst das Fahrzeug so, dass es 4 m vor der Kreuzungsstelle zum Stehen käme, und fährt
weiter, sobald das Rad seit 1,5 s durch ist. Ist das Rad vorher durch, rollt es nur langsamer. In den CAMs stehen
dabei Bremspedal und negative Beschleunigung.

### Blinker im Kreisverkehr

Folgt ein Fahrzeug der Karte durch einen Kreisverkehr, blinkt es vor der Ausfahrt rechts. its-rx nimmt das als
Zeichen, dass es die nächste Ausfahrt nimmt; ohne Blinker rechnet es damit, dass das Fahrzeug im Ring bleibt.

```yaml
    indicators: false            # blinkt nicht – wie jemand, der ohne Blinker ausfährt
```

### Parkendes Fahrzeug fährt los, das Rad reagiert

```yaml
  - name: Auto aus der Ausfahrt
    route: [[51.258697, 7.153753], [51.258496, 7.153542]]
    speed: 25
    follow_roads: false
    from_standstill: true        # steht ab Szenario-Beginn sichtbar am Startpunkt
    acceleration: 2.5            # m/s², wie zügig es anfährt (Standard 1,5)
    trigger: {meet: 0}
    ego_reaction: {after: 1.5, deceleration: 4.5}
```

- **`from_standstill`:** Das Fahrzeug sendet von Anfang an, steht aber. Zum berechneten Zeitpunkt fährt es aus dem
  Stand an. Ohne die Angabe taucht es erst beim Losfahren auf, dann gleich mit Wunschtempo.
- **`ego_reaction`:** Das Rad bremst `after` Sekunden nach dem Losfahren des Fahrzeugs mit `deceleration` m/s² bis
  zum Stillstand, wartet, bis das Fahrzeug die Kreuzungsstelle geräumt hat, fährt mit 1,2 m/s² wieder an und setzt
  die Fahrt auf demselben Weg fort – entsprechend später. Geplant wird das Fahrzeug gegen die ungebremste Fahrt:
  Ohne die Reaktion träfen sich beide.
- Alles, was im Szenario danach steht (weitere Fahrzeuge, Ampeln), richtet sich nach der verspäteten Fahrt.
- Die Reaktion ist ein fester Ablauf. Sie hängt nicht davon ab, ob und wann its-rx tatsächlich warnt – `after` ist
  die angenommene Zeit bis zur Warnung plus Schrecksekunde.
- `ego_reaction` und `yield_to_ego` schließen sich aus: Einer von beiden gibt nach.

## Ampeln

```yaml
traffic_lights:
  - name: Ampel vor dem Kreisverkehr
    position: [51.2585, 7.1537]                  # Haltlinie
    cycle: {green: 20, amber: 3, red: 30, red_amber: 1}
    at_arrival: {state: red, remaining: 8}       # wenn das Rad ankommt: Rot, noch 8 s
    countdown: exact
```

Eine simulierte Ampel hat eine Zufahrt und einen festen Umlauf in der Reihenfolge Grün, Gelb, Rot, Rot-Gelb
(`green` und `red` sind Pflicht). its-sim sendet dafür eine MAPEM pro Sekunde und fünf SPATEM pro Sekunde.

| Schlüssel | Bedeutung |
|---|---|
| `position` | Haltlinie. Die Fahrt des Rads muss höchstens 40 m daran vorbeiführen. |
| `at_arrival` | Zustand und Restzeit in dem Moment, in dem das Rad der Haltlinie am nächsten ist. Der Übersetzer legt den Umlauf passend. |
| `offset` | Stattdessen: Sekunden im Umlauf bei Szenario-Beginn (0 = Beginn von Grün). |
| `countdown` | `exact`: Restzeit, its-rx rechnet damit die Ankunft. `minimum`: nur frühestes Ende, its-rx zeigt „≥“. `none`: keine Restzeit, wie viele ältere Anlagen. |
| `heading` | Fahrtrichtung der Zufahrt. Ohne Angabe der Kurs des Rads an der Haltlinie. |
| `maneuvers` | `left`, `straight`, `right` – je ein Signalgeber in der Anzeige, alle mit demselben Zustand. Standard: `straight`. |

Eine aufgezeichnete Fahrt hält an einer simulierten roten Ampel nicht an.

## Die Fahrt des Rads

Entweder eine GPX-Aufzeichnung (`track: fahrt.gpx`) oder, ohne Aufzeichnung, eine Route auf der Karte:

```yaml
track:
  route: [[51.2581, 7.1545], [51.2586, 7.1533]]   # Stützpunkte wie bei den Fahrzeugen
  speed: 18                                       # km/h
```

Das Rad folgt dann Straßen, Rad- und Feldwegen mit gleichmäßigem Tempo und wird in Kurven langsamer. Auf Straßen mit
Gegenverkehr fährt es 2 m rechts der Mitte. Das ist weniger echt als eine Aufzeichnung (kein Bremsen, kein Anhalten),
geht aber an jeder Stelle der Karte.

Mit GPX gilt:


- Gelesen werden die Trackpunkte mit Zeitstempel. Tempo und Kurs werden aus der Spur errechnet.
- **Tempo** über 6 s gemittelt: Viele Geräte zeichnen etwa alle 10 m auf und runden die Zeit; zwischen zwei Punkten
  schwankt das Tempo sonst scheinbar um ein Drittel.
- **Pausen** über 6 s zwischen zwei Punkten gelten als Standzeit.
- its-rx bekommt die Position fünfmal pro Sekunde, wie von einem Smartphone mit Gyroskop: mit verlässlichem Kurs und
  Drehrate (aus der Spur errechnet). `its-sim --no-ego-yaw-rate` lässt die Drehrate weg, wie ein Smartphone ohne Gyroskop –
  its-rx rechnet die eigene Bahn dann als Gerade.

## Benutzen

```bash
# Übersetzen (auf dem Entwicklungsrechner)
docker compose run --rm scenario python tools/scenario/compile_scenario.py \
    build/scenarios/mein-szenario.yml build/scenarios/mein-szenario.json --map dist/nrw.cbrm

# Tests des Übersetzers
docker compose run --rm scenario python -m unittest discover -s tools/scenario
```

### Am Display des Pi

„⚙ Einstellungen“ → **Simulation**: Szenario wählen, **Start**. Oben erscheint „SIMULATION: <Name>“, auch in der App.
Am Ende des Szenarios oder mit **Stopp** geht es zurück in den Testbetrieb.

Während ein Szenario läuft,

- pausiert die MQTT-Brücke – simulierte und echte Frames mischen sich nicht,
- verwirft its-rx die Position vom Smartphone; es gilt nur die simulierte Fahrt. Die App bleibt als Anzeige verbunden.

Scheitert der Start (z.B. weil die GPX-Datei fehlt oder ein Stützpunkt neben keiner Straße liegt), steht die
Meldung des Übersetzers im Menü, bis ein Szenario gestartet oder „Stopp“ getippt wird.

### Einrichten

In `ansible/host_vars/its-pi.yml`:

```yaml
its_pi_simulation_enabled: true
its_pi_scenario_dir: "{{ playbook_dir }}/../build/scenarios"   # *.yml und *.gpx von hier landen auf dem Pi
```

Das Playbook (Tag `scenario`) kopiert die Szenarien nach `/var/lib/its-rx/scenarios`, installiert `python3-yaml` und
aktiviert die Auftragsannahme. Übersetzt wird auf dem Pi bei jedem Start, mit der Karte von dort – eine geänderte
Szenario-Datei wirkt also beim nächsten Start.

**Nur ohne Funkkarte:** Die simulierten Frames laufen über das virtuelle Interface der MQTT-Brücke. Steckt die echte
Karte, lässt sich kein Szenario starten.

### So greift es ineinander

| Teil | Aufgabe |
|---|---|
| its-rx | listet die Szenarien, schreibt den Auftrag (`start <id>` / `stop`) nach `/run/its-scenario/request` und liest den Zustand zurück. Befehle nur von der Anzeige am Pi selbst, wie bei der Bluetooth-Kopplung. |
| `its-scenario.path` | bemerkt den Auftrag und startet `its-scenario-control.service` |
| `its-scenario-control.service` (root) | prüft den Auftrag und startet oder stoppt `its-scenario.service` |
| `its-scenario.service` | hält die MQTT-Brücke an, übersetzt das Szenario, spielt es mit `its-sim` ab (als Benutzer `its-rx`, nur mit Raw-Socket-Recht) und startet danach die Brücke wieder |

its-rx selbst startet nichts und bekommt dafür keine zusätzlichen Rechte.

### Von Hand

```bash
systemctl stop its-mqtt-bridge       # echte Frames anhalten; nimmt das virtuelle Interface mit
its-mqtt-feed-setup up               # Interface für die Simulation wieder anlegen
its-sim --play mein-szenario.json --interface its0-feed
systemctl start its-mqtt-bridge      # danach zurück zum Testbetrieb
```

So gestartet weiß its-rx nichts von der Simulation: Die App darf dann keine eigene Position schicken.

`its-sim` sendet nur auf kabelgebundenen und virtuellen Interfaces, nie auf WLAN.

## Grenzen

- **Die Vorausberechnung folgt der momentanen Drehrate, nicht der Straße.** Im Kreisverkehr schwankt sie deshalb;
  its-rx hält eine begonnene Warnung, solange das Fahrzeug näher kommt (siehe README, Warnlogik).
- **Kreuzungsstelle** ist die erste Stelle, an der die Fahrlinie des Fahrzeugs die GPX-Spur schneidet. Fährt das
  Fahrzeug nur neben dem Rad her oder biegt hinter ihm ein, gibt es keine.
- **Die Karte ist für die Anzeige vereinfacht** (auf etwa 1,5 m). Wo das Routing eine Einmündung nicht findet,
  hilft ein zusätzlicher Stützpunkt oder `follow_roads: false`.
- **Blinker nur im Kreisverkehr:** Simulierte Fahrzeuge blinken rechts von 12 m vor bis 8 m nach der Ausfahrt aus
  einem Kreisverkehr (abschaltbar mit `indicators: false`), sonst nie.
- **Ampeln sind einfach:** eine Zufahrt, eine Signalgruppe, keine Fußgängerfurten. Fahrzeuge beachten sie nicht.
  Die Nachrichten kommen als Single-Hop-Broadcast, echte Anlagen senden GeoBroadcast – für its-rx gleich.
- **Fahrzeuge reagieren nur auf das Rad**, nicht aufeinander.
