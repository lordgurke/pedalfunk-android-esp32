# Pedalfunk – C-ITS-Warner fürs Fahrrad

Pedalfunk empfängt ITS-G5-Nachrichten (CAM, DENM, SPATEM, MAPEM) auf 5,9 GHz, bewertet Kollisionsrisiken gegen die
eigene Position und warnt per Sprache, Ton und Vibration. Das Lagebild zeigt die Fahrzeuge der Umgebung, die Ampel
der eigenen Zufahrt und auf Wunsch die Straßen einer Offline-Karte.

Die Hardware ist klein: Ein **ESP32-C5 am USB des Smartphones** empfängt und reicht die rohen 802.11-Rahmen weiter.
Dekodiert und bewertet wird in der **Android-App**, die Position kommt vom Smartphone (GNSS, Gyroskop,
Beschleunigungssensor). Die Firmware für den ESP32 bringt die App mit und flasht sie selbst.

**Empfang ist der Normalbetrieb.** Die Betriebsfirmware sendet nichts: Das WLAN läuft ohne Station und Access Point,
und `check_no_tx.sh` prüft bei jedem Bau, dass keine Sendefunktionen enthalten sind. Der Empfang von CAM/DENM ist
nach § 5 TDDDG zulässig (Nachrichten an einen unbestimmten Personenkreis).

**In Vorbereitung: eigene CAMs senden.** Nur im SRD-Band auf 5825 MHz, das jedermann nutzen darf, weit unter dem
dortigen Leistungsgrenzwert und mit getrennt gebauter Testfirmware, die auf der Betriebsfrequenz gar nicht baubar
ist. Regeln und Grenzen: [docs/senden.md](docs/senden.md), Plan und Stand: [docs/plan-senden.md](docs/plan-senden.md).

## Aufbau

```
android/       Android-App (Kotlin): Warnungen, Lagebild in einer WebView, Engine per JNI
firmware/      ESP32-C5-Firmware (ESP-IDF): Empfang auf 5,9 GHz, Rahmen per USB ans Smartphone
src/
  core/        Geometrie, CTRV-Prädiktion, Kollisionsbewertung, Tracker (ohne Vanetza, unit-getestet)
  v2x/         CAM/DENM-Dekodierung (r1 = EN 302 637 v1.x, r2 = TS 103 900/831 v2.x) und
               SPATEM/MAPEM (TS 103 301) via Vanetza
  engine/      Empfangskette: USB-Strom des ESP32 -> GN-Router -> BTP -> Tracker -> Lagebild und Events
  map/         Offline-Straßenkarte: Radweg, Einbahnstraße, Kreisverkehr, Tempolimit
  protocol/    Nachrichten zwischen Engine und Anzeige (CBOR/JSON, gemeinsame Testvektoren mit der App)
  record/      Fahrtaufzeichnungen und USB-Mitschnitte lesen
  public/      Lagebild (Vanilla HTML/JS/CSS), in der App als WebView
  its-record-report/  Mitschnitt am Rechner nachspielen und auswerten
  its-sim/     Simulator für Tests ohne Verkehr
  its-rx/      Daemon der früheren Pi-Variante (siehe unten)
  tests/       GoogleTest
tools/         esp-sim (ESP32 ohne Hardware), Kartenbau, Auswertung von Fahrten, Szenarien
docker/        Build-Container
```

## Build (nur in Docker)

```bash
cp .env.example .env                      # HOST_UID/HOST_GID anpassen
docker compose run --rm build-native      # Engine, Werkzeuge und Unit-Tests am Rechner
docker compose run --rm build-firmware    # dist/pedalfunk-esp32c5/ – zuerst, die App bringt die Firmware mit
docker compose run --rm build-android     # Tests + dist/pedalfunk-esp32.apk
```

Vanetza wird mit festem Tag (`VANETZA_TAG` in `docker-compose.yml`) ins Image geklont. Den Signierschlüssel der App
erzeugt der erste Build unter `build/android/` (nicht im Git) – **sichern**, sonst lässt sich die App nicht mehr
aktualisieren.

- **App:** Installation, Einrichtung und Bedienung: [docs/android.md](docs/android.md)
- **ESP32:** Firmware, USB-Protokoll, Flashen aus der App, Mitschnitt des USB-Stroms und esp-sim:
  [docs/esp32.md](docs/esp32.md)

## Warnlogik

- **Stufen:** Die Engine rechnet beide Bahnen 6 s voraus. Rot bei höchstens 3 m Abstand zur Fahrzeugkante innerhalb
  von 3 s, Gelb bei höchstens 6 m innerhalb von 6 s. Das Fahrzeug muss sich dabei nähern.
- **Parallelverkehr:** Fahrzeuge in gleicher oder entgegengesetzter Richtung (Überholer neben dem Radstreifen,
  Gegenverkehr) warnen nicht allein wegen des Abstands. Sie warnen nur mit Blinker zum Rad hin oder wenn sie eindrehen.
  In Kurven dreht jedes Fahrzeug. Mit der eigenen Drehrate (Gyroskop des Smartphones) zählt nur, was über den
  gemeinsamen Bogen hinausgeht; ohne sie gilt dort wieder die reine Vorausberechnung.
- **Bremsen und Beschleunigen der anderen:** Die gemeldete Längsbeschleunigung fließt in die Vorausberechnung ein.
  Beschleunigen zählt sofort, Bremsen erst, wenn es eine halbe Sekunde anhält. Steht ein bremsendes Fahrzeug, bevor es
  den eigenen Weg erreicht (mindestens 1,5 m davor), gibt es statt der Warnung den Hinweis „Aufmerksamkeit links“ mit
  pulsierendem Ton – der Fahrer könnte die Bremse wieder lösen. Der Hinweis bleibt, solange das Fahrzeug steht.
  Löst es die Bremse und wird es eng, kommt die Warnung sofort zurück. Geprüft mit dem
  [Simulator](docs/simulator.md), nicht mit echten Fahrzeugen.
- **Eigenes Bremsen und Anfahren:** Aus dem Beschleunigungssensor des Smartphones. Anfahren zählt, wenn es die Lage
  verschärft; Bremsen kann nur eine neue Warnung verhindern, nie eine laufende abschwächen oder „Gefahr“ entschärfen.
  Der Wert gilt erst, wenn er nach einigen Minuten Fahrt zum GNSS-Tempo passt – das Smartphone muss dafür hochkant
  am Lenker sitzen, Oberkante nach vorn. Abschaltbar in den Einstellungen.
- **Radweg neben der Fahrbahn:** Fährt man als Radfahrer laut Straßenkarte auf einem baulich getrennten Radweg,
  lösen Fahrzeuge, die in gleicher Richtung der Fahrbahn daneben folgen und nicht blinken, keine Warnung aus – auch
  nicht in Kurven, wo die Vorausberechnung ihren Weg über den Radweg legt. Abbieger (Blinker, oder der Kurs weicht
  von der Straße ab) warnen wie bisher. Die Anzeige zeigt dann das Radweg-Schild. Details in
  [docs/karte.md](docs/karte.md). Mit aufgezeichneten Fahrten lässt sich die Erkennung prüfen:
  [docs/aufzeichnung.md](docs/aufzeichnung.md).
- **Gegen die Einbahnstraße:** Fährt man gegen die Einbahnrichtung und kommt ein breites Fahrzeug (ab 2,1 m laut CAM)
  auf derselben Straße entgegen, gibt es einen Hinweis mit eigenem Ton und Doppelpfeil am Symbol. Das gilt unabhängig
  davon, ob die Karte die Straße für Räder freigibt – Umleitungen und Baustellenschilder stehen nicht in OSM.
- **Kreisverkehr:** Mit Straßenkarte folgt die Vorausberechnung dort dem Ring statt der momentanen Drehrate – auch
  schon auf der Zufahrt. Ohne Blinker bleibt das Fahrzeug im Ring, mit Blinker rechts nimmt es die nächste Ausfahrt.
  Wer ohne Blinker ausfährt, wird erst erkannt, wenn er den Ring verlässt. Die eigene Bahn folgt nicht der Karte:
  Ohne Drehrate wird sie als Gerade gerechnet, und die führt im Bogen eines Radwegs quer über den Ring – dann gibt
  es dort weiter kurze Fehlwarnungen. Geprüft mit dem [Simulator](docs/simulator.md).
- **Eine Warnung bleibt stehen, solange das Fahrzeug näher kommt:** In Kurven und Kreisverkehren schwankt die
  Vorausberechnung, weil sie der momentanen Drehrate folgt. Hat eine Warnung einmal begonnen, bleibt sie deshalb als
  „Vorsicht“ bestehen, solange das Fahrzeug höchstens 40 m entfernt ist und weiter näher kommt; erst wenn es sich
  entfernt, endet sie. Das gilt nicht, wo die Karte den Weg kennt (Kreisverkehr): Dort zählt die Vorausberechnung.
  „Gefahr“ wird so nicht verlängert. Auch der Hinweis „Aufmerksamkeit“ bleibt innerhalb einer solchen Phase stehen,
  bis es wirklich gefährlich wird.
- **Eigene Bahn:** Mit bekannter Drehrate wird sie als Bogen vorausgerechnet, sonst als Gerade.
- **Zusatzinfos:** Aus der CAM werden auch Längsbeschleunigung, Brems- und Gaspedal, Rückwärtsfahrt und Blinker
  gelesen und am Fahrzeug-Symbol angezeigt. Unkritische Fahrzeuge erscheinen klein und grau.

## Ampeln (SPATEM/MAPEM)

Das Lagebild zeigt die Ampel, auf die das Rad zufährt: je Fahrtrichtung (links, geradeaus, rechts) ein Signalgeber
und die Entfernung zur Haltlinie. Details und Grenzen: [docs/ampeln.md](docs/ampeln.md).

Ohne eigenen Empfänger lässt sich das mit echten Daten aus dem OpenTrafficMap-Feed testen:
[docs/mqtt-bridge.md](docs/mqtt-bridge.md).

## Aufzeichnen und auswerten

- **USB-Mitschnitt:** Die App schneidet auf Wunsch den Strom vom ESP32 mit, samt eigener Position, Drehrate und
  Beschleunigung. Die App spielt ihn wieder ab, `its-record-report` wertet ihn am Rechner aus:
  [docs/esp32.md](docs/esp32.md), Abschnitt „Mitschnitt des USB-Stroms“.
- **Fahrtaufzeichnung:** Standort und Sensoren ohne C-ITS-Daten, zum Prüfen der Karten-Regeln an echten Fahrten:
  [docs/aufzeichnung.md](docs/aufzeichnung.md).
- **Simulator:** Eine aufgezeichnete oder aus der Karte erzeugte Radfahrt mit Fahrzeugen und Ampeln an vorgegebenen
  Stellen: [docs/simulator.md](docs/simulator.md).

## Offline-Karte

Die App zeichnet auf Wunsch die Straßen der Umgebung unter das Lagebild und nutzt sie für Radweg, Einbahnstraße,
Kreisverkehr und Tempolimit: [docs/karte.md](docs/karte.md). Karten je Bundesland bzw. Kanton für den Download
bauen und ausliefern: [docs/karten-verteilung.md](docs/karten-verteilung.md).

```bash
docker compose run --rm build-map        # dist/nrw.cbrm (lädt einmalig ca. 900 MB OpenStreetMap-Daten)
```

## Grenzen

- **Keine Signaturprüfung.** Nachrichten werden entpackt, aber nicht gegen die EU-ECTL verifiziert.
  Gespoofte CAMs würden also angezeigt.
- **GNSS-Genauigkeit.** Mit ±2–5 m liegen die Warnschwellen (3 m/6 m) im Rauschbereich. Die Warnung
  ist eine Hilfe und kein Sicherheitssystem.
- **Eigener Kurs im Stand nur mit Sensorfusion.** Unter 0,8 m/s gilt das Rad als stehend. Der GNSS-Kurs gilt dann
  nicht mehr; ein mit dem Gyroskop fusionierter Kurs gilt weiter, sonst wird der letzte gültige gehalten.
- **Ampel-Restzeit nur, wenn die Anlage sie sendet** – errechnet wird nichts, siehe [docs/ampeln.md](docs/ampeln.md).
- **Keine VAM** anderer Radfahrer, CPM wird nicht ausgewertet.

## Pi-Variante

Anfangs lief Pedalfunk auf einem Raspberry Pi 5 mit eigener Funkkarte (`its-rx`, Anzeige im Browser, Anbindung der
App per Bluetooth LE). Diese Variante wird nicht mehr weiterentwickelt; der Code bleibt im Projekt und baut weiter.
Build, Installation und eigener Kernel: [docs/pi.md](docs/pi.md).

## Lizenz

Copyright 2026 Max Grobecker und Pedalfunk-Mitwirkende. Lizenziert unter der
[Apache License, Version 2.0](LICENSE).

Ausgenommen sind die Patches unter `kernel/` (Linux: GPL-2.0-only, wireless-regdb: ISC). Die Engine enthält die
Bibliothek Vanetza (LGPL-3.0), die Karten stammen von OpenStreetMap (ODbL). Einzelheiten und alle
Abhängigkeiten: [docs/lizenzen.md](docs/lizenzen.md).
