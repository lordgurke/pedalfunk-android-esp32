# Fahrten aufzeichnen und auswerten

Die App kann eine Fahrt aufzeichnen, ohne dass ein Warner verbunden ist: Standort, Gyroskop, Beschleunigung und was
die App daraus ableitet. Am Rechner wird die Aufzeichnung gegen die Straßenkarte geprüft – mit denselben Regeln, die
its-rx im Fahrbetrieb benutzt. So lassen sich Radweg-Erkennung, Ebenen und Kurven-Erkennung an echten Fahrten
nachvollziehen und nach jeder Korrektur erneut prüfen, auch ohne C-ITS-Daten.

> **Stand 2026-10-06:** Die Kette ist mit einer künstlich erzeugten Aufzeichnung durchgelaufen.
> Eine echte Fahrt wurde noch nicht aufgezeichnet.

## Aufzeichnen

1. In der App **Menü → Debug → „Strecke aufzeichnen“** öffnen und **„Aufzeichnung starten“** drücken.
   Die App braucht die Standort-Berechtigung; der Bildschirm bleibt auf dieser Seite an.
2. Während der Fahrt **markieren**, wo man wirklich fährt:
   - „Jetzt auf dem Radweg“ / „Jetzt auf dem Radstreifen“ / „Jetzt auf der Fahrbahn“ gelten jeweils, bis eine
     andere der drei Tasten gedrückt wird. Radweg heißt baulich getrennt (Hochbord, eigener Weg); ein nur markierter
     Streifen auf der Fahrbahn ist ein Radstreifen.
   - „Jetzt auf einer Brücke“ / „Jetzt in einer Unterführung“ am Beginn des Bauwerks drücken. An seinem Ende
     wieder Radweg, Radstreifen oder Fahrbahn drücken: Kommt diese Marke innerhalb von zwei Minuten, gilt sie als
     Ende des Bauwerks.
   - „Marke“ hält fest, dass etwas aufgefallen ist.
3. **„Aufzeichnung beenden“**, dann **„Letzte Aufzeichnung teilen“** und die Datei auf den Rechner bringen.

- Die Aufzeichnung läuft im Hintergrunddienst weiter, auch bei ausgeschaltetem Bildschirm, bis man sie beendet
  oder die App mit „Stopp“ anhält. Der Dienst sucht dabei wie üblich nach dem Warner; gefunden werden muss er nicht.
- Das Smartphone muss fest am Rad sitzen, sonst sind die Sensordaten wertlos.
- Größe: grob 5 bis 10 MB je Stunde (gzip). Die Dateien liegen im privaten Speicher der App und verlassen das
  Smartphone nur über „Teilen“. „Aufzeichnungen löschen“ entfernt alle abgeschlossenen.
- **Die Datei enthält den gefahrenen Weg.** Auf dem Rechner gehört sie nach `build/rides/` (nicht im Git).

## Auswerten

```bash
docker compose run --rm build-native                 # einmalig: baut its-map-query
tools/ride/evaluate.sh build/rides/ride-20261006-173000.csv.gz [karte.cbrm]
```

Ohne Angabe gilt `dist/nrw.cbrm`. Neben der Aufzeichnung entstehen:

| Datei | Inhalt |
|---|---|
| `….report.txt` | Bericht (erscheint auch auf der Konsole) |
| `….table.csv` | eine Zeile je Standort: Messwerte, Schlüsse der App, Antwort der Karte, gedrückte Marke |
| `….map.csv` | rohe Antworten von its-map-query |
| `….timeline.json` | die Fahrt als Zeitleiste für den [Simulator](simulator.md) |

Der Bericht vergleicht die Marken mit der Karte:

```
Fahrt: 42:10, 11.3 km, 2530 Standorte
Karte: 38 % der Standorte auf einem Radweg, 4 ohne Kurs, 12 keinem Weg zugeordnet
App: an 9 % der Standorte eine Kurve erkannt, 61 Wechsel

3:12 bis 9:40  markiert: Radweg – Karte stimmt an 371 von 388 Standorten zu (96 %)
    Widerspruch 5:02 bis 5:11 bei 51.258990, 7.153104
21:05  markiert: Brücke bei 51.262100, 7.160400 – Karte bestätigt (Ebenen des eigenen Wegs laut Karte: 0, 1)
    bis 21:19 (14 s): Karte zeigt die Ebene an 12 von 15 Standorten, Beginn 1 s vor der Marke, Ende 2 s vor der End-Marke
```

- **Radweg / Radstreifen / Fahrbahn:** Je Abschnitt zwischen zwei Marken, an wie vielen Standorten die Karte dasselbe
  sagt, und wo nicht. Ein Radstreifen gehört zur Fahrbahn: Die Karte stimmt zu, wenn sie dort keinen Radweg meldet.
  Der Bericht weist ihn getrennt aus. Ein Widerspruch heißt: Karte, Ortung oder die Schwelle für den seitlichen Abstand liegt daneben – oder die
  Taste kam zu früh oder zu spät.
- **Brücke / Unterführung:** Zeigt die Karte innerhalb von 6 s um die Marke eine Ebene über bzw. unter 0?
  Bleibt der eigene Weg ebenerdig, zählt auch ein anderer Weg, der dort höchstens 15 m entfernt auf anderer Ebene
  quert: unter einer fremden Brücke durch („bestätigt über einen querenden Weg darüber“) oder über einen Weg
  im Tunnel oder Einschnitt hinweg („… darunter“). Quer heißt mehr als 30° schräg zur Fahrtrichtung; Hochstraßen
  und Rampen in gleicher Richtung zählen nicht.
  Mit End-Marke folgt eine zweite Zeile: an wie vielen Standorten dazwischen die Karte die Ebene zeigt und wie weit
  Beginn und Ende laut Karte neben den beiden Marken liegen. Ob die Marke als bestätigt gilt, ändert das nicht.
  Das Ganze prüft nur, ob die Karte die Ebene kennt. Ob ein Fahrzeug darunter richtig eingeordnet würde, zeigt erst
  eine Fahrt mit C-ITS-Daten oder ein Szenario im Simulator.
- **Kurve:** Der Bericht nennt nur, wie oft die App eine erkannt hat. Zum Beurteilen dient die Tabelle
  (`appTurn`, `appYawRate` neben Kurs und Position) oder das Abspielen im Simulator.

### Im Simulator abspielen

`….timeline.json` enthält die Fahrt des Rads ohne Fahrzeuge, mit der gemessenen Drehrate statt einer errechneten.
Abspielen wie jedes Szenario (`its-sim --play`, siehe [simulator.md](simulator.md)); die Anzeige zeigt dann
Radweg-Schild und Kurven-Pfeil so, wie its-rx sie bei dieser Fahrt gesehen hätte.

## Was aufgezeichnet wird

Textdatei, gzip-komprimiert, eine Meldung je Zeile. Zeiten sind Nanosekunden der monotonen Uhr des Smartphones.

| Zeile | Inhalt | Takt |
|---|---|---|
| `H` | Uhrzeit, Gerät, App-Version | einmal |
| `G` | Standort: Position, Tempo, Kurs, Genauigkeit (auch von Tempo und Kurs), Höhe | etwa 1 Hz |
| `R` | Gyroskop roh, alle drei Achsen (rad/s) | 50 Hz |
| `A` | Beschleunigungssensor, alle drei Achsen (m/s²) | 50 Hz |
| `V` | Schwerkraftrichtung (m/s²) | 50 Hz |
| `F` | was die App ableitet: fusionierter Kurs, verlässlich ja/nein, Drehrate, Kurve | je Standort |
| `T` | Wechsel der erkannten Kurve | bei Änderung |
| `M` | Markier-Taste | bei Druck |

Genaue Feldfolge: `RideLog.kt`. Gelesen wird die Datei von `tools/ride/ride.py`.

Die rohen Achsen von Gyroskop und Beschleunigung nutzt heute nichts. Sie sind dabei, um nachträglich prüfen zu
können, ob sich daraus mehr gewinnen lässt – vor allem die Schräglage, mit der man eine Kurve einleitet, bevor
sich der Kurs ändert, sowie Bremsen und Fahrbahnstöße. Dafür muss man wissen, wie das Smartphone am Rad sitzt; die
Schwerkraftrichtung im Stand liefert das.

## Grenzen

- **Radweg und Ebene stehen nicht in der Aufzeichnung.** Das entscheidet its-rx mit der Karte; die Auswertung rechnet
  es nach. Eine Aufzeichnung lässt sich deshalb mit jeder späteren Fassung von Karte und Regeln neu prüfen.
- **Die Kurven-Erkennung steht drin, wie die App sie zur Fahrtzeit hatte.** Ändern sich die Schwellen, zeigt die
  Tabelle weiter den alten Schluss; die Drehrate daneben ist die Grundlage für einen neuen.
- **Kein Fahrzeugverkehr:** Warnungen lassen sich so nicht prüfen, nur die Einordnung der eigenen Fahrt.
- **Wird die App beendet,** fehlen höchstens die letzten 5 Sekunden; der Rest bleibt lesbar.

## Tests

```bash
docker compose run --rm scenario python -m unittest discover -s tools/ride
```
