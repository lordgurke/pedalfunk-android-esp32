# Karten-Verteilung

Stand: 2026-10-11. Der Kartenbau mit Regionen und signiertem Index ist umgesetzt (Schritt 1, siehe
[Bedienung](#bedienung)), ebenso ein eigenständiges Image für den Betrieb, das die Ablage mit einem S3-Bucket
abgleicht (siehe [Betrieb mit S3](#betrieb-mit-s3)). Ausgerollt ist es noch nicht. App und Pi sind Konzept:
Dort wird eine Karte weiter von Hand importiert (`docs/karte.md`). Das Konzept für beide ist am 2026-10-11
überarbeitet worden: zwei Schlüssel in der App, der Pi lädt selbst, wenn er Internet hat.

> Geprüft mit einem Lauf über das ganze DACH-Gebiet (Datenstand 2026-10-06), mit Wegwerf-Schlüssel und
> Test-Ablage. Eine Ablage mit dem echten Schlüssel gibt es noch nicht.

## Ziel

- Ein Container baut die Karten regelmäßig neu und legt sie zum Download ab.
- Die App lädt Regionen per HTTPS und hält sie aktuell.
- Der Pi bekommt von der App gesagt, welche Karten er braucht. Mit Internet lädt er sie selbst,
  ohne bekommt er sie von der App über Bluetooth LE.

## Entscheidungen

| Thema | Entscheidung |
|---|---|
| Gebiet | DACH mit Liechtenstein |
| Aufteilung | Bundesländer (DE, AT), Kantone (CH), Liechtenstein als Ganzes, zusammen 52 Regionen |
| Regions-ID | ISO 3166-2 (`DE-NW`, `AT-6`, `CH-ZH`), für Liechtenstein `LI`, zugleich Dateiname |
| Ablage | Der Bau schreibt in ein Verzeichnis. Im Betrieb gleicht das Image `maps-publisher` es mit einem S3-Bucket ab, der als Bucket-Website ausliefert; lokal liefert ein Webserver-Container das Verzeichnis aus |
| Takt | Einmal-Lauf, den Takt gibt der Host vor. Empfohlen: monatlich |
| Änderungserkennung | SHA-256 der Kartendatei. Die Seriennummer dient nur der Anzeige |
| Quelle | Ein DACH-Auszug von Geofabrik für alle vier Staaten |
| Integrität | Index mit Ed25519 signiert, geprüft wird nur in der App. Der Pi vertraut der angemeldeten App und prüft nur den SHA-256, den sie ihm nennt |
| Schlüssel | Die App vertraut zwei Schlüsseln, benutzt wird einer. Der zweite liegt offline als Reserve. Keine Schlüsselliste zum Nachladen |
| Pi-Inhalt | Der Pi spiegelt alle Regionen der App, keine Auswahl je Region |
| Weg zum Pi | Die App schickt die Bestellung (Datei, Größe, SHA-256) über BLE. Die Daten holt der Pi per HTTPS, wenn er Internet hat; sonst kachelweise über BLE |

## Bedienung

Einmalig den Schlüssel für die Signatur erzeugen und die Ablage anlegen:

```bash
docker compose run --rm publish-maps bash tools/map-key/generate-key.sh   # -> build/map-key/
mkdir -p dist/maps                                                          # oder MAPS_DIR in .env
```

- `build/map-key/private.pem` bleibt beim Kartenbau und gehört in kein Repository und kein Image.
- `build/map-key/public.b64` ist der öffentliche Schlüssel (32 Byte, base64) für den App-Build.
- Das Skript überschreibt einen vorhandenen Schlüssel nicht. Ein Schlüssel, den die ausgelieferten Apps nicht
  kennen, macht den Index für sie ungültig – deshalb der Reserveschlüssel, siehe
  [Zwei Schlüssel in der App](#zwei-schlüssel-in-der-app).

Karten bauen und ablegen, danach ausliefern:

```bash
docker compose run --rm publish-maps     # lädt den DACH-Auszug (6,2 GB, bleibt in build/maps/)
docker compose --profile maps up -d      # http://127.0.0.1:8090/v2/index.json
```

Regelmäßig per Cron oder systemd-Timer auf dem Host, zum Beispiel monatlich:

```cron
17 3 2 * *  cd /pfad/zum/projekt && docker compose run --rm publish-maps
```

Einstellungen in `.env` (siehe `.env.example`):

| Variable | Bedeutung | Ohne Angabe |
|---|---|---|
| `MAPS_DIR` | Ablage auf dem Host, muss existieren und beschreibbar sein | `./dist/maps` |
| `MAPS_SOURCE_URL` | OSM-Auszug (PBF, https) | DACH von Geofabrik |
| `MAPS_REGIONS` | nur diese Regionen bauen, durch Komma getrennt | alle 52 |
| `MAPS_KEEP_DAYS` | so lange bleiben abgelöste Kartendateien liegen | 14 |
| `MAPS_REFRESH_DAYS` | ein Auszug, der jünger ist, wird nicht neu geladen (0 = immer nachfragen) | 7 |
| `MAPS_SERVER_BIND` | Adresse und Port des Webservers auf dem Host | `127.0.0.1:8090` |

- **Abbruch statt Lücke:** Fehlt eine verlangte Region (Grenze in OSM kaputt, keine Kacheln), bricht der Lauf ab.
  Ablage und Index bleiben, wie sie waren.
- **Kein paralleler Lauf:** Ein zweiter Lauf beendet sich sofort.
- **Download nur bei Bedarf:** Der Auszug bleibt in `build/maps/`. Neu geladen wird er erst, wenn er älter als
  `MAPS_REFRESH_DAYS` Tage ist und auf dem Server ein neuerer liegt. Auch die gefilterten Dateien bleiben liegen.
- **Webserver:** Apache httpd, nur lesend, ohne root. Ausgeliefert werden ausschließlich `index.json` und die
  Kartendateien, nur per GET und HEAD. TLS macht der vorgeschaltete Proxy.
- **Testen mit kleinem Auszug:** `MAPS_SOURCE_URL` auf z.B. den Liechtenstein-Auszug und `MAPS_REGIONS=LI`.
  Dafür eine eigene Ablage nehmen: Der Index enthält danach nur die gebauten Regionen.
- **Tests:** `docker compose run --rm publish-maps python3 -m unittest discover -s tools/roadmap`

Gemessen für das ganze Gebiet (Notebook, 16 Kerne, Datenstand 2026-10-06):

| | |
|---|---|
| Download | 6,2 GB, bleibt in `build/maps/` |
| Filtern (Straßen 1,66 GB, Grenzen 6,7 MB) | zusammen mit dem Download gut 5 Minuten |
| Kartenbau | 11 Minuten, Speicher-Spitze 2,6 GB |
| Ergebnis | 52 Regionen, 311 MB, Index 16 KB |
| Kacheln | 198 967 verschiedene, 8805 Zuordnungen zu einer weiteren Region, alle byte-gleich |
| Größte Regionen | Bayern 48 MB, Baden-Württemberg 33 MB, NRW 30,5 MB |
| Kleinste Regionen | Basel-Stadt 0,16 MB, Liechtenstein 0,23 MB |

Die Kacheln sind byte-gleich zu denen aus `build-map`, soweit dieselben Daten zugrunde liegen (geprüft mit NRW).

## Kartenstand mit Ampeln

Seit dem 2026-11-02 tragen die Karten die in OSM eingetragenen Ampeln (siehe [karte.md](karte.md)).
Für die Verteilung heißt das: Beim nächsten Lauf ändern sich **alle** Regionen, die Apps laden sie
einmalig neu (DACH rund 311 MB). Index, Signatur und Ablauf bleiben unverändert. Was das Deployment
dafür tun muss und wie sich ein Kartenbau außerhalb dieses Projekts nachziehen lässt, steht in
[deploy/maps-publisher/README.md](../deploy/maps-publisher/README.md).

## Betrieb mit S3

Für den Betrieb gibt es ein eigenständiges Image (`docker/maps-publisher`), das ohne das Repository läuft:
Bucket prüfen, Karten bauen, Ablage mit dem Bucket abgleichen. Ausgeliefert wird aus dem Bucket (Garage als
Bucket-Website hinter Traefik), der Webserver-Container oben ist nur noch für die Entwicklung da.

```bash
docker compose --profile build build maps-publisher     # lokal bauen: cits-bicycle/maps-publisher:dev
tools/maps-publisher/push-image.sh                      # in die Registry (MAPS_REPOSITORY in .env), nennt den Tag
```

**Alles zum Ausrollen steht in [deploy/maps-publisher/README.md](../deploy/maps-publisher/README.md)** – geschrieben
für das Infra-Projekt: Variablen, Geheimnisse, Garage-Einrichtung, Timer, Kontrolle, Verhalten bei Fehlern.

- **Abgleich** (`tools/roadmap/s3_sync.py`): erst die Kartendateien, dann der Index, zuletzt das Aufräumen. Vorher
  prüft er Signatur, Größe und SHA-256 der lokalen Ablage; passt etwas nicht, bleibt der Bucket unberührt.
- **Die lokale Ablage bleibt die Quelle.** Der Bucket ist ihr Spiegel, einschließlich der abgelösten Dateien in
  der Karenzzeit. Geht das Volume verloren, holt der nächste Lauf den Index aus dem Bucket zurück.
- **Adresse für die App:** `https://mapdownload.pedalfunk.app/v2/index.json` (festgelegt am 2026-10-11).
- **Tests:** `test_s3_sync.py` läuft ohne Netz gegen einen Bucket im Speicher. Gegen ein echtes Garage ist das
  Image von Hand geprüft, nicht automatisiert.

## Regionen schneiden

Erst kacheln, dann zuordnen (`tools/roadmap/build_regions.py`, `regions.py`):

1. Einen Auszug für das ganze Gebiet laden. Geofabrik bietet DACH als eine Datei an, Liechtenstein liegt darin.
2. Straßen und Grenzen herausfiltern, alle Straßen einmal kacheln (wie `build_roadmap.py`).
3. Flächen der Regionen aus den Grenz-Relationen bilden: `admin_level=4` mit `ISO3166-2`, für Liechtenstein
   `admin_level=2` mit `ISO3166-1=LI`. Stand 2026-10-08 hat jede der 52 Regionen genau eine solche Relation.
4. Jede Kachel allen Regionen zuordnen, deren Fläche sie berührt.
5. Je Region eine CBRM-Datei schreiben.

Der Auszug wird nicht an der Regionsgrenze beschnitten. Sonst wären die Randkacheln beider Nachbarn
unvollständig, und wer nur eine Region geladen hat, sähe in der eigenen Kachel abgeschnittene Straßen.
So liegen Randkacheln vollständig und byte-gleich in beiden Dateien. Weil alles aus einem Auszug kommt, gilt
das auch an den Grenzen zwischen den vier Staaten.

Am Außenrand des Gebiets (z.B. zu den Niederlanden oder Frankreich) endet der Auszug. Randkacheln sind dort
auf der ausländischen Seite leer.

### Abgeschnittene Grenzen

Am Außenrand fehlen dem Auszug auch Grenzwege, die ganz außerhalb liegen. Die Grenze der Region ist dann
kein geschlossener Ring.

- **Lücken werden gerade geschlossen:** Jedes lose Ende wird mit dem nächstgelegenen losen Ende verbunden.
- **Nur wenn wirklich Wege fehlen.** Sind alle Wege da und es ergibt sich trotzdem keine Fläche, ist die
  Grenze in OSM kaputt. Dann bricht der Lauf ab.
- **Jede Lücke steht im Log**, mit Länge und Koordinaten:

  ```
  CH-VD: 5 Grenzwege fehlen im Auszug, 3 Lücken geschlossen
    2.60 km von 46.45443,6.67461 bis 46.45487,6.64061
  ```

- **Stand 2026-10-06:** betroffen ist nur der Kanton Waadt, drei Lücken von zusammen 10,7 km auf der Grenze
  zu Frankreich mitten im Genfersee.
- **Grenze der Methode:** Die gerade Linie ist nicht die echte Grenze. Auf dem Wasser ist das egal. An einer
  stark eingebuchteten Landgrenze könnte der Region eine Randkachel fehlen. Eine neue oder auffällig lange
  Lücke im Log ist deshalb ein Grund, hinzusehen.

Die Namen der Regionen stehen fest in `regions.py` und hängen nicht von OSM ab.

## Index

`<Ablage>/v2/index.json` ist ein Umschlag mit Inhalt und Signatur in einer Datei:

```json
{
 "keyId": "aadf94d51e441710",
 "signature": "<base64, Ed25519 über die UTF-8-Bytes von payload>",
 "payload": "<Index als JSON in einer Zeichenkette>"
}
```

Erst die Signatur prüfen, dann `payload` als JSON lesen:

```json
{
  "schema": 1,
  "generated": "2026-10-07T22:18:55Z",
  "attribution": "© OpenStreetMap-Mitwirkende, Open Database License (ODbL)",
  "format": "CBRM2",
  "zoom": 14,
  "zlib": "1.3.1",
  "regions": [
    {
      "id": "DE-NW",
      "name": "Nordrhein-Westfalen",
      "country": "DE",
      "bbox": [5.8663, 50.3227, 9.4617, 52.5315],
      "file": "DE-NW-5ca3a173d3796543.cbrm",
      "size": 30239086,
      "sha256": "5ca3a173d3796543…",
      "serial": 1,
      "osmTimestamp": "2026-10-02T20:21:34Z",
      "tiles": 15263
    }
  ]
}
```

- **Eine Datei statt Index und getrennter Signatur.** Zwei Dateien lassen sich nicht gemeinsam tauschen und
  altern in Caches verschieden. Die Signatur gilt den Bytes der Zeichenkette, eine Normalform für JSON ist
  damit nicht nötig.
- **`keyId`** sind die ersten 16 Hex-Stellen des SHA-256 über den öffentlichen Schlüssel. Daran erkennt die App
  einen Schlüsselwechsel.
- **`sha256` entscheidet über den Download.** `serial` zählt je Region bei jeder Änderung um eins hoch und dient
  der Anzeige, ebenso `osmTimestamp` (Stand der OSM-Daten).
- **Unveränderter Hash, unveränderter Eintrag.** Der Kartenbau ist bei gleichem Eingang deterministisch
  (Kacheln sortiert, zlib Stufe 9, keine Zeitstempel in der Datei). Ändert sich keine Region, wird auch der
  Index nicht neu geschrieben, sein ETag bleibt.
- **zlib-Version:** Eine andere Version kann alle Hashes ändern, ohne dass sich die Karte ändert. Sie steht
  deshalb im Index. Festgeschrieben ist sie nur über das Basis-Image (`debian:trixie`), siehe offene Punkte.
- **Dateiname mit Hash, Index zuletzt.** Kartendateien heißen `<Region>-<erste 16 Stellen des SHA-256>.cbrm`
  und ändern sich nie, sie sind unbegrenzt cachebar. Der Index wird erst geschrieben, wenn alle Dateien liegen.
- **Karenzzeit:** Abgelöste Dateien bleiben `MAPS_KEEP_DAYS` Tage ab der Ablösung liegen, damit laufende
  Downloads fertig werden.
- **Formatversion im Pfad** (`/v2/`). Ein späteres CBRM3 bekommt einen eigenen Pfad, alte Apps und Pis laden
  weiter v2.
- **Lizenz:** Der ODbL-Hinweis steht im Index und bleibt in der App sichtbar.

### Signatur

- Privater Schlüssel nur beim Kartenbau, nie im Git (wie der BLE-PSK), siehe [Bedienung](#bedienung).
- Die App prüft die Signatur des Index, danach jede Kartendatei gegen den SHA-256 aus dem Index.
- Grund: Die Karte entscheidet über Warnungen. Ein falsches Brücken-Kennzeichen unterdrückt eine echte
  Warnung (`docs/karte.md`).

#### Zwei Schlüssel in der App

Die App bekommt zwei öffentliche Schlüssel eingebaut und nimmt einen Index an, der mit einem von beiden
signiert ist. Welcher es war, sagt `keyId` im Umschlag.

| | Aktiver Schlüssel | Reserveschlüssel |
|---|---|---|
| Liegt | auf dem Server, der die Karten baut | offline, an einem anderen Ort als der aktive |
| Unterschreibt | jeden Index | nichts, solange der aktive gilt |
| Erzeugen | `docker compose run --rm publish-maps bash tools/map-key/generate-key.sh` | derselbe Befehl mit Zielverzeichnis, z.B. `… generate-key.sh /workspace/build/map-key-reserve` |

- **Wechsel:** Ist der aktive Schlüssel verloren oder nicht mehr vertrauenswürdig, bekommt der Server den
  Reserveschlüssel. Alle ausgelieferten Apps nehmen den Index sofort an, ein App-Update eilt nicht.
- **Danach** kommt mit dem nächsten App-Update ein neuer Reserveschlüssel dazu, der alte aktive fliegt heraus.
  Bis dahin gibt es keine Reserve.
- **Keine Schlüsselliste zum Nachladen.** Eine signierte Liste, die Schlüssel ohne App-Update austauscht, wäre
  mehr Mechanik als das Risiko rechtfertigt: Der Server gehört zum Projekt, und eine Manipulation fiele an
  kaputten Signaturen auf. Der Umschlag mit `keyId` lässt eine solche Liste später zu, ohne das Format zu ändern.
- **Grenze:** Wer den Server übernimmt, hat den aktiven Schlüssel und kann gültig signierte falsche Karten
  ausliefern, bis es jemand merkt und gewechselt ist.

#### Der Pi hat keine Schlüssel

Der Pi prüft keine Signatur und liest den Index nie. Er vertraut der angemeldeten App: Sie nennt ihm je Region
Dateiname, Größe und SHA-256, und er nimmt nur an, was genau diesen Hash hat – egal auf welchem Weg es kommt.

- **Warum das genügt:** Die gekoppelte App gibt dem Pi schon heute Position und Rolle vor. Wer die App
  kontrolliert, braucht keine falschen Karten mehr. Ein eigener Vertrauensanker auf dem Pi schützte vor nichts,
  was nicht ohnehin offen ist.
- **Was dadurch entfällt:** Schlüssel im Pi-Paket, ein Schlüsselwechsel auf jedem Pi und jeder Mechanismus,
  Schlüssel von der App zum Pi zu bringen.
- Die Strecke zwischen App und Pi ist durch Kopplung und Challenge-Response geschützt.

## App

Der Download ist umgesetzt (Stand 2026-10-11): per Unit-Test geprüft, die Signaturprüfung auch gegen den
echten Index von `mapdownload.pedalfunk.app`. Am Gerät hat der Nutzer die Liste und einzelne Karten geladen.
Nicht eigens geprüft sind Fortsetzen nach Abbruch, die Rückfrage über Mobilfunk und das Aktualisieren einer Region.

- **Menü → Karten:** „Liste aktualisieren“ holt den Index, darunter stehen die Regionen nach Staat mit Größe und
  Stand: laden, aktualisieren (neuere Fassung verfügbar), abbrechen, löschen.
- **Nur auf Knopfdruck.** Die App lädt weder die Liste noch Karten von selbst. Sie hat dafür jetzt die
  Berechtigung `INTERNET`; vorher sprach sie mit niemandem im Netz.
- **Über Mobilfunk** (als begrenzt gemeldete Verbindung) fragt sie ab 5 MB vorher nach.
- **Fortsetzen:** Ein abgebrochener Download bleibt liegen und geht beim nächsten Versuch dort weiter (HTTP Range).
- **Prüfung:** Signatur des Index, dann Größe und SHA-256 jeder Datei, dann wird sie als Karte geöffnet –
  erst danach ersetzt sie die alte Fassung. Ein Index, der älter ist als der bekannte, wird abgelehnt.
- **Ein Download nach dem anderen.** Er läuft weiter, wenn die Karten-Seite geschlossen wird, und endet mit dem
  Prozess der App.
- **Mehrere Karten als eine** (`MapSet`): die von Hand geladene Datei zuerst, dann die Regionen. Eine Kachel
  kommt aus der ersten Datei, die sie lesbar hat. Dateien mit anderer Zoomstufe oder Formatversion als die
  erste bleiben draußen.
- **Der Import von Hand bleibt** und hat Vorrang. „Importierte Karte löschen“ lässt die Regionen stehen.
- **Ein Schlüssel**, fest im Quelltext (`MapTrust`). Die Liste nimmt weitere auf, siehe
  [Zwei Schlüssel in der App](#zwei-schlüssel-in-der-app); der Reserveschlüssel ist bewusst noch nicht drin.
- **Ed25519 ist in der App selbst umgesetzt** (`Ed25519.kt`, nur Prüfen), statt sich auf die Plattform zu
  verlassen. Getestet gegen RFC 8032, gegen die Umsetzung des JDK und gegen den echten Index.

Die App bestellt beim Pi dieselben Regionen und zeigt, was dort geladen ist, siehe
[Karten auf dem Pi](#karten-auf-dem-pi).

## Karten auf dem Pi

Die App sagt, was der Pi haben soll. Die Daten holt er über den Weg, der gerade geht.

```
App ── BLE: Bestellung (Datei, Größe, SHA-256 je Region) ──► Pi
                                                             ├─ mit Internet:  HTTPS von mapdownload.pedalfunk.app
                                                             └─ ohne:          Kacheln von der App über BLE
App ◄── BLE: Stand je Region (vorhanden, lädt, fehlt) ────── Pi
```

> **Stand 2026-10-11:** Bestellung und Download sind umgesetzt und je Seite per Unit-Test geprüft (Kodierung
> gegen gemeinsame Vektoren, der Lade-Dienst gegen einen lokalen Server). Auf dem Pi ist die Kette ab der
> Auftragsdatei gelaufen: Eine von Hand abgelegte Bestellung für Liechtenstein löste die Path-Unit aus, der
> Lade-Dienst holte die Karte vom echten Server, its-rx lud sie und nannte sie im Status.
> Die Bestellung der App über BLE hat der Nutzer am Gerät geprüft: Die in der App geladenen Regionen lagen
> danach auf dem Pi. Nicht eigens geprüft: Abbestellen (Region in der App löschen), der Abgleich-Schalter,
> ein Pi ohne Netz und das Nachholen über den Timer.

### Bestellung

- Die App schickt je Region ID, Größe und SHA-256 – so, wie sie im geprüften Index stehen (Nachricht `maps`,
  rund 80 Byte je Region). Bestellt wird, was in der App in aktueller Fassung geladen ist.
- **Wann:** je Verbindung einmal und sobald sich in der App etwas ändert. Erst mit geladenem Index: Eine leere
  Bestellung, nur weil die App ihre Liste noch nicht kennt, räumte den Pi sonst leer.
- **Abschaltbar** in der App (Menü → Karten). Dann bleibt auf dem Pi, was dort liegt.
- its-rx prüft die Bestellung (Form von ID und Prüfsumme, Größe, höchstens 64 Regionen, jede nur einmal) und
  legt sie als `/var/lib/its-maps/order/order.json` ab. Sie bleibt dort liegen: Der Pi kann also auch laden,
  wenn die App gerade nicht verbunden ist.
- Im `status` meldet its-rx die Regionskarten, die es geladen hat. Die App zeigt daraus „Auf dem Warner: 2 von 3
  Regionen“ und markiert die Regionen einzeln. Ein „lädt gerade“ gibt es nicht – fehlt eine Karte, lädt der Pi
  noch oder hat kein Netz.
- Ob der Pi Bestellungen annimmt, sagt Bit 4 in `features` des Status. Es ist nur gesetzt, wenn die
  Auftragsdatei eingestellt ist (`[map] order-file`).

### Mit Internet: Download

- **Eigener kleiner Dienst, nicht in its-rx:** `its-map-loader` (Python, nur Standardbibliothek), als eigener
  Benutzer `its-maps`. Der Daemon, der Funkdaten verarbeitet, bekommt keinen HTTP-Client und keine Netzrechte;
  der Lader darf ins Netz und ins Kartenverzeichnis, sonst nichts. its-rx liest das Verzeichnis von selbst neu ein.
- **Ablauf:** Was nicht mehr bestellt ist, wird gelöscht; was fehlt, geladen. Dateien, die nicht wie eine
  Regionskarte heißen (etwa eine von Hand abgelegte), bleiben unangetastet. Ohne Auftragsdatei passiert nichts.
- **Wann er läuft:** sofort bei neuer Bestellung (`its-map-loader.path`), zwei Minuten nach dem Start und danach
  alle 30 Minuten (`its-map-loader.timer`). Ohne Netz ist ein Lauf in Sekunden vorbei.
- **Adresse:** `https://mapdownload.pedalfunk.app/v2/<Datei>` (`ITS_MAPS_URL` in `/etc/its-rx/its-map-loader`).
  Der Dateiname kommt aus der Bestellung und muss dem Muster der Kartendateien entsprechen; etwas anderes
  lädt der Dienst nicht. Umleitungen folgt er nicht.
- **Prüfung:** Größe und SHA-256 aus der Bestellung, erst danach wird die Datei unter ihrem Namen abgelegt.
  Fortsetzen nach Abbruch (HTTP Range).
- **Grenzen:** alle bestellten Karten zusammen höchstens 2 GiB (`ITS_MAPS_MAX_BYTES`), und nach einem Download
  bleiben mindestens 100 MB frei.
- **Einrichten:** per Ansible `its_pi_map_download_enabled: true`. Das setzt in der `its-rx.conf`
  `[map] directory = /var/lib/its-maps` und `order-file = …/order/order.json`, legt die Verzeichnisse an und
  schaltet Path-Unit und Timer ein. Von Hand: dieselben beiden Zeilen,
  `systemd-tmpfiles --create /usr/lib/tmpfiles.d/its-maps.conf`,
  `systemctl enable --now its-map-loader.path its-map-loader.timer`, its-rx neu starten.
- **Nachsehen:** `journalctl -u its-map-loader` (was geladen, gelöscht, noch fehlt).
- **„Internet“ heißt beim heutigen Aufbau Ethernet.** Das eingebaute WLAN schaltet das Playbook ab. Am Rad hat
  der Pi kein Netz, zu Hause am Kabel schon.
- **Uhr:** TLS braucht eine ungefähr richtige Zeit. Mit GNSS und chrony stimmt sie.
- Der Server sieht dabei die Adresse des Pi und welche Regionen er lädt, wie bei der App.

### Ohne Internet: Kacheln über BLE

Der Durchsatz der bestehenden GATT-Strecke ist nicht gemessen. Bei einigen zehn KB/s dauert ein
Bundesland von 30 MB zwischen fünf Minuten und einer halben Stunde. Deshalb kachelweise, und erst als
zweiter Schritt: Karten ändern sich höchstens monatlich, und wer den Pi gelegentlich ans Kabel hängt,
braucht diesen Weg nicht.

1. Die App schickt zur Bestellung einer Region deren Kachelliste (x, y, CRC32; für NRW rund 190 KB).
2. Der Pi antwortet mit den Kacheln, die ihm fehlen oder abweichen.
3. Die App schickt diese Kacheln. Der Pi legt sie in einem Zwischenverzeichnis ab.
4. Der Pi baut aus alter Datei und neuen Kacheln die neue CBRM-Datei, prüft den SHA-256, benennt um und
   öffnet die Karte neu.

- **Dateiformat und Leser bleiben unverändert** (`src/map/road_map.cpp`).
- **Abbruch:** Empfangene Kacheln bleiben liegen, es geht dort weiter.
- **Aktualisierung:** nur geänderte Kacheln. Wie viele das je Monat sind, ist offen.
- **Vorrang:** Warnungen und Lagebild gehen vor. Übertragung gedrosselt, bevorzugt im Stand oder auf
  Knopfdruck.
- **Schutz:** nur nach Challenge-Response. Grenzen für Größe und Anzahl, jede Kachel vor der Annahme
  dekodieren, Obergrenze für den belegten Speicher. Löscht die App eine Region, löscht der Pi sie auch.
- **Reicht GATT nicht:** eigener Datenkanal über L2CAP CoC (Android ab API 29, BlueZ). Deutlich mehr
  Aufwand auf dem Pi, deshalb erst messen.

### Mehrere Regionen in its-rx

Umgesetzt (Stand 2026-10-11, per Unit-Test und mit einem Lauf im Container geprüft, nicht auf dem Pi):

- **`[map] directory`** nennt ein Verzeichnis mit einer `*.cbrm` je Region, zusätzlich zur einzelnen Datei
  (`file`) oder allein. Unterverzeichnisse und andere Endungen zählen nicht.
- **Neu einlesen im Betrieb:** its-rx sieht alle 15 s nach (`rescan-interval`) und sofort auf
  `systemctl reload its-rx`. Neue und geänderte Dateien werden geöffnet, gelöschte geschlossen. Ob sich eine
  Datei geändert hat, entscheiden Größe und Änderungszeit.
- **Ablegen ohne Absprache:** Wer eine Karte ablegt, schreibt sie unter anderem Namen (z.B. `….cbrm.part`) und
  benennt um. its-rx sieht so nie eine halbe Datei, und der Ablegende braucht kein Recht, its-rx etwas zu
  signalisieren.
- **Das Verzeichnis darf leer sein** oder beim Start fehlen: Die Karte kommt dann später dazu.
- **Randkacheln** stehen in beiden Nachbarregionen. Es gilt die erste Datei (nach Namen), die die Kachel lesbar liefert.
- **Abgelehnt** wird, was keine Karte ist oder eine andere Zoomstufe hat als die schon geladenen, und alles über
  64 Dateien hinaus. Das steht einmal im Log und wird erst wieder versucht, wenn sich die Datei ändert.
- Der Status nennt die geladenen Regionskarten; abgelegt werden sie vom Lade-Dienst, siehe oben.

## Offene Punkte

| Punkt | Anmerkung |
|---|---|
| BLE-Durchsatz | Messen, bevor das Protokoll für den Datenweg festgelegt wird. Entscheidet zwischen GATT und L2CAP CoC – und ob sich der Weg neben dem Download überhaupt lohnt |
| Reserveschlüssel | Noch nicht erzeugt. Er darf nicht im selben Vault liegen wie der aktive |
| Pi ohne Kabel | Wer den Pi nie ans Netz hängt, ist bis zum BLE-Datenweg auf den Import von Hand angewiesen. Das WLAN wieder zuzulassen wäre die Alternative |
| Anteil geänderter Kacheln je Monat | Zwei Builds im Abstand vergleichen |
| zlib-Version | Nur über das Basis-Image festgelegt. Ein Sprung auf ein neues Debian kann alle Regionen einmal als geändert melden |
| Öffentliche Schlüssel in der App | Eingebaut ist der aktive (`keyId` `e6f02c24642e1d00`). Der Reserveschlüssel fehlt noch: Bis dahin heißt ein Verlust des aktiven neue App-Version |
| Karten außerhalb DACH | Eigenbau per `build-map` und Import von Hand bleibt der Weg |

## Mögliche Reihenfolge

1. Bau: Regionen schneiden, Index, Signatur, Webserver-Container. **Erledigt.**
2. S3-Sync. **Erledigt** (Image und Deploy-Vorlage; Ausrollen über das Infra-Projekt steht aus).
3. its-rx: mehrere Regionen, Neuöffnen im Betrieb. **Erledigt.**
4. App: mehrere Regionen, Download und Aktualisierung. **Erledigt**, mit einem Schlüssel.
5. Bestellung von der App an den Pi, Lade-Dienst auf dem Pi, Stand je Region zurück an die App.
   **Erledigt** und am Gerät gelaufen.
6. BLE-Durchsatz messen, dann entscheiden, ob der Datenweg über BLE gebaut wird.

Nach Schritt 4 hat die App aktuelle Karten, nach Schritt 5 auch jeder Pi, der gelegentlich am Kabel hängt.
Der Reserveschlüssel kann jederzeit dazukommen: ein Eintrag in `MapTrust` und ein App-Update.
