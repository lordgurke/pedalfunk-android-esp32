# Lizenzen

Das Projekt steht unter der **Apache License, Version 2.0** (Entscheidung vom 2026-10-11).
Rechteinhaber: **Max Grobecker und Pedalfunk-Mitwirkende**.

> Diese Übersicht ist eine technische Bestandsaufnahme, keine Rechtsberatung. Die Spalte „geprüft“ sagt, woher die
> Angabe stammt: aus der Lizenzdatei im verwendeten Stand, oder nur aus dem, was das jeweilige Projekt über sich sagt.

## Was im Repository liegt

| Datei | Zweck |
|---|---|
| `LICENSE` | Lizenztext, unverändert aus `/usr/share/common-licenses/Apache-2.0` (Debian trixie) |
| `NOTICE` | Rechteinhaber, Ausnahmen, enthaltene fremde Werke |
| `deploy/debian/copyright` | Lizenzangaben im Paket `its-rx`, landet in `/usr/share/doc/its-rx/` |
| `tools/license/spdx_headers.py` | prüft die Vermerke in den Quelldateien und trägt sie nach |

### Vermerk in den Quelldateien

Zwei Zeilen, im Kommentarstil der jeweiligen Sprache:

```
SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
SPDX-License-Identifier: Apache-2.0
```

- **Mit Vermerk:** Quelltexte, Skripte, Build- und Compose-Dateien (C++, Kotlin, Python, Shell, JavaScript, CSS,
  HTML, XML, YAML, CMake, Dockerfiles).
- **Ohne Vermerk:** Konfigurationsbeispiele, Vorlagen (`.j2`), systemd-Units, Daten, Testvektoren, Dokumentation.
  Für sie gilt die `LICENSE` an der Wurzel. Ein Kommentar könnte dort in erzeugte Dateien geraten oder das Format
  brechen.
- **Prüfen:** `tools/license/spdx_headers.py` listet Dateien ohne Vermerk (Rückgabe 1), `--fix` trägt ihn nach.
  In keinen Build und keinen Hook eingebunden.

### Ausnahmen

| Pfad | Lizenz | Warum |
|---|---|---|
| `kernel/patches/` | GPL-2.0-only | Änderungen am Linux-Kernel, sie behalten dessen Lizenz |
| `kernel/regdb/` | ISC | Änderung an wireless-regdb |

Die übrigen Dateien unter `kernel/` (Kernel-Konfiguration, Paket-Skripte) sind eigene Arbeit. Das damit gebaute
Kernel-Paket `linux-image-its-rpi5` ist als Ganzes GPL-2.0-only. Es bringt unter `/usr/share/doc/linux-image-its-rpi5/`
mit: `copyright` (aus `kernel/debian/copyright`), `build-info` mit Branch, Tag und Commit der Quellen und unter
`source/` die Patches und die Kernel-Konfiguration. Zusammen mit den öffentlichen Quellen lässt sich das Paket
damit nachbauen. Geprüft am Paket vom 2026-10-11; die Rechteinhaber von wireless-regdb in der Copyright-Datei
stimmen mit deren `LICENSE` überein.

## Beiträge Dritter

„Pedalfunk-Mitwirkende“ heißt: Wer beiträgt, behält sein Urheberrecht und lizenziert den Beitrag unter Apache-2.0
(Abschnitt 5 der Lizenz: Beiträge stehen ohne weitere Abrede unter denselben Bedingungen). Eine gesonderte
Erklärung (DCO, CLA) wird nicht verlangt (Entscheidung vom 2026-10-11).

## Abhängigkeiten

### `its-rx` und `its-sim` (Paket für den Pi)

| Bibliothek | Lizenz | Einbindung | geprüft |
|---|---|---|---|
| Vanetza v26.09 | LGPL-3.0 | **statisch gelinkt** | `LICENSE.md` und README im verwendeten Stand |
| darin: asn1c-Laufzeit | BSD-2-Clause | Teil von Vanetza | Vermerk in den Quellen, `LICENSE` von asn1c im Stand, mit dem Vanetza erzeugt (`mouse07410/asn1c` `eefc4cf`) |
| darin: aus ETSI- und ISO-ASN.1-Modulen erzeugter Code | nicht geklärt | Teil von Vanetza | nicht nachgesehen |
| Boost (JSON, Program Options, Asio) | Boost Software License 1.0 | dynamisch bzw. nur Header | Angabe des Projekts |
| Crypto++ | Boost Software License 1.0 | dynamisch (über Vanetza) | Debian-Paket `libcrypto++-dev` |
| GeographicLib | MIT | dynamisch (über Vanetza) | Debian-Paket `libgeographiclib-dev` |
| OpenSSL 3 | Apache-2.0 | dynamisch | Debian-Paket `libssl-dev` |
| sdbus-c++ | LGPL-2.1-or-later | dynamisch | Debian-Paket `libsdbus-c++-dev` |
| libgps (gpsd) | BSD-2-Clause | dynamisch | Debian-Paket `libgps-dev` |
| zlib | Zlib | dynamisch | Debian-Paket `zlib1g-dev` |
| GoogleTest | BSD-3-Clause | nur Tests, nicht im Paket | Angabe des Projekts |

**Vanetza ist der Punkt, der Pflichten auslöst.** Die LGPL erlaubt das Linken mit Code unter anderer Lizenz, verlangt
bei der Weitergabe des Programms aber:

- einen Hinweis, dass Vanetza enthalten ist, und den Lizenztext → `deploy/debian/copyright` im Paket (dort auch
  Hinweis und Text der asn1c-Laufzeit, BSD-2-Clause);
- die Möglichkeit, das Programm mit einer geänderten Vanetza-Fassung neu zu bauen → erfüllt, solange Quelltext und
  Build (`docker/build`, `VANETZA_TAG`) öffentlich sind. Wer das Paket ohne den Quelltext weitergibt, muss das
  anders sicherstellen.

### Android-App

| Bibliothek | Lizenz | geprüft |
|---|---|---|
| AndroidX Core, DrawerLayout, WebKit | Apache-2.0 | Angabe der Projekte |
| Kotlin-Standardbibliothek, kotlinx.coroutines | Apache-2.0 | Angabe der Projekte |
| Google Play Services Location | Android Software Development Kit License (nicht frei) | Angabe von Google |
| JUnit, org.json | EPL-1.0 bzw. JSON-Lizenz | nur Tests, nicht in der APK |

- Die App zeigt Lizenz, enthaltene Bibliotheken und den vollen Text unter **Menü → Lizenzen**. Der Text kommt beim
  Build aus `LICENSE` an der Wurzel (`copyLegalAssets`).
- **Play Services Location ist nicht frei.** Für die Apache-Lizenz der App ist das kein Hindernis, für eine
  Aufnahme in F-Droid schon.

#### Native Bibliothek `libitsengine.so`

Empfang und Dekodierung wie auf dem Pi (`docs/plan-esp32.md`, Stufe 4). Alles statisch gelinkt, gebaut im Container
`build-android` (`docker/android`).

| Bibliothek | Lizenz | geprüft |
|---|---|---|
| Vanetza v26.09 | LGPL-3.0 | `LICENSE.md` im verwendeten Stand |
| darin: asn1c-Laufzeit | BSD-2-Clause | wie beim Pi |
| Boost 1.83 (Header, `date_time`) | Boost Software License 1.0 | `LICENSE_1_0.txt` im Quellarchiv |
| GeographicLib 2.5 | MIT | `LICENSE.txt` im Quellarchiv |
| OpenSSL 3.5 (nur libcrypto, für SHA-256/384 in Vanetza) | Apache-2.0 | `LICENSE.txt` im Quellarchiv |
| zlib | Zlib | Teil von Android, dynamisch |

- Die Lizenzseite zeigt zusätzlich die Texte von LGPL-3.0 samt GPL-3.0 (aus Vanetzas `LICENSE.md`), BSD (asn1c),
  BSL-1.0 und MIT. Sie stammen aus genau den gebauten Ständen: Vanetza aus dessen Quellen, die übrigen sammelt
  `docker/android/build-native-deps.sh` ein. Fehlt einer, bricht der Build ab (`copyLegalAssets`).
- OpenSSL steht unter derselben Lizenz wie die App, ein `NOTICE` hat es nicht.
- **LGPL bei Vanetza:** Hinweis und Lizenztexte stehen auf der Lizenzseite. Neu bauen mit geänderter Vanetza-Fassung
  geht über Quelltext und Bauanleitung unter https://pedalfunk.app (Angabe auf der Lizenzseite). Dort ist der
  Quelltext noch nicht veröffentlicht, siehe „Offen“.

### Anzeige (`src/public`)

Keine fremden Bibliotheken, keine eingebundenen Schriften.

### Karten-Werkzeuge und Image `maps-publisher`

| Software | Lizenz | Rolle | geprüft |
|---|---|---|---|
| boto3 / botocore | Apache-2.0 | Bibliothek | Angabe der Projekte |
| cryptography | Apache-2.0 oder BSD-3-Clause | Bibliothek | Angabe des Projekts |
| pyosmium | BSD-2-Clause | Bibliothek | Angabe des Projekts |
| Shapely | BSD-3-Clause | Bibliothek | Angabe des Projekts |
| osmium-tool | GPL-3.0 | eigenes Programm, wird aufgerufen, nicht gelinkt | Angabe des Projekts |
| Debian trixie | je Paket | Basis des Images | – |

Das Image enthält `LICENSE` und `NOTICE` unter `/opt/pedalfunk-maps/`; die Lizenzen der Debian-Pakete liegen wie
üblich unter `/usr/share/doc/`.

### Kartendaten

© OpenStreetMap-Mitwirkende, **Open Database License (ODbL)**. Das gilt unabhängig von der Lizenz des Codes.
Der Hinweis steht im Index der Karten-Verteilung, in der App unter Karten und im Kartenbild.

### Werkzeuge ohne Auslieferung

| Software | Lizenz | Wofür |
|---|---|---|
| paho-mqtt | EPL-2.0 oder EDL-1.0 | MQTT-Brücke (wird auf dem Pi optional nachinstalliert), MQTT-Mitschnitt des Labortests |
| PyYAML | MIT | Szenario-Übersetzer |
| websockets | BSD-3-Clause | Smartphone-Simulator |
| Ansible | GPL-3.0 | Einrichtung des Pi |
| NumPy | BSD-3-Clause | Testsender des Labortests (`tools/rf-test`) |
| HackRF-Werkzeuge (`hackrf_transfer`) | GPL-2.0 | Labortest, Senden am Kabel |
| Wireshark (`tshark`) | GPL-2.0-or-later | Auswertung des Labortests |

Angaben der Projekte, nicht nachgesehen.

## Offen

| Punkt | Anmerkung |
|---|---|
| Lizenzen der App-Bibliotheken | Die Texte der nativen Bibliothek liefert die App mit. Für AndroidX, Kotlin und Play Services nur den Apache-Text; für die Apache-lizenzierten genügt das, etwaige `NOTICE`-Dateien sind nicht eingesammelt |
| Quelltext unter https://pedalfunk.app | Die App verweist dorthin (LGPL, Vanetza statisch gelinkt). Muss erreichbar sein, bevor eine APK mit der nativen Bibliothek weitergegeben wird |
| ASN.1-Module von ETSI und ISO | Lizenz des daraus erzeugten Codes in Vanetza nicht geklärt (Pi und App) |
| Angaben „nach Projekt“ | Vor einer öffentlichen Veröffentlichung gegen die tatsächlich gebauten Artefakte prüfen |
| Website | `../pedalfunk-website` ist ein eigenes Repository mit eigenen Schriften (OFL) und hier nicht erfasst |
