# Inbetriebnahme und Test auf dem Raspberry Pi 5

Schritt-für-Schritt vom leeren Pi bis zur Kollisionswarnung auf dem Display.
Jeder Schritt hat einen **Check**. Erst weitermachen, wenn der Check passt.

> Stand: Auf einem Pi 5 getestet sind Paketinstallation, Boot-Konfiguration, ITS-Kernel per `tryboot` inklusive Regdb,
> und its-rx mit BLE-Registrierung. Noch **ungetestet** sind der Funkempfang (ath9k-Karte) und der GNSS-Stick.

> Automatisiert geht das auch per Ansible: [ansible/README.md](../ansible/README.md).
> Die Checks unten gelten trotzdem, nach dem Playbook-Lauf einfach durchgehen.

## 0. Voraussetzungen

| Komponente | Hinweis |
|---|---|
| Raspberry Pi 5 | Raspberry Pi OS **trixie, 64 Bit** (Lite reicht) |
| PCIe-HAT mit M.2-E-Key oder mPCIe | ath9k-Karte, z.B. Compex WLE200NX, AR9462, AR9580 |
| 5,9-GHz-Antenne(n) | über u.FL-auf-SMA-Pigtail, möglichst kurzes Kabel |
| GNSS-Stick (u-blox M8/M9, USB) | als `/dev/ttyACM0` bzw. `/dev/ttyUSB0`; Antenne mit freier Sicht nach oben; PPS optional an GPIO18 |
| HDMI-Display | beliebig, getestet ist nur das Layout (800×480) |

Pakete aus dem Build (auf dem Entwicklungsrechner):

```bash
docker compose run --rm build-arm64     # dist/its-rx_<version>_arm64.deb
docker compose run --rm build-kernel    # dist/linux-image-its-rpi5_<version>_arm64.deb
scp dist/*.deb <pi>:/tmp/
```

## 1. Grundsystem

```bash
sudo apt update && sudo apt full-upgrade
sudo raspi-config
```

In `raspi-config`:
- **Localisation → WLAN Country → DE**. Das schreibt `cfg80211.ieee80211_regdom=DE` in `/boot/firmware/cmdline.txt`.
- **Interface → Serial Port:** Login-Shell über Serial **nein**, Serial-Hardware **ja**.

**Check:**
```bash
grep -o 'cfg80211.ieee80211_regdom=[A-Z]*' /boot/firmware/cmdline.txt   # -> ...=DE
```

## 2. `config.txt` (UART, PPS, PCIe)

Ergänzungen (auch in `/usr/share/its-rx/examples/config.txt.example`, sobald its-rx installiert ist):

```bash
sudo tee -a /boot/firmware/config.txt <<'EOF'

[all]
dtparam=pciex1
# ath9k kann nur 32-Bit-DMA
dtoverlay=pcie-32bit-dma-pi5
# Eingebautes WLAN aus (Pi danach nur per Kabel erreichbar)
dtoverlay=disable-wifi
# Nur bei GNSS an UART/PPS statt USB:
#dtparam=uart0=on
#dtoverlay=pps-gpio,gpiopin=18
EOF
sudo reboot
```

**Check:**
```bash
lspci -nn | grep -i atheros        # z.B. "Qualcomm Atheros AR9462 ... [168c:0034]"
ls -l /dev/ttyACM0                 # GNSS-Stick (bzw. /dev/ttyUSB0 mit USB-Seriell-Wandler)
```

Taucht die Karte in `lspci` nicht auf, liegt es an HAT oder Verkabelung. Der Kernel spielt hier noch keine Rolle.

## 3. Pakete installieren

```bash
sudo apt install /tmp/its-rx_*_arm64.deb /tmp/linux-image-its-rpi5_*_arm64.deb
sudo apt install gpsd-clients pps-tools chrony tcpdump cage chromium
```

- **its-rx** zieht gpsd, iw usw. mit.
- **Der Kernel** landet unter `/boot/firmware/its/` und ist **noch nicht aktiv**.

**Check:**
```bash
ls /boot/firmware/its/kernel_2712.img /boot/firmware/its/cmdline.txt
ls /usr/lib/firmware/updates/*-its+/regulatory.db*
grep -o 'cfg80211.ieee80211_regdom=[A-Z]*' /boot/firmware/its/cmdline.txt   # -> ...=DE
```

`its/cmdline.txt` ist eine **Kopie**, die bei der Installation angelegt wird. Fehlt die Regdomain dort:

```bash
sudo sed -i 's/$/ cfg80211.ieee80211_regdom=DE/' /boot/firmware/its/cmdline.txt
```

## 4. GNSS und Zeit

```bash
sudo cp /usr/share/its-rx/examples/gpsd.example /etc/default/gpsd
sudo cp /usr/share/its-rx/examples/chrony-gnss.conf.example /etc/chrony/conf.d/gnss.conf
sudo systemctl restart gpsd chrony
```

Empfänger (u-blox M8/M9 per USB) auf 5 Hz stellen. Ohne Flash vergisst er das beim Abschalten, deshalb setzt
das Playbook die Rate per Dienst `its-gnss-rate` bei jedem Start:
```bash
gpsctl -c 0.2 /dev/ttyACM0
```

Bei USB-Empfängern zusätzlich die Ausgabe auf dem unbenutzten UART1 abschalten (macht der Dienst ebenfalls). Der sendet
ab Werk NMEA mit 9600 Baud, bei 5 Hz läuft damit der Sendepuffer voll und der Empfänger verwirft auch auf USB
Nachrichten – gpsd liefert dann nur noch 3–4 statt 5 Positionen pro Sekunde:
```bash
ubxtool -c 0x06,0x00,0x01,0x00,0x00,0x00,0xC0,0x08,0x00,0x00,0x80,0x25,0x00,0x00,0x07,0x00,0x00,0x00,0x00,0x00,0x00,0x00
ubxtool -p MON-TXBUF          # tUsage deutlich unter 100, errors x0
```

**Check** (unter freiem Himmel, Kaltstart kann ein paar Minuten dauern):
```bash
ubxtool -p MON-VER            # Hardware 00080000 = M8, 00190000 = M9
cgps                          # Status "3D FIX", Positionen plausibel, ~5 Updates/s
chronyc sources               # GNSS als Quelle ('*' sobald ausgewählt)
sudo ppstest /dev/pps0        # nur mit verdrahtetem PPS: ein Puls pro Sekunde
```

## 5. ITS-Kernel einmalig per `tryboot` starten

Der Stock-Kernel bleibt der Standard. `tryboot` startet genau **einmal** mit der Test-Config:

```bash
sudo cp /boot/firmware/config.txt /boot/firmware/tryboot.txt
printf '\n[all]\nos_prefix=its/\n' | sudo tee -a /boot/firmware/tryboot.txt
sudo reboot '0 tryboot'
```

Bootet der Pi nicht, einfach stromlos machen. Danach startet wieder der Stock-Kernel.

**Check:**
```bash
uname -r                                    # 6.18.x-v8-16k-its+
dmesg | grep -iE 'regulatory|cfg80211'      # regulatory.db geladen, KEIN "signature" / "verify" Fehler
iw reg get                                  # country DE mit Regel (5875 - 5925 @ 20), (N/A, 0)
lsmod | grep ath9k
```

Die ath9k-Karte heißt dank der udev-Regel aus dem its-rx-Paket immer **`its0`**. Der Name hängt also nicht davon ab, ob das eingebaute WLAN aktiv ist.

```bash
ip link show its0
basename "$(readlink -f /sys/class/net/its0/device/driver)"   # -> ath9k
```

**Check Kanäle** (`phyN` aus `iw dev its0 info`, Zeile `wiphy N`):
```bash
iw phy phy1 channels | grep -A2 -E '5860|5900'
```
Die Kanäle dürfen nicht `(disabled)` sein. `No IR` ist für den Empfang egal.

## 6. OCB-Empfang auf Kanal 180

```bash
sudo its-ocb-setup its0 5900
```

**Check:**
```bash
iw dev its0 info             # type ocb, channel 180 (5900 MHz), width: 10 MHz
ip addr show its0            # keine inet/inet6-Zeile
ip -s link show its0         # TX packets bleibt 0 – its0 sendet nie
```

Rohempfang **ohne** its-rx (nur in der Nähe von C-ITS-Sendern, z.B. VW Golf 8, ID.-Modelle, ausgestattete Ampeln/RSUs):

```bash
sudo tcpdump -i its0 -e -c 20 ether proto 0x8947
```

Kommen hier Pakete, funktioniert die komplette Funkkette. Bleibt es still, fehlen vermutlich nur Sender in der Nähe. `tcpdump` zeigt die Pakete, sobald eines ankommt.

## 7. its-rx starten

```bash
sudo cp /etc/its-rx/its-rx.conf.example /etc/its-rx/its-rx.conf
# interface = its0 (Standard)
sudo systemctl enable --now its-ocb.service its-rx.service
```

**Check:**
```bash
systemctl status its-ocb its-rx
journalctl -u its-rx -f
curl -s http://127.0.0.1:8765/ | head -3
```

## 7a. Bluetooth LE für die App

PSK einmalig auf dem Entwicklungsrechner erzeugen. Die App bekommt beim Build dieselbe Datei.

```bash
docker compose run --rm build-native bash tools/ble-psk/generate-psk.sh   # -> build/ble/psk.hex
```

Auf den Pi kopieren (nur root lesbar, systemd reicht ihn an its-rx durch):

```bash
sudo install -D -m 0600 -o root -g root psk.hex /etc/credstore/ble-psk
```

BlueZ auf reines LE stellen, damit das Smartphone nicht per klassischem Bluetooth koppelt:

```bash
sudo sed -i 's/^#\?ControllerMode *=.*/ControllerMode = le/' /etc/bluetooth/main.conf
sudo systemctl restart bluetooth its-rx
```

Kopplung: Nach dem Start von its-rx gibt es 2 Minuten lang ein Kopplungsfenster, aber nur, solange noch kein
Gerät gekoppelt ist. Für ein neues Smartphone its-rx einmal mit `--ble-open-pairing` starten oder die Kopplung am
Display des Pi freigeben (siehe `docs/android.md`, „Kopplung am Display des Pi“).

**Check:**
```bash
journalctl -u its-rx -n 30 | grep BLE     # "GATT-Anwendung registrieren ok", "Advertising registrieren ok", Kopplungsfenster
bluetoothctl show | grep -E 'Powered|Pairable'
```

Mit einer generischen BLE-App (z.B. nRF Connect) muss der Pi unter seinem Namen („pedalfunk-<mac>“, bzw. `[ble] name`) mit dem Dienst `76040100-…` sichtbar sein.
Lesen geht erst nach der Kopplung und der Anmeldung. Ohne Anmeldung antwortet der Pi mit „Not authorized“, das ist richtig so.

## 8. Anzeige (Kiosk)

```bash
sudo systemctl enable --now its-kiosk@$USER.service
```

Hat das Display Touch, am besten abschalten (die Anzeige ist rein passiv, Regen und Handschuhe lösen sonst Eingaben aus):

```bash
sudo cp /usr/share/its-rx/examples/90-its-disable-touch.rules.example /etc/udev/rules.d/90-its-disable-touch.rules
sudo udevadm control --reload && sudo udevadm trigger
```

**Check:** `sudo libinput list-devices` darf den Touchscreen nicht mehr aufführen.

Die Anzeige zeigt in der Mitte das eigene Rad (Fahrtrichtung oben), unten den Status (`verbunden`, `GNSS · km/h`)
und die Zähler `RX · CAM · DENM`. Warnungen erscheinen als Fahrzeugsymbol an der Kante, aus der die Gefahr kommt.
Ohne Sender bleibt das Bild leer (grüner Rahmen), das ist normal.

## 9. Dauerhaft aktivieren

Erst, wenn Schritt 5–8 mit `tryboot` sauber liefen:

```bash
printf '\n[all]\nos_prefix=its/\n' | sudo tee -a /boot/firmware/config.txt
sudo reboot
```

## Zurück zum Stock-Kernel / Deinstallation

```bash
sudo sed -i '/^os_prefix=its\//d' /boot/firmware/config.txt
sudo reboot
# optional danach:
sudo apt remove linux-image-its-rpi5
```

`apt remove` verweigert, solange der ITS-Kernel läuft oder `config.txt` noch auf ihn zeigt.

## Fehlerbilder

| Symptom | Ursache / Abhilfe |
|---|---|
| `uname -r` ohne `-its+` nach `tryboot` | `os_prefix` steht nicht in `[all]`, oder `tryboot.txt` fehlt |
| `regulatory.db` Signaturfehler in `dmesg` | Kernel und Regdb aus verschiedenen Builds (anderer Schlüssel). Beide Pakete aus demselben Build installieren |
| `iw reg get` zeigt `country 00` | Regdomain fehlt in `/boot/firmware/its/cmdline.txt` (Schritt 3) |
| 5900 MHz `(disabled)` | Regdomain nicht DE, oder Kernel ohne Patch (Check `uname -r`) |
| `its-ocb-setup`: „erwartet wird ath9k“ / `its0` fehlt | Karte nicht erkannt (`lspci`), oder seit der Paketinstallation noch nicht neu gestartet (udev-Umbenennung greift erst beim Booten) |
| `lspci` zeigt die Karte, `dmesg`: `Failed to allocate tx descriptors: -12` | `dtoverlay=pcie-32bit-dma-pi5` fehlt in `config.txt` (Schritt 2) – die Karte kann nur 32-Bit-DMA |
| `its-ocb`: `Operation not possible due to RF-kill` | `rfkill list`: Soft blocked. NetworkManager sperrt bei „WLAN aus“ alle WLAN-Funkgeräte, auch nicht verwaltete: `nmcli radio wifi on` (setzt das Playbook) |
| TX-Zähler von `its0` steigt | IPv6/ARP auf `its0` aktiv: `/usr/lib/sysctl.d/70-its-ocb.conf` fehlt oder `its-ocb-setup` lief nicht. `ip addr show its0` darf keine Adresse zeigen |
| `ocb join` → `Invalid argument` | Kanal gesperrt (siehe oben) oder Interface nicht down/up |
| `tcpdump` still | keine Sender in Reichweite, Antenne prüfen |
| Anzeige „kein GNSS-Fix“ | `cgps` prüfen, Antenne mit freier Sicht |
| RX zählt, CAM bleibt 0 | Pakete kommen an, werden aber nicht dekodiert: `journalctl -u its-rx` und `routerDrops` in den Stats prüfen |

Für die Fehlersuche bitte diese Ausgaben mitschicken:

```bash
uname -r; iw reg get; iw dev; dmesg | grep -iE 'ath|regulatory|cfg80211'; journalctl -u its-ocb -u its-rx --no-pager -n 50
```
