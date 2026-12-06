# Offline-Karte

Die App kann unter dem Lagebild die Straßen der Umgebung zeichnen – ohne Netz, aus einer einmal importierten Datei.
Die Karte enthält nur Straßen und Wege mit Tempolimit und Einbahn-Kennzeichen, keine Gebäude, Namen oder Flächen.

> **Stand 2026-10-04:** Kartenbau für NRW gelaufen, Darstellung im Browser mit der echten Karte geprüft.
> Import und Anzeige auf dem Smartphone sind noch nicht getestet.

## Karte bauen

```bash
docker compose run --rm build-map        # -> dist/nrw.cbrm
```

Der erste Lauf lädt den OpenStreetMap-Auszug für Nordrhein-Westfalen von Geofabrik (ca. 900 MB, bleibt in `build/map/`).
Ergebnis für NRW: etwa 30 MB, 15 680 Kacheln, rund eine Minute Rechenzeit.

Anderes Gebiet: `MAP_URL` (PBF-Auszug, https) und `MAP_NAME` in `.env` setzen, siehe `.env.example`.

## Karte aufs Smartphone

1. `dist/nrw.cbrm` aufs Smartphone kopieren (USB, Cloud, egal).
2. In der App: Menü → Karten → „Karte importieren“ und die Datei wählen.
3. „Straßen im Lagebild anzeigen“ schaltet die Darstellung ein und aus, „Karte löschen“ entfernt sie.

Die App kopiert die Datei in ihren eigenen Speicher und prüft sie vorher. Eine ungültige Datei ersetzt die vorhandene
Karte nicht. Eine neue Karte ersetzt die alte, es gibt immer nur eine.

## Was enthalten ist

| Klasse | OpenStreetMap `highway=` | Darstellung |
|---|---|---|
| 0 | motorway, trunk | breit |
| 1 | primary, secondary, tertiary | mittel |
| 2 | unclassified, residential, living_street, service, road, pedestrian | schmal |
| 3 | cycleway, path, track | dünn, gestrichelt |

Nicht enthalten: Gehwege (`footway`), Treppen, Parkplatzgassen, Grundstückszufahrten und Flächen.
Linien sind auf etwa 1,5 m vereinfacht.

Dazu **Ampeln als Punkte** (ab dem Kartenstand mit Ampel-Kennzeichen): `highway=traffic_signals` und
ampelgeregelte Furten (`crossing=traffic_signals`, `crossing:signals=yes`). Jede trägt die Ebene des
Wegs, an dem sie hängt. Sie dienen nicht der Darstellung, sondern der Frage, auf welcher Ebene eine
per MAPEM empfangene Kreuzung liegt (siehe [ampeln.md](ampeln.md)). In NRW sind es 76 750 Stück,
sie kosten rund 320 KB – ein Prozent der Kartengröße.

## Tempolimit und Einbahnstraße

Unten rechts zeigt die Anzeige das Tempolimit der Straße, auf der man laut Karte fährt.

- **Straße bestimmen:** der nächste Straßenabschnitt (höchstens 25 m entfernt), der ungefähr in Fahrtrichtung verläuft.
  Rad- und Feldwege zählen nicht: Auf dem Radweg neben der Hauptstraße gilt deren Schild.
- **Unbekannt:** Kennt OpenStreetMap für die Straße kein Tempolimit, erscheint ein graues Schild mit Fragezeichen.
  Geraten wird nicht; nur der verkehrsberuhigte Bereich gilt ohne Angabe als Schrittgeschwindigkeit (7).
  In NRW haben rund 85 % der Hauptstraßen und gut die Hälfte der Wohnstraßen eine Angabe.
- **Einbahnstraße:** Fährt man gegen die Fahrtrichtung in eine Einbahnstraße, erscheint „Einfahrt verboten“.
  Für die Rolle „Fahrrad“ nicht, wenn die Straße für Räder in Gegenrichtung frei ist; für Fußgänger nie.
  In Fahrtrichtung gibt es kein Schild: In der Karte gelten auch Kreisverkehre und getrennte Fahrbahnen als
  Einbahnstraßen, ein Hinweis darauf wäre dort nur verwirrend.
- **Auch im Stand:** Es gilt der letzte gültige Kurs, wie bei der Ampelzuordnung. Nach dem Wenden im Stand stimmt
  die Angabe erst wieder, wenn man losfährt.
- **Getrennte Fahrbahnen** sind in der Karte zwei gegenläufige Einbahnstraßen. Die Erkennung bevorzugt deshalb die
  Fahrbahn in erlaubter Richtung, wenn eine in der Nähe liegt.
- **Trägheit:** Die Anzeige wechselt erst nach knapp einer Sekunde, damit sie an Kreuzungen nicht flackert.
- **Nur Anzeige:** Zu Tempolimit und Einbahnstraße gibt es keine Ansage.

Das sind Kartendaten, keine Schilderkennung: Baustellen, Zeitbeschränkungen und frische Änderungen fehlen.

## „An der nächsten Einmündung“ in den Warnungen

Liegt die Karte auch auf dem Pi, ergänzt its-rx eine Warnung um den Ort: „Links ein Auto an der nächsten Einmündung“
bzw. „… an der nächsten Kreuzung“. Die Auswertung läuft auf dem Pi, weil nur dort Position und Fahrtrichtung beider
Fahrzeuge genau bekannt sind – die Ansage kommt so auch bei ausgeschaltetem Bildschirm.

Der Zusatz kommt nur, wenn alles eindeutig ist:

- Rad und Fahrzeug liegen jeweils klar auf einer Straße (höchstens 15 m bzw. 12 m daneben, Fahrtrichtung passt)
  und nicht auf derselben.
- Der Weg des Fahrzeugs trifft den eigenen Weg voraus, 5 bis 120 m entfernt.
- Davor liegt auf dem eigenen Weg keine andere Einmündung. Einmündungen innerhalb von 25 m gelten als dieselbe
  Kreuzung (getrennte Fahrbahnen).
- **Einmündung** heißt: die andere Straße endet an der eigenen. **Kreuzung**: sie führt darüber hinaus weiter.

Im Zweifel gibt es keinen Zusatz. Mit `--verbose` schreibt its-rx den Grund ins Log (z.B. `earlier-junction`).
Rad- und Feldwege zählen dabei nicht als Straße.

Einrichten per Ansible: `its_pi_map_file` in `ansible/host_vars/its-pi.yml` auf die Kartendatei setzen
(siehe `its-pi.example.yml`). Von Hand: Datei nach `/var/lib/its-rx/roads.cbrm`, in `its-rx.conf` `[map] file = …`.

Statt einer Datei oder zusätzlich geht ein Verzeichnis mit einer Karte je Region: `[map] directory = …`
(Ansible: `its_pi_map_directory`). its-rx liest es im Betrieb neu ein, siehe
[karten-verteilung.md](karten-verteilung.md#mehrere-regionen-in-its-rx). Ein Neustart ist für eine neue Karte
nicht mehr nötig; auch die einzelne Datei wird neu geöffnet, wenn sie ersetzt wurde.

## Brücken und Unterführungen

Die Kollisionsbewertung rechnet in der Ebene: Ein Auto, das unter der Brücke durchfährt, auf der man gerade unterwegs
ist, sähe ohne Karte wie Querverkehr aus. Liegt die Karte auf dem Pi, prüft its-rx bei jeder Warnung, ob der Weg des
Fahrzeugs den eigenen auf einer anderen Ebene kreuzt. Dann gibt es keine Warnung; das Fahrzeug bleibt als unkritisches
Objekt im Lagebild.

- **Quelle:** Ebene je Linienzug aus OSM – das `layer`-Tag, sonst +1 für `bridge` und −1 für `tunnel`.
- **Geprüft wird die Kreuzungsstelle**, nicht der momentane Standort: Beide Wege werden auf der Karte verfolgt
  (voraus und 25 m zurück, falls man schon auf der Brücke ist). Kreuzen sie sich mehrfach, müssen alle Kreuzungen auf
  verschiedenen Ebenen liegen.
- **Für das Rad zählen auch Rad- und Feldwege**, für das Fahrzeug nur Straßen.
- **Im Zweifel wird gewarnt:** ohne Karte, wenn Rad oder Fahrzeug keinem Weg zuzuordnen sind, wenn sich die Wege laut
  Karte gar nicht kreuzen, oder wenn an einer der beiden Positionen Wege verschiedener Ebenen in gleicher Richtung
  übereinanderliegen (Hochstraße über einer Straße).
- **Risiko:** Ein in OSM falsch gesetztes Brücken- oder Ebenen-Tag unterdrückt eine echte Warnung. Fehlt das Tag,
  bleibt es beim Verhalten ohne Karte.
- **Ältere Karten** kennen keine Ebenen (alles 0) und ändern nichts. Die Karte muss dafür neu gebaut und auf den Pi
  gespielt werden; in der App ist ein neuer Import nicht nötig.
- **Nicht in Fahrt getestet.** Geprüft mit nachgestellten Straßen in Unit-Tests und gegen die NRW-Karte selbst
  (Stand 2026-10-04, 9×9 Kacheln): Von 346 Kreuzungen auf verschiedenen Ebenen wurden 252 erkannt, bei den übrigen
  bleibt es bei der Warnung; von 2551 ebenerdigen Einmündungen wurde keine fälschlich als andere Ebene gewertet.

## Radweg neben der Fahrbahn

Liegt die Karte auf dem Pi und ist man als Radfahrer unterwegs, stellt its-rx fest, ob man auf einem baulich
getrennten Radweg fährt. Dann erscheint unten rechts das blaue Radweg-Schild, und Fahrzeuge auf der Fahrbahn
daneben lösen keine Warnung aus.

- **Radweg erkannt**, wenn eines von beiden gilt:
  - Man liegt auf einem eigenen Radweg der Karte (höchstens 8 m daneben, Fahrtrichtung passt) und näher an ihm als
    an der nächsten Straße. Das sind in OSM `highway=cycleway` und Pfade mit `bicycle=designated` – auch Radwege
    hinter Leitplanken an Landstraßen und Brücken. Feld- und Waldwege zählen nicht.
  - Die Straße hat auf der eigenen Seite einen Radweg als Eigenschaft (`cycleway=track`, auch `:right`, `:left`,
    `:both`), und man fährt mindestens 3,5 m rechts der Straßenmitte. Radfahrstreifen auf der Fahrbahn zählen nicht.
- **Keine Warnung** für ein Fahrzeug nur, wenn alles zutrifft: Es fährt in gleicher Richtung (Kurs bis 60°
  abweichend), blinkt nicht (auch kein Warnblinker), liegt eindeutig auf der Straße neben dem Radweg – dahinter,
  daneben oder voraus –, diese ist kein Kreisverkehr, und ein eigener Radweg kreuzt die Fahrbahn auf den nächsten
  60 m nicht. Das Fahrzeug bleibt als unkritisches Objekt im Lagebild.
- **Abbieger warnen weiter:** Wer blinkt, wird bewertet wie bisher. Wer ohne Blinker abbiegt, fällt aus der Regel,
  sobald sein Kurs mehr als 30° von der Straße abweicht – also erst im Abbiegen, so spät wie ohne Karte auch.
- **Grenze der Genauigkeit:** Ob man auf dem Radweg oder auf der Fahrbahn fährt, entscheidet beim Radweg als
  Eigenschaft der Straße allein der seitliche Abstand zur Straßenmitte. GNSS ist nur auf einige Meter genau. Fährt
  man auf der Fahrbahn und die Position liegt fälschlich 3,5 m rechts, fehlt die Warnung vor einem Fahrzeug von
  hinten; das Schild in der Anzeige zeigt, wovon its-rx gerade ausgeht.
- **Nicht erfasst:** Radwege auf der linken Straßenseite (Zweirichtungsradwege), sofern sie nicht als eigener Weg
  in der Karte liegen. Gegenverkehr auf der Fahrbahn behandelt weiter die Parallelverkehr-Regel.
- **Ältere Karten** kennen keine Radweg-Kennzeichen und ändern nichts. Die Karte muss neu gebaut und auf den Pi
  gespielt werden; für die App ist ein neuer Import nicht nötig.
- **Nicht in Fahrt getestet.** Geprüft mit Unit-Tests und im Simulator auf der NRW-Karte (Stand 2026-10-06).

## Darstellung

**Ausschnitt:** Das Lagebild zoomt mit dem Tempo. Bis zum näheren Bildrand reicht die Strecke der nächsten
8 Sekunden, mindestens 25 m (Stand bis etwa 11 km/h) und höchstens 150 m; bei 18 km/h sind es 40 m. Der Maßstab
wird weich nachgeführt. In den Einstellungen (App und Display am Pi) lässt er sich auf nah (25 m), mittel (60 m)
oder weit (150 m) festlegen. Fahrzeug-Symbole behalten ihre Größe und stehen an ihrer wirklichen Stelle, auch wenn
sie dabei das eigene Symbol in der Mitte überdecken; was außerhalb liegt, erscheint als Sprechblase am Rand.

- Das Rad steht in der Mitte, die Fahrtrichtung zeigt nach oben; ohne bekannte Fahrtrichtung ist Norden oben.
- Warnsymbole sitzen weiterhin am Bildrand in der Richtung, aus der die Gefahr kommt – nicht an der Kartenposition.
- Die Karte braucht die eigene Position. Die schickt its-rx im Lagebild mit.

## Technik

- **Format „CBRM2“:** eine Datei mit Index und zlib-komprimierten Web-Mercator-Kacheln (Zoom 14, etwa 1,5 km Kantenlänge
  in NRW), je Linienzug Klasse, Einbahn-, Kreisverkehr- und Radweg-Kennzeichen, Ebene und Tempolimit. Beschreibung in `tools/roadmap/roadmap.py`.
  Ältere „CBRM1“-Karten zeigt die App weiter an, aber ohne Tempolimit.
- **Ampeln ohne Formatwechsel:** Sie stehen je Kachel **hinter** den Linienzügen, angekündigt durch Bit 0 im
  bisher reservierten Byte 9 des Kopfes. Leser, die nach dem letzten Linienzug aufhören, überlesen sie – die
  Android-App, der Browser und ältere its-rx-Stände lesen solche Karten unverändert. Umgekehrt erkennt ein
  neuer Leser am fehlenden Kennzeichen, dass eine ältere Karte nichts über Ampeln weiß; das ist etwas anderes
  als „hier ist keine Ampel".
- **App:** `RoadMapFile` liest den Index einmal und Kacheln bei Bedarf. Die Anzeige holt sie unter `/map/<zoom>/<x>/<y>`
  vom App-internen Ursprung; fremde Adressen nimmt sie als Kartenquelle nicht an.
- **Browser am Pi:** zeigt keine Karte, its-rx liefert keine Kacheln aus.
- **its-rx:** liest dieselbe Datei (`src/map/`) für die Einmündungs-Erkennung und die Ebenen-Prüfung.

## Lizenz der Kartendaten

© OpenStreetMap-Mitwirkende, Open Database License (ODbL). Der Hinweis steht in der App unter Menü → Karten und klein im Kartenbild.
Wer eine Kartendatei weitergibt, muss den Hinweis mitgeben.
