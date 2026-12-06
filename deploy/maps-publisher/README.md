# Karten-Verteilung ausrollen (maps-publisher)

Diese Datei richtet sich an das Deployment (`pedalfunk-infra`). Sie beschreibt, was auf dem Docker-Host laufen muss,
damit die App Karten herunterladen kann. Hintergrund und Dateiformat: [docs/karten-verteilung.md](../../docs/karten-verteilung.md).

> **Stand 2026-10-11.** Geprüft ist das Image mit einem lokalen Garage v2.4.1 (dieselbe Version wie im Infra-Projekt)
> und dem Liechtenstein-Auszug: Bucket-Einrichtung mit den Befehlen unten, kompletter Lauf, Auslieferung über die
> Bucket-Website mit Range-Anfragen, Upload einer 40-MB-Datei in mehreren Teilen, Wiederholungslauf und Verlust des
> Volumes. **Nicht** geprüft: der Lauf auf `pedalfunk1`, der volle DACH-Auszug in diesem Image, der Weg über Traefik
> und der systemd-Timer. Die App lädt noch nichts herunter – die Ablage kann vorab stehen.

## Was läuft wo

```
                 monatlich (systemd-Timer)
Geofabrik ──────► maps-publisher ──────► Garage-Bucket ──────► Traefik ──────► App
 OSM-Auszug        Einmal-Lauf            pedalfunk-maps        https://mapdownload.pedalfunk.app/v2/index.json
 (6 GB, https)     baut, signiert,        als Bucket-Website    und …/v2/<Region>-<Hash>.cbrm
                   lädt hoch              (nur lesend)
```

- **`maps-publisher`** ist kein Dienst. Der Container läuft einmal durch und endet. Er veröffentlicht keinen Port
  und braucht keine Traefik-Labels.
- **Ausgeliefert** wird direkt aus Garage, als Bucket-Website. Ein eigener Webserver ist nicht nötig.
- **Öffentlich lesbar** ist nur, was unter dem Website-Hostnamen liegt. Die S3-API verlangt weiter Zugangsdaten.

## Was das Infra-Projekt braucht

| Was | Woher | Geheim |
|---|---|---|
| Image `…/pedalfunk-maps-publisher:<hash>` | `tools/maps-publisher/push-image.sh` in diesem Repository, nennt am Ende den Tag | nein |
| Hostname der Karten (`maps_host`) | `mapdownload.pedalfunk.app`, siehe [Hostname](#hostname) | nein |
| Bucket `pedalfunk-maps` mit Website-Freigabe und Alias | einmalig von Hand in Garage, siehe [Garage einrichten](#garage-einrichten) | nein |
| S3-Zugangsschlüssel für den Bucket | dabei erzeugt | **ja** (Vault) |
| Privater Signaturschlüssel `private.pem` | einmalig in diesem Repository erzeugt, siehe [Signaturschlüssel](#signaturschlüssel) | **ja** (Vault) |
| Login für die Registry | wie bei der Website (`vault_docker_registry_logins`) | **ja** (Vault) |

Vorlagen liegen neben dieser Datei:

- `docker-compose.example.yml` und `.env.example`: der Stack, wie bei der Website als Muster für die Rolle.
- `maps-publisher.service.example` und `maps-publisher.timer.example`: der Takt.

### Vorschlag für die Rolle

Analog zu `pedalfunk_website`. Die Namen sind ein Vorschlag, keine Vorgabe:

| Variable | Bedeutung | Beispiel |
|---|---|---|
| `maps_image_repository` | Image ohne Tag | `rg.fr-par.scw.cloud/…/pedalfunk-maps-publisher` |
| `maps_image_tag` | Commit-Hash aus diesem Repository | `a1b2c3d` |
| `maps_host` | Hostname der Bucket-Website, zusätzlich in `garage_web_hosts` | `mapdownload.pedalfunk.app` |
| `maps_s3_bucket` | Name des Buckets | `pedalfunk-maps` |
| `maps_schedule` | `OnCalendar` des Timers | `*-*-02 03:17` |
| `vault_maps_s3_access_key_id`, `vault_maps_s3_secret_access_key` | Zugang zum Bucket | |
| `vault_maps_signing_key` | Inhalt von `private.pem`, mehrzeilig | |

Aufgaben der Rolle:

1. Verzeichnis `/srv/docker/container-configs/maps-publisher/` (root, `0750`).
2. `docker-compose.yml` aus der Vorlage, `.env` mit den Werten (`0600`, enthält den S3-Schlüssel).
3. `map-key.pem` aus dem Vault: Eigentümer **`10001:10001`**, Modus **`0400`**. Der Container läuft als UID 10001.
4. Image ziehen (`docker compose pull`). **Nicht** `up -d`: Es gibt keinen Dienst.
5. `maps-publisher.service` und `.timer` nach `/etc/systemd/system/`, `daemon-reload`, Timer aktivieren.
6. Prüfen: `docker compose run --rm maps-publisher check` muss mit 0 enden.

Der erste Kartenbau gehört nicht in den Ansible-Lauf (dauert zu lange), sondern von Hand oder über den Timer.

## Hostname

Festgelegt am 2026-10-11: **`mapdownload.pedalfunk.app`**. Die App bekommt die Adresse
`https://mapdownload.pedalfunk.app/v2/index.json` fest eingebaut. Der Hostname muss deshalb dauerhaft bleiben,
auch wenn der Speicherdienst dahinter einmal wechselt.

- DNS-Eintrag auf den Host.
- Hostname in `garage_web_hosts` (`group_vars/docker_hosts/vars.yml`), dann `--tags garagehq`.
  Traefik stellt dafür ein eigenes Zertifikat aus; wegen `sniStrict` ist der Host erst danach erreichbar.
- Der Bucket bekommt einen globalen Alias gleich dem Hostnamen (nächster Abschnitt).

## Garage einrichten

Einmalig auf dem Host. Der Hostname im letzten Befehl muss der aus `garage_web_hosts` sein.

```bash
docker exec garagehq /garage bucket create pedalfunk-maps
docker exec garagehq /garage key create maps-publisher
docker exec garagehq /garage bucket allow --read --write pedalfunk-maps --key maps-publisher
docker exec garagehq /garage bucket website --allow pedalfunk-maps
docker exec garagehq /garage bucket alias pedalfunk-maps mapdownload.pedalfunk.app

# Zugangsdaten für den Vault ("Key ID" und "Secret key")
docker exec garagehq /garage key info maps-publisher --show-secret
# Kontrolle: "Website access: true", beide Namen unter "Global aliases", Schlüssel mit "RW"
docker exec garagehq /garage bucket info pedalfunk-maps
```

- Der Schlüssel darf nur diesen einen Bucket und braucht kein Recht, Buckets anzulegen.
- Ohne die Website-Freigabe antwortet der Website-Port mit 404, auch wenn der Alias stimmt.

## Signaturschlüssel

Die App vertraut einem Index nur, wenn er mit diesem Schlüssel signiert ist. Ihr öffentlicher Teil wird in die App
eingebaut.

- **Erzeugen (einmalig, im Fachprojekt):**
  `docker compose run --rm publish-maps bash tools/map-key/generate-key.sh` → `build/map-key/private.pem` und `public.b64`.
- **`private.pem`** gehört verschlüsselt in den Vault und als Datei auf den Host. In kein Image, in kein Repository
  im Klartext.
- **`public.b64`** bleibt im Fachprojekt für den App-Build. Das Deployment braucht ihn nicht.
- **Der Vault ist die einzige Sicherung dieses Schlüssels.** Die App vertraut daneben einem Reserveschlüssel,
  der offline beim Projekt liegt und **nicht** in diesen Vault gehört. Geht der Schlüssel hier verloren oder muss
  er ersetzt werden, liefert das Fachprojekt den Reserveschlüssel als neuen Wert für den Vault; die ausgelieferten
  Apps nehmen ihn sofort an. Erst wenn beide verloren sind, braucht es eine neue App-Version.
  (Solange die App noch keinen Reserveschlüssel eingebaut hat, gilt das Alte: Verlust heißt neue App-Version.)
- Ein Schlüssel für Tests darf nie in den Bucket schreiben, aus dem echte Apps laden.

## Ressourcen

Gemessen mit dem vollen DACH-Auszug auf einem Notebook mit 16 Kernen (`docs/karten-verteilung.md`). Auf dem
Docker-Host ist die Laufzeit unbekannt.

| | |
|---|---|
| Arbeitsspeicher | Spitze 2,6 GB |
| Laufzeit | rund 5 Minuten Download und Filtern, 11 Minuten Kartenbau |
| Volume `maps-publisher-cache` | dauerhaft rund 8 GB (Auszug 6,2 GB, gefilterte Straßen 1,7 GB). Während eines neuen Downloads liegt der alte Auszug noch daneben: **Spitze rund 14,5 GB** |
| Volume `maps-publisher-store` | 311 MB für 52 Regionen, mit abgelösten Dateien in der Karenzzeit bis etwa das Doppelte |
| Garage-Bucket | wie `maps-publisher-store` |
| Netz, ausgehend | `download.geofabrik.de` per HTTPS (6,2 GB je neuem Auszug) |

- Der Container läuft mit `read_only`, ohne Capabilities und als UID 10001. Schreibend braucht er nur die beiden
  Volumes und `/tmp` (tmpfs).
- Eine Begrenzung des Arbeitsspeichers sollte deutlich über der gemessenen Spitze liegen. Wo der Kartenbau
  tatsächlich abbricht, ist nicht ausprobiert.

## Netz

Die Vorlage hängt den Container in das Netz `traefik` und spricht Garage direkt an: `http://garagehq:3900`.

- **Warum ohne TLS:** Der Weg bleibt im Docker-Netz auf dem Host. So hängt der Kartenbau nicht an Traefik, am
  Zertifikat oder an einer Verbindung des Hosts zu sich selbst über die öffentliche Adresse.
  `MAPS_S3_ALLOW_HTTP=1` erlaubt genau das; ohne die Variable lehnt das Image einen `http://`-Endpunkt ab.
- **Alternative:** `MAPS_S3_ENDPOINT=https://<garage_s3_host>` und `MAPS_S3_ALLOW_HTTP` leer. Dann genügt jedes Netz
  mit Weg nach draußen. Nicht geprüft.
- Der Container braucht den Weg ins Internet (OSM-Auszug). Ins interne Netz hinter `dmz` muss er nicht.
- Es wird immer Path-Style benutzt (`<Endpunkt>/<Bucket>`), passend zur Garage-Rolle.

## Erster Lauf und Kontrolle

```bash
cd /srv/docker/container-configs/maps-publisher

docker compose run --rm maps-publisher check
# Bucket erreichbar, 0 Objekt(e) unter v2/

systemctl start maps-publisher.service        # oder: docker compose run --rm maps-publisher
journalctl -u maps-publisher.service -f
# … Geändert: AT-1, AT-2, …
# Abgleich fertig: 52 hochgeladen, 0 gelöscht, Index neu

curl -sI https://mapdownload.pedalfunk.app/v2/index.json
# HTTP/2 200, content-type: application/json, cache-control: no-cache

systemctl list-timers maps-publisher.timer
```

Zum Ausprobieren ohne 6 GB Download: in der `.env` `MAPS_SOURCE_URL` auf den Liechtenstein-Auszug und
`MAPS_REGIONS=LI` setzen – **mit eigenem Bucket oder `MAPS_S3_PREFIX`**. Der Index enthält danach nur die gebauten
Regionen; im echten Bucket verschwänden damit alle anderen.

Was die Auslieferung zeigen muss (so gemessen am lokalen Garage):

| Anfrage | Antwort |
|---|---|
| `GET /v2/index.json` | 200, `application/json`, `cache-control: no-cache` |
| `GET /v2/<Region>-<Hash>.cbrm` | 200, `application/octet-stream`, `cache-control: public, max-age=31536000, immutable`, `accept-ranges: bytes` |
| dieselbe Datei mit `Range: bytes=0-99` | 206 mit `content-range` (die App setzt abgebrochene Downloads fort) |
| `GET /` und `GET /v2/` | 404, keine Verzeichnisliste |
| S3-API ohne Zugangsdaten | 403 |

Kartendateien tragen ihren Hash im Namen und ändern sich nie; der Index wird bei jeder Anfrage neu geprüft.
Ein Cache oder CDN davor darf diese Header nicht überschreiben.

## Betrieb

- **Rückgabe:** 0 in Ordnung · 1 Fehler im Lauf (Netz, S3, Kartenbau, paralleler Lauf) · 2 falsche Einstellungen
  (Schlüssel nicht lesbar, Variable fehlt, Endpunkt ohne TLS). Ein fehlgeschlagener Lauf lässt Bucket und Index,
  wie sie waren; der nächste Lauf holt nach.
- **Reihenfolge im Bucket:** erst die Kartendateien, dann der Index, zuletzt das Aufräumen. Der ausgelieferte Index
  nennt deshalb nie eine Datei, die fehlt.
- **Vor dem Hochladen** prüft das Image die Signatur des Index und Größe und SHA-256 jeder Kartendatei. Passt etwas
  nicht, bleibt der Bucket unberührt.
- **Abgelöste Dateien** bleiben `MAPS_KEEP_DAYS` Tage (14) lokal und im Bucket, damit laufende Downloads fertig werden.
- **Fremde Objekte** unter `v2/`, die nicht wie eine Kartendatei heißen, fasst der Abgleich nicht an (er nennt sie im Log).
- **Kein paralleler Lauf:** Ein zweiter beendet sich sofort mit 1.
- **Neue Version:** Tag eintragen, Image ziehen. Der nächste Lauf benutzt sie. Rollback: alter Tag.
- **Ändert sich keine Region,** lädt der Lauf nichts hoch und lässt den Index stehen (gleicher ETag).

### Volumes

| Volume | Verlust bedeutet |
|---|---|
| `maps-publisher-cache` | nichts weiter: Der nächste Lauf lädt den Auszug neu (6,2 GB) |
| `maps-publisher-store` | Der nächste Lauf holt den Index aus dem Bucket zurück und zählt die Seriennummern weiter. Abgelöste Dateien in der Karenzzeit verschwinden dabei sofort aus dem Bucket |
| beide und der Bucket | Neuanfang: alle Seriennummern beginnen bei 1. Die Apps laden trotzdem richtig, entscheidend ist der Hash |

Ein Backup der Volumes ist nicht nötig. Gesichert sein muss allein der Signaturschlüssel (im Vault).

### Was das Image nicht verträgt

- **Anderes Debian als Basis:** Eine andere zlib-Version kann alle Karten-Hashes ändern, ohne dass sich eine Karte
  ändert. Jede App lüde dann alles neu. Das Basis-Image ist deshalb auf `debian:trixie` festgelegt; ein Wechsel ist
  eine bewusste Entscheidung im Fachprojekt.
- **Zwei Schreiber auf einen Bucket** (zwei Hosts, oder Test und Betrieb): Der eine räumt die Dateien des anderen weg.

## Kartenstand mit Ampeln (ab 2026-11-02)

Die Karten führen seitdem die in OpenStreetMap eingetragenen Ampeln. Die App braucht sie, um eine per
MAPEM gehörte Kreuzung einer Ebene zuzuordnen: Liegt die Kreuzung auf einer Brücke über dem eigenen
Radweg, ist es nicht die eigene Ampel, und die MAPEM selbst tragen keine Höhe. Hintergrund:
[docs/ampeln.md](../../docs/ampeln.md), Abschnitt „Kreuzung auf einer Brücke".

**Fürs Deployment ändert sich nur eines:** neues Image ziehen und einen Lauf anstoßen. Danach tragen
alle Regionen Ampeln, die Hashes ändern sich, die Apps laden die Karten einmalig neu (DACH rund
311 MB). Index, Signatur, Bucket-Aufbau und Abläufe bleiben, wie sie sind.

### Wenn der Kartenbau dort selbst gepflegt wird

Dann reichen diese Angaben, um ihn nachzuziehen. Erzeugende Seite ist
`tools/roadmap/roadmap.py` und `tools/roadmap/build_roadmap.py` im Fachprojekt.

**Welche Knoten zählen** (OSM):

| Bedingung | Beispiel |
|---|---|
| `highway=traffic_signals` | Ampel an der Fahrbahn |
| `crossing=traffic_signals` | ampelgeregelte Furt |
| `crossing:signals=yes` | neueres Tagging derselben Furt |
| `crossing_ref=pelican` | älteres Tagging derselben Furt |

**Die Ebene steht nicht am Knoten**, sondern am Weg, an dem er hängt: das `layer`-Tag des Wegs, sonst
+1 bei `bridge`, −1 bei `tunnel`. Hängt ein Knoten an mehreren Wegen, gilt der erste mit einer Ebene
ungleich null. In einer PBF-Datei kommen Knoten vor Wegen, ein Durchlauf genügt also: erst die
Ampelknoten sammeln, dann beim Durchlauf der Wege ihre Ebene nachtragen.

**Der Filter muss die Knoten behalten.** `osmium tags-filter --output … w/highway` nimmt die von den
Wegen referenzierten Knoten samt ihren Tags mit – mit `-R`/`--omit-referenced` fielen die Ampeln weg.

**Dateiformat.** Der Kopf bleibt 16 Byte, das bisher reservierte Byte 9 wird zum Kennzeichen:

```
Kopf:  "CBRM2\0\0\0" (8) | u8 Zoom | u8 Kennzeichen | 2 Byte reserviert | u32 Anzahl Kacheln
       Kennzeichen Bit 0 = die Kacheln führen Ampeln
```

Je Kachel steht der Ampelblock **hinter** den Linienzügen, innerhalb derselben zlib-Kompression:

```
u16 Anzahl Linienzüge | Linienzüge … | u16 Anzahl Ampeln | je Ampel: u16 x, u16 y, i8 Ebene
```

- `x`, `y` sind lokale Kachelkoordinaten wie bei den Linienzügen (0…4095, Zoom 14).
- Die Ebene ist ein vorzeichenbehaftetes Byte (−8…7 genügt; Tunnel sind negativ).
- **Auch Kacheln ohne Linienzüge können Ampeln tragen** – dann steht `0` als Zahl der Linienzüge davor.
  Wer die Kacheln aus den Wegen ableitet, muss die Kachelmenge um die der Ampeln erweitern.
- Ein leerer Block (`0` Ampeln) ist zulässig und kostet zwei Byte.

**Warum hinten:** Leser, die nach dem letzten Linienzug aufhören, überlesen den Block. Die Android-App,
die Browser-Anzeige und ältere its-rx-Stände lesen solche Karten unverändert – ein Versionswechsel
hätte sie ausgeschlossen. Umgekehrt erkennt ein neuer Leser am fehlenden Kennzeichen, dass eine ältere
Karte nichts über Ampeln weiß; das ist etwas anderes als „hier ist keine Ampel".

**Bitte beachten:** zlib-Stufe 9 und sonst unveränderte Erzeugung, sonst ändern sich alle Hashes
(siehe „Was das Image nicht verträgt").

### Prüfen, ob eine Karte Ampeln führt

```bash
python3 - <<'EOF'
import struct, sys, zlib
path = "dist/DE-NW-....cbrm"
with open(path, "rb") as f:
    magic, zoom, flags, count = struct.unpack("<8sBB2xI", f.read(16))
    print(magic, "Zoom", zoom, "Ampeln im Format:", bool(flags & 1), "Kacheln", count)
EOF
```

Zum Gegenlesen einer einzelnen Kachel samt Ampeln gibt es im Fachprojekt
`read_tile(pfad, x, y, with_signals=True)` in `tools/roadmap/roadmap.py`.

Erwartungswerte aus dem ersten Lauf über NRW (Stand 2026-11-02): **76 750 Ampeln**, Karte 30,62 MB
statt 30,30 MB – also rund ein Prozent mehr.
