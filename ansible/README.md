# Pi-Einrichtung per Ansible

Automatisiert `docs/pi-test.md`:
- **Pakete:** its-rx und der ITS-Kernel.
- **Boot:** `config.txt` (PCIe, optional WLAN aus, UART/PPS), Regdomain in `cmdline.txt`.
- **Kernel:** Aktivierung per `tryboot` bzw. dauerhaft.
- **GNSS:** gpsd, chrony, Rate beim Start setzen.
- **Bluetooth:** BlueZ auf LE, PSK nach `/etc/credstore`.
- **its-rx:** `its-rx.conf`, OCB-Interface, Dienste.

> Stand: gegen einen echten Pi 5 (Pi OS trixie) gelaufen, auch wiederholt (idempotent).
> Ohne ath9k-Karte und ohne GNSS-Stick getestet; diese beiden Teile werden erst mit der Hardware wirksam.

## Voraussetzungen

**Auf dem Pi:** Raspberry Pi OS **trixie, 64 Bit**, SSH-Zugang mit sudo.

### SD-Karte frisch aufsetzen

Mit dem **Raspberry Pi Imager** schreiben und dabei die Einstellungen („OS-Anpassung“) setzen. Dann startet der Pi
ohne Einrichtungs-Assistenten und ist sofort per SSH erreichbar:

| Einstellung | Wert |
|---|---|
| Image | Raspberry Pi OS **Lite** (64 Bit) – ein Desktop wird nicht gebraucht, auch nicht für die Anzeige |
| Benutzer | eigener Benutzername mit Passwort (nicht root) |
| SSH | aktivieren, „nur Public-Key“, eigenen Schlüssel eintragen |
| Hostname | beliebig – das Playbook setzt mit `its_pi_hostname: auto` einen eindeutigen |
| WLAN | leer lassen (der Pi hängt am Kabel, das Playbook schaltet das eingebaute WLAN ab) |

Der Imager übergibt diese Einstellungen an cloud-init, das sie beim ersten Start anwendet. Das Playbook schaltet
cloud-init danach ab (`its_pi_cloud_init_disabled`), weil es sonst bei jedem Start `/etc/hosts` mit dem Namen aus dem
Imager überschreibt. Wieder einschalten: Variable auf `false` setzen oder `/etc/cloud/cloud-init.disabled` löschen.

Ohne diese Einstellungen gibt es auf einem frischen Image keinen Benutzer und kein SSH – dann fragt der Pi am
Bildschirm danach, bevor irgendetwas anderes geht.

Nach einer Neuinstallation hat der Pi einen neuen SSH-Host-Schlüssel und kennt das Smartphone nicht mehr:

- Alten Eintrag aus `~/.ssh/known_hosts` entfernen (`ssh-keygen -R <name oder adresse>`) und einmal neu verbinden.
- In der App „Neu koppeln“ wählen und in den Bluetooth-Einstellungen des Smartphones das alte Gerät entfernen.

**Auf dem Entwicklungsrechner** (alles im Container):

```bash
docker compose run --rm build-arm64                                      # dist/its-rx_*_arm64.deb
docker compose run --rm build-kernel                                     # dist/linux-image-its-rpi5_*_arm64.deb
docker compose run --rm build-native bash tools/ble-psk/generate-psk.sh  # build/ble/psk.hex (einmalig!)
```

Das Playbook nutzt den **SSH-Agent** des Hosts (`SSH_AUTH_SOCK`) und deine `~/.ssh/known_hosts`:

```bash
ssh-add ~/.ssh/id_ed25519      # falls der Agent den Schlüssel noch nicht hat
ssh pi@<pi>                    # einmal verbinden, damit der Host-Key in known_hosts steht
```

Ohne laufenden Agent den Schlüssel für den einen Lauf read-only durchreichen:

```bash
docker compose run --rm -v "$HOME/.ssh/id_ed25519:/tmp/.ssh/id_ed25519:ro" ansible ansible-playbook site.yml
```

## Konfiguration

```bash
cp ansible/inventory.example.ini ansible/inventory.ini                 # Adresse/Benutzer des Pi (lokal, nicht im Git)
```

Abweichungen von den Defaults kommen in `group_vars/pi.yml`. Die Datei ist versioniert, also **keine Geheimnisse
hinein**. Falls später welche nötig werden: mit `ansible-vault` verschlüsselt in `group_vars/pi/vault.yml`.

Alle Variablen mit Erklärung stehen in `roles/its_pi/defaults/main.yml`. Die wichtigsten:

| Variable | Default | Bedeutung |
|---|---|---|
| `its_pi_kernel_activation` | `tryboot` | `none` / `tryboot` (einmaliger Test) / `permanent` |
| `its_pi_reboot` | `false` | nach Boot-Änderungen automatisch neu starten (bei `tryboot` mit `reboot '0 tryboot'`) |
| `its_pi_disable_onboard_wifi` | `true` | eingebautes WLAN aus – der Pi ist dann **nur per Kabel** erreichbar |
| `its_pi_gnss_device` | `/dev/ttyACM0` | u-blox direkt per USB; `/dev/ttyUSB0` bei USB-Seriell-Wandler |
| `its_pi_gnss_pps_gpio` | leer | z.B. `18`, wenn PPS verdrahtet ist |
| `its_pi_ble_psk_file` | `build/ble/psk.hex` | muss derselbe PSK wie im App-Build sein |
| `its_pi_map_file` | leer | Straßenkarte (`dist/nrw.cbrm`) für „an der nächsten Einmündung“, siehe `docs/karte.md` |
| `its_pi_ocb_rx_chainmask` | leer | Empfangsketten: leer = alle, `1` = nur Port 1. Mit nur einer Antenne an Port 1 rund 2 dB besser |
| `its_pi_journal_persistent` | `true` | Systemjournal über Neustarts behalten (höchstens `its_pi_journal_max_use`, Default `200M`), z.B. für die Logs von its-rx nach einer Testfahrt |

### Test ohne Funkkarte (MQTT-Brücke)

Solange die ath9k-Karte fehlt, kann der Pi echte Frames eines entfernten Empfängers per MQTT bekommen
(siehe `docs/mqtt-bridge.md`). Die Einstellungen sind persönlich und gehören nicht ins Git:

```bash
cp ansible/host_vars/its-pi.example.yml ansible/host_vars/its-pi.yml   # Broker, Topic, Benutzer, feste Position
mkdir -p build/mqtt && install -m 600 /dev/null build/mqtt/password    # dann das Passwort eintragen
docker compose run --rm ansible ansible-playbook site.yml --tags mqtt_bridge,its_rx
```

- Die Brücke legt ein veth-Paar `its0`/`its0-feed` an. **Vor dem Einbau der Funkkarte abschalten**
  (`its_pi_mqtt_bridge_enabled: false`, Playbook laufen lassen), sonst ist der Name `its0` belegt.
- `its_pi_rx_positioning: static` setzt eine feste Position. Die Smartphone-Position wird dann ignoriert –
  für Fahrten wieder auf `auto` stellen.

### Display am Pi (Kiosk)

Mit `its_pi_kiosk_enabled: true` zeigt ein angeschlossenes Display die Anzeige von its-rx: Chromium im Kiosk-Modus
unter `cage`, direkt auf der Konsole und ohne Desktop.

- Der Browser läuft unter `its_pi_kiosk_user` (Standard: der Benutzer aus dem Inventory, nicht root).
- Ein vorhandener Desktop samt Anmeldebildschirm wird abgeschaltet, damit er dem Kiosk nicht den Bildschirm wegnimmt.
- Ein Touchscreen wird standardmäßig ignoriert (`its_pi_kiosk_disable_touch`). Mit Touch gibt es unten rechts
  „⚙ Einstellungen“: Rolle, Richtungsangaben und die Bluetooth-Kopplung der App (öffnen, löschen).
- Im Browser am Pi gibt es keine Straßenkarte; die zeigt nur die App.

### Mitschnitt (Testfahrten)

Mit `its_pi_record_enabled: true` schneidet `its-record.service` alles mit, was `its0` empfängt, dazu GNSS-Spur und
Signalstärke je Sender und Antenne. Reiner Empfang, standardmäßig aus. Details: `docs/mitschnitt.md`.

## Ausführen

```bash
docker compose run --rm ansible ansible-playbook site.yml --check --diff   # Probelauf
docker compose run --rm ansible ansible-playbook site.yml                  # einrichten
docker compose run --rm ansible ansible-playbook site.yml --tags its_rx    # nur einen Bereich
```

Tags: `system`, `packages`, `boot`, `kernel`, `gnss`, `bluetooth`, `its_rx`, `kiosk`, `mqtt_bridge`, `record`, `scenario`.

## Empfohlener Ablauf

1. **Ersteinrichtung** mit den Defaults: PCIe an, ITS-Kernel installiert, `tryboot.txt` vorbereitet, Stock-Kernel bleibt aktiv.
   Danach auf dem Pi einmal `sudo reboot '0 tryboot'` ausführen (oder `its_pi_reboot=true` setzen).
2. **Prüfen** nach `docs/pi-test.md`, Schritt 5–7: `uname -r` endet auf `-its+`, `iw reg get`, OCB auf 5900 MHz.
   Der nächste normale Neustart landet wieder im Stock-Kernel.
3. **Dauerhaft umstellen:** `its_pi_kernel_activation: permanent` in `group_vars/pi.yml` und Playbook erneut laufen lassen.
4. **Eingebautes WLAN** ist standardmäßig aus (`its_pi_disable_onboard_wifi`) – der Pi ist danach nur per Kabel erreichbar.
   Die ath9k-Karte heißt per udev-Regel immer `its0`, unabhängig davon.

## Hinweise

- **Wiederholbar:** Das Playbook ist idempotent. Neu gebaute Pakete gleicher Version werden per `dpkg -i` neu eingespielt.
  Für its-rx merkt sich das Playbook die Prüfsumme des installierten Pakets (`/var/cache/its-pi/its-rx.installed`),
  ein abgebrochener Lauf holt die Installation beim nächsten Mal nach.
- **Boot-Dateien:** `/boot/firmware` ist FAT. Das Playbook setzt dort bewusst keine Rechte oder Eigentümer.
- **Geheimnisse:** Der PSK wird mit `no_log` übertragen und liegt auf dem Pi nur root-lesbar unter `/etc/credstore/ble-psk`.
- **Lokaler Test ohne Pi:**
  `docker compose run --rm ansible ansible-playbook -i localhost, -c local tests/render.yml` rendert die Templates und prüft die cmdline-Logik.
