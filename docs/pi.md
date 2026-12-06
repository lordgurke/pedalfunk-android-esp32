# Pi-Variante (its-rx)

> **Nicht mehr weiterentwickelt** (Entscheidung vom 2026-10-26: zu klobig, zu schlechter Empfang).
> Pedalfunk empfängt heute über einen ESP32-C5 am Smartphone, siehe [README](../README.md). Der Pi-Teil bleibt
> im Projekt und baut weiter: `src/its-rx`, `ansible/`, `kernel/`, `docker/kernel/`. Die App spricht nicht
> mehr mit ihm. Dieser Text ist der frühere Pi-Teil der README, inhaltlich unverändert.

Auf dem Pi läuft `its-rx` als Daemon: Raw-Socket auf der Funkkarte (ath9k im OCB-Modus, EtherType 0x8947)
→ GeoNetworking → BTP → Bewertung → Anzeige im Browser (Kiosk) über WebSocket. Die Bewertung ist derselbe
Code, der in der App läuft. Statt der Funkkarte kann auch hier ein ESP32-C5 am USB empfangen
(`link.source = serial`, [esp32.md](esp32.md)).

## Build für den Pi

```bash
cp .env.example .env                      # HOST_UID/HOST_GID anpassen
docker compose run --rm build-native      # amd64-Build + Unit-Tests
docker compose run --rm build-arm64       # dist/its-rx_<version>_arm64.deb für Pi OS/Debian trixie
```

## Bench-Test ohne Funk

```bash
docker compose run --rm build-native
docker compose --profile sim up
# Anzeige: http://127.0.0.1:8765/
```

`its-sim` sendet auf `lo` im gemeinsamen Netzwerk-Namespace mit Dummy-Signatur im TS-103-097-v3-Format:

| Station | Szenario | Erwartung |
|---|---|---|
| 1001 | PKW kreuzt von links mit 50 km/h | `caution`, dann `danger` |
| 1002 | PKW auf der Parallelstraße, Gegenrichtung | keine Warnung |
| 1003 | Rettungswagen mit Blaulicht und Martinshorn | Hinweis mit Einsatzfahrzeug-Symbol |
| 1004 | LKW kreuzt von rechts | `caution`, dann `danger` (rechte Kante) |
| DENM 2001 | Baustelle 150 m voraus | Meldungsliste |

### Mit Smartphone-Position (ohne GNSS-Empfänger)

```bash
docker compose run --rm build-native
docker compose --profile sim-phone up
```

`tools/phone-sim/phone_sim.py` verhält sich wie die künftige App: Er schickt `ego`-Positionen per WebSocket,
bestellt das Lagebild ab und gibt die empfangenen Events (`warning-start/-update/-end`, `emergency-*`, `hazard-*`)
und den Status aus. its-rx läuft dabei mit `positioning.source = auto`: ohne gpsd wird das Smartphone genommen.

## Installation auf dem Pi 5

Ausführliche Anleitung mit Checks und Fehlerbildern: [docs/pi-test.md](pi-test.md).
Automatisiert per Ansible: [ansible/README.md](../ansible/README.md).

```bash
sudo apt install ./its-rx_0.1.0_arm64.deb
sudo cp /etc/its-rx/its-rx.conf.example /etc/its-rx/its-rx.conf
sudo cp /usr/share/its-rx/examples/gpsd.example /etc/default/gpsd
sudo cp /usr/share/its-rx/examples/chrony-gnss.conf.example /etc/chrony/conf.d/gnss.conf
# config.txt-Ergänzungen: /usr/share/its-rx/examples/config.txt.example
sudo systemctl enable --now its-ocb.service its-rx.service
sudo systemctl enable --now its-kiosk@<benutzer>.service
```

GNSS-Stick (u-blox M8/M9 per USB) auf 5 Hz stellen: `gpsctl -c 0.2 /dev/ttyACM0`. Zusätzlich muss die Ausgabe auf dem
unbenutzten UART1 des Empfängers aus, sonst kommen über USB nur 3–4 statt 5 Positionen pro Sekunde an – Befehl und
Hintergrund in [docs/pi-test.md](pi-test.md), Abschnitt 4. Das Playbook erledigt beides bei jedem Start.

### Kernel mit 5,9-GHz-Unterstützung

Der Stock-Kernel kann 5,9 GHz mit ath9k nicht. Deshalb gibt es einen eigenen Pi-5-Kernel,
der **neben** dem Stock-Kernel installiert wird:

```bash
docker compose run --rm build-kernel     # dist/linux-image-its-rpi5_<version>_arm64.deb (~20-40 min)
```

| Datei | Zweck |
|---|---|
| `kernel/patches/0001-ath9k-add-its-g5-channels.patch` | ath9k-Kanaltabelle um 172–184 erweitern (`ATH9K_ITS_G5_CHANNELS`) |
| `kernel/patches/0002-ath-add-ATH_USER_REGD.patch` | EEPROM-Regdomain der Karte ignorieren, nur cfg80211 entscheidet |
| `kernel/patches/0003-ath9k-ocb-rx-fixes.patch` | OCB: kein Chip-Reset bei stillem Kanal, ANI und periodische Kalibrierung laufen |
| `kernel/regdb/0001-DE-its-g5-rx.patch` | DE: 5875–5925 MHz @ 20 MHz, **0 dBm** (Empfang) |
| `kernel/config/its.config` | Fragment zu `bcm2712_defconfig`, mit ath9k-Debugfs für die Empfangsdiagnose |

- **Regdb:** wird mit einem eigenen Schlüssel signiert (`build/kernel/keys/`, nicht im Git).
  Das Zertifikat wird per `CFG80211_EXTRA_REGDB_KEYDIR` in cfg80211 eingebaut.
- **Isolation:** Die Regdb liegt unter `/lib/firmware/updates/<release>/`, der Stock-Kernel sieht sie nie.
  Kernel, DTBs und Overlays liegen unter `/boot/firmware/its/` und sind nur mit `os_prefix=its/` aktiv.
- **Test:** zuerst per `tryboot`, siehe `/usr/share/doc/linux-image-its-rpi5/README.its`.

**Stand:** gebaut und statisch geprüft (Paketinhalt, Kernel-Config, Zertifikat in cfg80211).
Auf echter Hardware (Pi 5 + ath9k) ist das noch nicht getestet.
