# MQTT-Brücke: echte ITS-G5-Frames ohne eigene Funkkarte

`tools/mqtt-bridge/its_mqtt_bridge.py` abonniert ein MQTT-Topic mit rohen 802.11-Frames (ein Frame pro Nachricht),
entfernt 802.11- und LLC/SNAP-Header und schreibt den GeoNetworking-Frame auf ein Interface, von dem its-rx liest.
its-rx bleibt unverändert. Es wird nichts gefunkt.

Das Format entspricht dem der OpenTrafficMap-Node-Firmware
(<https://codeberg.org/opentrafficmap/its-g5-receiver-firmware>): Topic `its/<node-id>/packet`, Nutzlast binär.

> **Stand 2026-10-02:** Mit simulierten Frames im Container und mit echten Frames eines OTM-Nodes im Container
> und auf dem Pi 5 (als Dienst) getestet.
> Echte Frames: alle umsetzbar, its-rx dekodiert CAM, SPATEM und MAPEM ohne Fehler. Der Großteil des Verkehrs
> sind SPATEM/MAPEM von Ampeln, siehe [ampeln.md](ampeln.md).
> Der OTM-Broker braucht zum Abonnieren den Login des Nodes; anonym wird das Abo abgelehnt.

## Echte Frames

```bash
cp .env.example .env                                   # ITS_MQTT_BROKER, ITS_MQTT_TOPIC, ITS_MQTT_USERNAME setzen
mkdir -p build/mqtt && install -m 600 /dev/null build/mqtt/password
$EDITOR build/mqtt/password                            # nur das Passwort, eine Zeile
cp config/its-rx.mqtt-live.conf.example config/its-rx.mqtt-live.local.conf   # Ego-Position anpassen
docker compose --profile mqtt-live up                  # Anzeige: http://127.0.0.1:8765/
```

`.env`, `build/` und `*.local.conf` sind nicht im Git. Die Ego-Position sollte in Empfangsreichweite des Nodes
liegen, sonst gibt es keine Warnungen. Für die Ampel-Anzeige muss sie auf einer Zufahrt liegen und
`static-heading` in Fahrtrichtung zeigen. Die Brücke abonniert nur, sie veröffentlicht nichts.

## Was wird überhaupt gesendet?

its-rx wertet CAM, DENM, SPATEM und MAPEM aus. Alles andere (VAM von Fußgängern und Radfahrern, CPM, IVIM mit
Verkehrszeichen …) verwirft es, zählt die Pakete aber je BTP-Zielport. Das gilt für jeden Empfangsweg, nicht nur
für die Brücke.

```bash
journalctl -u its-rx | grep BTP
# BTP: erster Empfang auf Port 2004 (SPATEM)
# BTP-Ports seit Start: 2001 CAM=312, 2003 MAPEM=3590, 2004 SPATEM=35120
```

- **Erster Empfang** je Port steht sofort im Log, einmal je Lauf von its-rx.
- **Die Summe** kommt stündlich, gezählt seit dem Start von its-rx. Ein Neustart beginnt bei null.
- **Im Status** des WebSocket stehen dieselben Zahlen unter `stats.ports` (Port → Anzahl) und `stats.otherPorts`.
  Über BLE und in der App nicht.
- **Grenze:** 32 verschiedene Ports werden einzeln gezählt, weitere nur gemeinsam.
- **Aussagekraft:** Gezählt wird, was am Empfänger ankommt. Ein fester Node an einer Kreuzung sieht, was dort
  vorbeikommt – Baustellen-Anhänger auf der Autobahn oder Geräte anderswo nicht.

## Bench-Test

```bash
docker compose run --rm build-native        # its-rx und its-sim bauen
docker compose --profile sim-mqtt up        # Anzeige: http://127.0.0.1:8765/
```

Ablauf: `its-sim` → nachgestellter Node (`fake_node.py`) → Mosquitto → Brücke → `its-rx`.
Sender und Empfänger liegen in getrennten Netzwerk-Namespaces, die Frames kommen nur über MQTT an.
Die Brücke schreibt alle 10 s eine Statistik ins Log (`empfangen=… weitergeleitet=… verworfen: …`).

Unit-Tests der Frame-Umsetzung:

```bash
docker compose --profile sim-mqtt build mqtt-bridge
docker run --rm -v "$PWD/tools/mqtt-bridge:/opt/mqtt-bridge:ro" -e PYTHONDONTWRITEBYTECODE=1 \
    cits-bicycle/mqtt-bridge python -m unittest -v test_frames
```

## Aufruf

```bash
its_mqtt_bridge.py --broker mqtt://<host>[:port] --topic its/<node-id>/packet --interface its0-feed
```

| Option | Bedeutung |
|---|---|
| `--broker` | `mqtt://` oder `mqtts://` (TLS gegen die System-CAs, eigene CA per `--ca-file`) |
| `--topic` | Topic mit den rohen Frames |
| `--interface` | Einspeise-Seite, Default `its0-feed` |
| `--username`, `--password-file` | optional; das Passwort steht nie auf der Kommandozeile |
| `--stats-interval` | Statistik alle N Sekunden |

Alle Optionen außer `--stats-interval` lassen sich auch als Umgebungsvariable setzen (`ITS_MQTT_BROKER`,
`ITS_MQTT_TOPIC`, `ITS_MQTT_USERNAME`, `ITS_MQTT_PASSWORD_FILE`, `ITS_MQTT_INTERFACE`).
Die Brücke braucht `CAP_NET_RAW` und Python 3 mit `paho-mqtt` ≥ 2.0 (Pi OS trixie: `python3-paho-mqtt`).

## Auf dem Pi

Das its-rx-Paket bringt die Brücke als Dienst `its-mqtt-bridge.service` mit (standardmäßig aus).
Einrichten per Ansible: [ansible/README.md](../ansible/README.md), Abschnitt „Test ohne Funkkarte“.

- **Interface:** its-rx liest von `its0`. Ohne Funkkarte legt der Dienst ein veth-Paar `its0`/`its0-feed` an
  und entfernt es beim Stoppen wieder. its-rx findet das Interface von selbst, auch nach einem Neustart der Brücke.
- **Funkkarte:** Steckt die echte ath9k-Karte, startet die Brücke nicht. Umgekehrt muss die Brücke aus sein,
  bevor die Karte eingebaut wird, sonst ist der Name `its0` belegt.
- **Konfiguration:** `/etc/default/its-mqtt-bridge` (Vorlage: `/usr/share/its-rx/examples/its-mqtt-bridge.example`),
  Passwort in `/etc/credstore/its-mqtt-password` (root, 0600).
- **Rechte:** Die Brücke läuft als dynamischer Benutzer nur mit `CAP_NET_RAW`.
- **Log:** `journalctl -u its-mqtt-bridge -f`

## Was verworfen wird

Alles, was kein unverschlüsselter 802.11-Datenframe mit LLC/SNAP und EtherType `0x8947` ist. Der Grund steht in
der Statistik: `not-data`, `no-payload`, `encrypted`, `four-address`, `not-snap`, `other-ethertype`, `too-short`,
`too-large`, `protocol-version`, `no-llc`. Eine gültige FCS am Ende wird erkannt und entfernt.
