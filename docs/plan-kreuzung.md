# Plan: Ganze Kreuzung im Lagebild

Einschaltbar zeichnet das Lagebild für die nächste Ampelkreuzung alle Zufahrten und Fußgängerfurten in der Farbe
ihres aktuellen Signals. Anlass: Bei einer Radampel mit Grün in alle Richtungen will man sehen, was die anderen sehen.
**Schritt 1 und 2 sind umgesetzt, aber nur per Unit-Test und im Browser geprüft – nicht am Gerät.**
Beschreibung des Ergebnisses: [ampeln.md](ampeln.md#ganze-kreuzung-im-lagebild).

Stand 10.10.2026, Branch `feature/junction-view` (zweigt von `feature/app-ux` ab).

## Umfang

| Schritt | Inhalt | Stand |
|---|---|---|
| 1 | Kreuzungsmodell in its-rx, Protokoll, Dekodierung in der App | umgesetzt, Test am Gerät offen |
| 2 | Anzeige im Lagebild, einschaltbar | umgesetzt, Test am Gerät offen |
| 3 | Ansage „Fußgänger kreuzen“ | umgesetzt, Test am Gerät offen ([ampeln.md](ampeln.md#ansage-fußgänger-kreuzen)) |
| 4 | Ansage „Fahrzeuge kreuzen“ | später, erst nach Prüfung an Mitschnitten |

Nicht Teil von Schritt 1 und 2:

- Ansagen (Schritt 3 und 4).
- Einfluss der Ampelphasen auf die Kollisionsbewertung. Die rechnet heute nur mit Bewegung.
- Die Anzeige unter dem Lagebild (eigene Zufahrt mit Restzeit) bleibt, wie sie ist.

## Ausgangslage

- its-rx dekodiert MAPEM und SPATEM vollständig: alle Zufahrten mit Signalgruppe und Fahrtrichtung, Furten,
  Zustand jeder Gruppe (`src/core/traffic_light.hpp`).
- `TrafficLightTracker` wählt daraus nur die eigene Zufahrt aus. Seine `Approach`-Strukturen sind nach Rolle
  gefiltert und taugen nicht für die ganze Kreuzung.
- Das Protokoll trägt nur die Signale der eigenen Zufahrt (`trafficLight` im Lagebild).
- Die Anlagen im eigenen Empfangsbereich senden Fahrstreifen von 5 bis 17 m mit 2 bis 3 Knoten.
  Eine Berliner Anlage nennt keine Fahrtrichtungen (`docs/ampeln.md`).

## Schritt 1: Kreuzungsmodell und Protokoll

### Tracker (`src/core/traffic_light_tracker.*`)

- Neue Auswertung neben `evaluate()`: rollenunabhängige Sicht auf eine Kreuzung.
- **Welche Kreuzung:** die nächste mit frischer SPATEM, deren Referenzpunkt höchstens 150 m entfernt ist.
  Unabhängig davon, ob die eigene Zufahrt erkannt wurde – das Bild bleibt so auch im Stand und auf der Kreuzung stehen.
- **Elemente:** je Zufahrts-Fahrstreifen und je Furt eines, mit
  - Art: Kfz, Rad, Sonstiges (z.B. Busspur) oder Furt,
  - Linienzug aus den MAPEM-Knoten,
  - Signalgruppen je Fahrtrichtung.
- **Zustand:** je Element die Phase der zugehörigen Gruppe. Ohne frische SPATEM (älter als 2 s) „unbekannt“, wie heute.
- **Eigene Zufahrt** wird markiert, wenn `evaluate()` eine gefunden hat.

### Protokoll (CBOR für die App, JSON für Pi-Display und Simulator)

- **Neue Nachricht `junction` (Typ 4), nur Geometrie:** Station, Revision, Referenzpunkt, Elemente mit Punkten in
  Dezimetern relativ zum Referenzpunkt.
  - Gesendet beim Wechsel der Kreuzung oder der Revision, zur Sicherheit alle 10 s.
  - Geschätzt unter 1 kB für eine große Kreuzung. Die Fragmentierung fasst 4 kB.
- **Lagebild bekommt ein Feld `junction`:** Station, Revision und die Phasen als Liste in Elementreihenfolge
  (1 bis 2 Byte je Element, 5 Hz).
- **Abbestellbar:** Die `config`-Nachricht bekommt ein Feld „Kreuzung gewünscht“. Ist es aus, sendet der Pi nichts davon.
- **Abwärtskompatibel:** neues Feature-Bit im Status. Die App schickt das `config`-Feld nur, wenn der Pi es kennt.
  Eine alte App ignoriert den unbekannten Nachrichtentyp.
- Gemeinsame Testvektoren (`src/tests/fixtures/protocol-vectors.json`) für beide Seiten.

### App (`protocol/`, `SituationJson`, `WarnerService`)

- Dekodieren, letzte Geometrie halten, beides ins JSON der Anzeige übersetzen.
- Passt die Revision im Lagebild nicht zur gehaltenen Geometrie, wird nichts gezeichnet.

## Schritt 2: Anzeige (`src/public`)

- **Ebene** zwischen Karte und Fahrzeugen. Umrechnung: Referenzpunkt plus Versatz, relativ zum eigenen Standort,
  gedreht nach Fahrtrichtung, im Maßstab der Karte.
- **Darstellung:**
  - Zufahrten als kurze, kräftige Linie bis zur Haltlinie, mit Querbalken an der Haltlinie.
  - Furten als gestrichelte Querlinie.
  - Farben: Rot, Gelb, Grün; Grau für unbekannt oder dunkel. Rot-Gelb und Blinken wie bei den Signalgebern unten.
  - `greenPermissive` (bedingt verträglich) gestrichelt grün, unterscheidbar von geschütztem Grün.
  - Radstreifen schmaler, eigene Zufahrt mit heller Kontur.
- **Mehrere Signale auf einem Fahrstreifen** (geradeaus Grün, links Rot): Querbalken in Abschnitte je Fahrtrichtung
  geteilt, die Linie zeigt das einschränkendste Signal.
- **Schalter:** App unter Einstellungen → Lagebild („Ampeln der ganzen Kreuzung zeigen“, Standard aus),
  am Pi-Display im Einstellungsdialog.
- **Sichtbarkeit:** nur, wenn die Kreuzung im Ausschnitt liegt. Kein Schild am Rand.

## Abweichungen vom Plan

- **WebSocket ohne eigene Geometrie-Nachricht:** Über den lokalen WebSocket steht die ganze Kreuzung samt Geometrie in
  jedem Lagebild. Die getrennte Nachricht `junction` gibt es nur über BLE, wo die Größe zählt.
- **Bestellung gilt je Transport, nicht global:** Sie betrifft nur BLE und bleibt bis zum Neustart von its-rx bestehen.
- **Furten:** Beide Gehrichtungen sind ein Element.
- **Grenzen:** 48 Elemente je Kreuzung, 6 Knoten je Fahrstreifen.

Offen nach dem Ansehen der Testbilder, erst mit echten Kreuzungen zu beurteilen:

- Im mittleren Ausschnitt (60 m) ist die Kreuzung klein.
- Die eigene Zufahrt liegt an der Haltlinie unter dem eigenen Symbol.
- Ein Fahrstreifen mit „links Rot, geradeaus Grün“ erscheint als rote Linie.

## Tests

- **Tracker:** Unit-Tests mit den anonymisierten MAPEM/SPATEM-Fixtures, darunter die zweiteilige MAPEM und die Anlage
  ohne Fahrtrichtungen.
- **Protokoll:** Vektortests auf Pi- und App-Seite, Parser-Tests für das neue `config`-Feld.
- **Anzeige:** Szenario `tools/scenario/examples/ampel.yml` im Simulator, Headless-Screenshot.
- **Am Gerät:** live über die MQTT-Brücke an den drei Anlagen im Empfangsbereich, mit fester Position vor jeder Zufahrt.

## Risiken

| Risiko | Umgang |
|---|---|
| Versatz zur Karte: Balken liegen ein paar Meter neben der OSM-Straße | Nicht korrigieren, erst ansehen, wie störend es ist |
| Stummel statt Linien bei 5 bis 17 m Fahrstreifenlänge | Darstellung auf Haltlinien-Balken auslegen |
| Anlagen ohne Fahrtrichtungen | Kein geteilter Balken, ein Signal je Fahrstreifen |
| „Die anderen haben Rot“ verleitet zum Losfahren bei eigenem Rot | Standard aus, Hinweis in der Doku; keine Aussage „frei“ |

## Reihenfolge der Commits

1. Tracker: Kreuzungssicht mit Tests.
2. Protokoll auf dem Pi (CBOR, JSON, Vektoren).
3. App: Dekodieren, Einstellung, Übersetzung.
4. Anzeige samt Schalter am Pi-Display.
5. Doku (`docs/ampeln.md`, `docs/android.md`).

## Später: Ansagen

- **Fußgänger kreuzen:** umgesetzt. Abweichend vom ersten Entwurf gilt die Bedingung „nur im Warten an der Ampel“
  auch hier, nicht erst bei den Fahrzeugen: An einer normalen Kreuzung kreuzt fast immer eine Furt den Abbiegeweg.
- **Fahrzeuge kreuzen:** nur für Ströme, die gleichzeitig Grün haben und den eigenen Weg kreuzen (vor allem
  Rechtsabbieger über die Radfurt). Bedingungen:
  - nur, wenn man vorher an Rot gestanden hat (sonst Gewöhnung),
  - nur positive Aussagen, nie „frei“,
  - nur bei Anlagen, deren MAPEM Fahrtrichtungen nennt.
