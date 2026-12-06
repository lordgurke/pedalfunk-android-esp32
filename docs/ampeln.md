# Ampeln (SPATEM/MAPEM)

its-rx wertet die Nachrichten von Ampelanlagen aus und meldet die Ampel, auf die das Rad gerade zufährt.

> **Stand 2026-10-02:** Getestet mit Unit-Tests gegen echte (anonymisierte) Nachrichten und live über die
> [MQTT-Brücke](mqtt-bridge.md) mit fester Ego-Position, im Container und auf dem Pi 5, Anzeige in der App per BLE.
> Noch nicht in Fahrt und nicht mit eigener Funkkarte getestet. Die Restzeit-Auswertung ist nur mit selbst
> erzeugten Nachrichten getestet, weil die Anlagen im eigenen Empfangsbereich keine Restzeiten senden.
>
> **Stand 2026-10-04:** Gegen einzelne echte Nachrichten zweier fremder Anlagen mit Restzeit geprüft (eine mit
> festem 60-s-Horizont, eine mit herunterzählender Restzeit und zweiteiliger MAPEM) – nur Dekoder und Zuordnung,
> nicht die Anzeige und nicht über einen Phasenwechsel hinweg.

## Was ankommt

| Nachricht | BTP-Port | Inhalt | Rate (beobachtet) |
|---|---|---|---|
| MAPEM | 2003 | Geometrie: Fahrstreifen je Zufahrt, Signalgruppe und Fahrtrichtung je Verbindung | etwa 1 pro Sekunde |
| SPATEM | 2004 | Zustand je Signalgruppe (Rot, Rot-Gelb, Grün, Gelb, …), optional mit Restzeit | 3 bis 10 pro Sekunde |

Die Anlagen im eigenen Empfangsbereich senden **keine Restzeiten**. Andere tun es, in zwei Spielarten:
nur das früheste Ende (zählt herunter), oder frühestes, spätestes und wahrscheinliches Ende samt den folgenden Zuständen.

## Restzeit

Sendet eine Anlage Restzeiten (`timing` in der SPATEM), zeigt die Anzeige sie in Sekunden unter dem Signalgeber.

- **Quelle:** `likelyTime`, sonst `minEndTime`. Ist nur das früheste Ende bekannt (`maxEndTime` fehlt oder ist später),
  steht ein „≥“ davor: Der Zustand dauert mindestens so lange.
- **Horizont statt Prognose:** Ist `likelyTime` gleich `maxEndTime`, aber später als `minEndTime`, gilt ebenfalls nur
  das früheste Ende mit „≥“. Beobachtet bei einer Anlage, die in Grün ruht und dauerhaft „in 60 s“ meldet.
- **Uhr:** Gerechnet wird gegen den Zeitstempel der Anlage in derselben Nachricht (`moy`, `timeStamp`).
  Die Uhr des Pi spielt keine Rolle. Fehlt der Zeitstempel, gibt es keine Restzeit.
- **Zwischen zwei SPATEM** läuft die Restzeit mit dem Alter der letzten Nachricht weiter herunter.
- **Zeitstempel im Sekundentakt:** Manche Anlagen senden zehnmal pro Sekunde, stellen ihren Zeitstempel aber nur
  einmal pro Sekunde weiter. Dann zählt, wann ein Zeitstempel zum ersten Mal ankam – sonst wäre die Restzeit bis zu
  1 s zu hoch. Bleibt er länger als 3 s stehen, gilt wieder das Alter der letzten Nachricht.
- **Kein errechneter Countdown:** Aus beobachteten Umläufen wird nichts geschätzt.
- **Ankunftsprognose:** Mit Restzeit zeigt die Anzeige unter dem Signal ✓ (bei Ankunft Grün) oder ✗ (bei Ankunft Rot),
  gerechnet mit der aktuellen Geschwindigkeit. Nur wenn die Aussage sicher ist: Ein „mindestens“ sagt nichts darüber,
  wann ein Zustand endet. Unter etwa 5 km/h gibt es keine Prognose.

## Ansage vor dem Wechsel

5 Sekunden bevor Rot oder Grün der eigenen Zufahrt endet, sagt die App es an: „Noch fünf Sekunden bis Grün“,
„Noch fünf Sekunden bis Rot für Linksabbieger“.

- **Nur bei verlässlicher Restzeit.** Nennt die Anlage nur das früheste Ende („≥“), gibt es keine Ansage.
- **Gemeint ist das Ende der laufenden Phase**, so wie die Anlage es meldet. Nach Grün kommt meist erst Gelb –
  „bis Rot“ heißt dann: in 5 Sekunden ist Grün vorbei. Die Ansage soll den Blick zurück zur Ampel lenken.
- **Je Phase einmal.** Wechseln alle Fahrtrichtungen zugleich, entfällt der Zusatz; sonst nennt die Ansage,
  für wen sie gilt (Linksabbieger, Geradeausfahrer, Rechtsabbieger).
- **Kommt die Ampel später in Reichweite**, wird bis 3,5 s vor dem Wechsel noch angesagt (mit der wirklichen
  Restzeit, etwa „noch vier Sekunden“), danach nicht mehr.
- **Auch bei ausgeschalteter Anzeige:** its-rx schickt dafür ein eigenes Ereignis (`signal-change`), die App braucht
  das Lagebild nicht. Kurzer Hinweiston, keine Vibration, keine Benachrichtigung – es ist keine Warnung.
- **Abschaltbar** in den Einstellungen der App („Ampelwechsel 5 Sekunden vorher ansagen“).
- Geprüft mit dem [Simulator](simulator.md) bis zum Ereignis; die Ansage selbst ist am Smartphone nicht gehört worden.

## Zuordnung

`TrafficLightTracker` (`src/core/`) bestimmt die **Zufahrt**, nicht den Fahrstreifen – dafür ist GNSS am Rad zu ungenau.

- **Zufahrt passt**, wenn der Kurs des Rads höchstens 45° von der Zufahrtsrichtung abweicht, die Haltlinie
  höchstens 250 m voraus liegt und der Querabstand zur Zufahrtsachse klein genug ist (15 m plus 25 % der Entfernung).
- **Mehrere Kandidaten:** Es gewinnt die nächste Haltlinie. Passen zwei Zufahrten derselben Kreuzung
  (sie laufen spitz zusammen), gewinnt die, deren Richtung besser zum Kurs passt.
- **Zufahrts-ID ist nicht alles:** Fahrstreifen derselben Zufahrts-ID, deren Richtungen mehr als 25° auseinanderliegen,
  gelten als getrennte Zufahrten. Beobachtet: eine ID für zwei Fahrstreifengruppen mit eigenen Signalen.
- **Fahrstreifen:** Gibt es in der Zufahrt Fahrstreifen mit Radverkehr, zählen nur diese (also z.B. keine reine Busspur).
  Das gilt für die Rolle „Fahrrad“, siehe unten.
- **Je Fahrtrichtung** (links, geradeaus, rechts) ein Signal. Gelten mehrere Signalgruppen, gewinnt die einschränkendste.
- **Fahrtrichtung ohne Angabe:** Nennt die MAPEM keine, ergibt sie sich aus dem Winkel zwischen Zufahrt und Ausfahrt
  (bis 45° geradeaus). Ist die Ausfahrt unbekannt, gilt geradeaus.
- **Mehrteilige MAPEM:** Große Kreuzungen kommen in mehreren Nachrichten (gleiche Kreuzung, verschiedene `layerID`).
  Die Teile werden zusammengeführt; ein Teil, der 60 s nicht mehr kam, fällt weg.
- **Haltlinie überfahren:** Die Anzeige bleibt noch 8 m bestehen (GNSS-Fehler beim Warten), danach gilt die nächste Anlage.
- **Veraltet:** Ohne SPATEM in den letzten 2 Sekunden wird nichts angezeigt.
- **Ohne Kurs** (kein Fix, noch nie gefahren) gibt es keine Zuordnung. Im Stand gilt der letzte gültige Kurs.
- **Andere Ebene** (Brücke, Unterführung): Liegt die Kreuzung laut Straßenkarte auf einer anderen Ebene als
  der eigene Weg, zählt die Zufahrt nicht. Das braucht es, weil die MAPEM **keine Höhe tragen** – bei allen
  bisher gehörten Anlagen fehlt `refPoint.elevation`. Ohne Karte, ohne Kurs oder wenn die Karte nichts
  Eindeutiges sagt, wird angezeigt.

Schlüssel einer Kreuzung ist Station plus Kreuzungs-ID: In der Praxis senden benachbarte Anlagen dieselbe ID.

## Rolle: Fahrrad, Auto, Fußgänger

Die Rolle bestimmt, welche Signale einer Kreuzung gelten. Sie wird in der App eingestellt und per `config` an its-rx
geschickt; `[traffic-lights] role` in der Konfiguration ist nur der Wert beim Start.

| Rolle | Auswahl |
|---|---|
| Fahrrad (Standard) | Zufahrt; Fahrstreifen mit Radverkehr bevorzugt |
| Auto | Zufahrt; Fahrstreifen für den allgemeinen Kfz-Verkehr bevorzugt, keine Rad- und reinen Busstreifen |
| Fußgänger | Fußgängerfurten statt Zufahrten |

**Fußgänger:** Eine Furt besteht in der MAPEM aus zwei Enden (je Bordstein eines), oft mit eigener Signalgruppe je
Gehrichtung. Es gilt die Furt, an deren Bordstein man steht: höchstens 15 m davor und 10 m seitlich.
Wer steht, bekommt das Signal des näheren Bordsteins – eine Fahrtrichtung braucht es dafür nicht.
Wer geht, bekommt das Signal seiner Gehrichtung, auch jenseits der Mitte. Gemeldet wird ein einzelnes Signal und
die Entfernung bis zum Bordstein; die Anzeige zeigt einen Fußgänger statt des Richtungspfeils.

Liegen zwei Furt-Enden dicht beieinander (an Ecken üblich), entscheidet die Nähe – bei wenigen Metern GNSS-Fehler
kann das die falsche Furt sein.

## Fußgänger beim Abbiegen

Kreuzt ein Abbiegeweg der eigenen Zufahrt eine Fußgängerfurt, deren Signal gerade Grün zeigt, erscheint am Signalgeber
dieser Fahrtrichtung ein gelber Punkt mit Fußgänger. Typischer Fall: Rechtsabbiegen bei „bedingt verträglichem“ Grün.

- **Zuordnung:** Der Abbiegeweg wird aus der MAPEM angenähert – von der Haltlinie zum Beginn des Ausfahrt-Fahrstreifens
  und 15 m entlang der Ausfahrt zurück in die Kreuzung. Jede Furt, die eine dieser Strecken schneidet, zählt.
- **Beide Gehrichtungen** einer Furt zählen; es reicht, wenn eine Grün zeigt.
- **Nicht bei eigenem Rot** (auch nicht bei Rot-Gelb): Dann fährt man nicht, der Punkt wäre nur Unruhe.
- **Unbekannt zählt nicht:** Meldet die Anlage für die Furt „nicht verfügbar“ oder „aus“ (etwa Anforderungsampeln),
  gibt es keinen Punkt. Ein fehlender Punkt heißt also nicht, dass niemand quert.
- **Grün heißt „dürfen gehen“**, nicht „es geht jemand“. Die Anlage sieht keine Fußgänger.
- Gilt für die Rollen Fahrrad und Auto.

### Ansage „Fußgänger kreuzen“

Springt die eigene Ampel auf Grün und zeigt eine Furt auf dem eigenen Weg ebenfalls Grün, sagt die App:
„Fußgänger kreuzen“, „Fußgänger kreuzen beim Rechtsabbiegen“, „… beim Abbiegen“ (links und rechts).

> **Stand 2026-10-10:** per Unit-Test geprüft (Auslösung, Kodierung, Ansagetext). An einer echten Ampel und
> am Smartphone ist die Ansage nicht gehört worden.

- **Nur für Wartende:** Im Moment des Wechsels höchstens 2 m/s schnell und höchstens 40 m vor der Haltlinie.
  Wer bei Grün durchrollt, bekommt nichts – sonst käme die Ansage an fast jeder Kreuzung.
- **Der Wechsel muss beobachtet sein.** Zeigt die Ampel schon Grün, wenn sie in Reichweite kommt, gibt es keine Ansage.
- **Je Grünphase einmal.** Schaltet die Furt erst bis zu 3 s nach dem eigenen Signal auf Grün, zählt das noch.
- **Zusatz nur, wenn nötig:** Betrifft es alle Fahrtrichtungen der Zufahrt, entfällt er.
  Die App weiß nicht, wohin man fährt, und nennt deshalb die betroffenen Richtungen.
- **Keine Ansage heißt nicht „frei“.** Es gelten dieselben Grenzen wie beim gelben Punkt: unbekannte Furt-Signale
  zählen nicht, und nicht jede Furt lässt sich einem Abbiegeweg zuordnen.
- **Auch bei ausgeschalteter Anzeige:** eigenes Ereignis (`crossing`). Kurzer Hinweiston, keine Vibration,
  keine Benachrichtigung.
- **Abschaltbar** in den Einstellungen der App. Aus: auch kein Ton.
- Eine Ansage für kreuzende Fahrzeuge gibt es noch nicht, siehe [plan-kreuzung.md](plan-kreuzung.md).

## Ganze Kreuzung im Lagebild

Einschaltbar zeichnet das Lagebild alle Zufahrten und Fußgängerfurten der nächsten Ampelkreuzung in der Farbe ihres
Signals. So sieht man, was die anderen sehen – etwa bei einer Radampel mit Grün in alle Richtungen.

> **Stand 2026-10-10:** Tracker, Protokoll und Dekodierung sind per Unit-Test geprüft, auch gegen die echte
> (anonymisierte) Kreuzung. Die Anzeige ist nur mit einer konstruierten Kreuzung im Browser angesehen.
> Über BLE, am Gerät und an echten Anlagen ist nichts davon gelaufen.

> **Rot für die anderen heißt nicht „frei“.** Es gilt die eigene Ampel. Rotlichtfahrer, Fahrzeuge ohne Signal
> (Grünpfeil, Ausfahrten) und Anlagen mit lückenhaften Daten tauchen nicht auf. Deshalb ist die Sicht ab Werk aus.

- **Einschalten:** App unter Einstellungen → Lagebild („Ampeln der ganzen Kreuzung zeigen“), am Pi-Display im
  Einstellungsdialog. Die beiden Schalter sind unabhängig.
- **Welche Kreuzung:** die nächste mit frischer SPATEM, deren Referenzpunkt höchstens 150 m entfernt ist.
  Sie hängt weder vom Kurs noch von der Rolle ab und bleibt auch im Stand und auf der Kreuzung stehen.
- **Darstellung:**
  - Zufahrts-Fahrstreifen als kurze Linie mit Querbalken an der Haltlinie. Radstreifen schmaler, sonstige
    (z.B. Busspur) blass.
  - Furten gestrichelt von Bordstein zu Bordstein. Beide Gehrichtungen sind ein Element; zeigen sie Verschiedenes,
    gilt das einschränkendere Signal.
  - Rot, Gelb, Grün; Grau für unbekannt oder dunkel. Bedingt verträgliches Grün („Vorrang beachten“) gestrichelt.
  - Eigene Zufahrt bzw. Furt hell umrandet.
- **Mehrere Signale auf einem Fahrstreifen:** Der Querbalken ist je Fahrtrichtung geteilt, aus Sicht des Ankommenden
  links – geradeaus – rechts. Die Linie zeigt das einschränkendste Signal: Ein Fahrstreifen mit „links Rot,
  geradeaus Grün“ erscheint rot, das Grün steckt im Balken.
- **Lesbarkeit:** Im nahen Ausschnitt (25 m, die Automatik wählt ihn im Stand) gut, im mittleren (60 m) ist die
  Kreuzung klein und der geteilte Balken kaum zu unterscheiden.
- **Art des Fahrstreifens:** nach den Angaben der MAPEM. Macht sie nirgends eine, gelten alle als Kfz-Fahrstreifen.
- **Lage:** Die Linien kommen aus der MAPEM, die Straßen aus OpenStreetMap. Ein Versatz von ein paar Metern ist normal.
- **Länge:** Gezeichnet wird, was die MAPEM hergibt, höchstens sechs Knoten je Fahrstreifen ab der Haltlinie.
  Die Anlagen im eigenen Empfangsbereich senden nur 5 bis 17 m.
- **Grenzen:** höchstens 48 Elemente je Kreuzung.

Noch nicht umgesetzt sind Ansagen („Fußgänger kreuzen“, „Fahrzeuge kreuzen“), siehe [plan-kreuzung.md](plan-kreuzung.md).

### Kreuzung auf einer Brücke

Gemessen an einer Fahrt vom 2026-11-01 (Radweg unter der Kreuzung 30237, Wuppertal): Ohne die
Ebenen-Prüfung lief die Kreuzungssicht 37 s lang für eine Kreuzung, die sechs Meter über dem Radweg
liegt. Die Ampel selbst kam nur deshalb nicht, weil die Haltlinie längs knapp außerhalb lag – quer
waren es zeitweise 3 m.

Die Ebene der Kreuzung kommt aus den **in der Karte eingetragenen Ampeln** (`highway=traffic_signals`
und ampelgeregelte Furten, siehe [karte.md](karte.md)): Es gilt die Ebene der nächstgelegenen Ampel im
Umkreis von 30 m. Sie stehen genau dort, wo die Kreuzung ist, und sind damit verlässlicher als der
MAPEM-Referenzpunkt, der zwischen den Fahrbahnen liegen kann.

An der gemessenen Stelle: acht Ampeln im Umkreis von 30 m um den Referenzpunkt, sechs davon auf der
Brücke, die beiden nächsten (3 m und 4 m) ebenfalls. Zum Vergleich die ebenerdige Kreuzung 30217 –
dort liegen alle drei auf Ebene 0, die Anzeige bleibt also.

**Rückfall ohne Ampeln in der Karte** (ältere Karten, Gegenden ohne Kartierung): Dann entscheidet die
Zuordnung der Punkte zu einem Weg. Für die Kreuzungssicht werden dabei Referenzpunkt **und**
nächstgelegene Haltlinie geprüft, weil die Rampen einer Brücke ebenerdig beginnen und je nach
Blickrichtung mal der eine, mal der andere Punkt sauber zugeordnet wird; meldet einer von beiden eine
andere Ebene, gilt die Kreuzung als fremd. Für die Ampel einer einzelnen Zufahrt zählt nur deren
Haltlinie – wer die ebenerdige Rampe hochfährt, steht wirklich vor dieser Ampel.

Gemessen am Mitschnitt vom 2026-11-01: ohne Prüfung 37,4 s Kreuzungssicht für die Brücke, mit der
Linien-Zuordnung allein 12,8 s, mit den Ampeln der Karte 0,8 s.

## Protokoll

Das Lagebild (`situation`) trägt die Ampel als optionales Feld, es gibt keine eigene Nachricht:

- **JSON (WebSocket):** `"trafficLight": null` oder
  `{"stationId": …, "kind": "approach", "distance": 57, "signals": [{"maneuver": "left", "state": "red"}, …]}`.
  Bei einer Fußgängerfurt `"kind": "crosswalk"` mit genau einem Signal.
  Mit Restzeit zusätzlich `"remaining": 12.3, "minimum": true` je Signal, mit querenden Fußgängern `"pedestrians": true`.
- **CBOR (BLE):** Schlüssel 5, siehe `src/protocol/message_cbor.hpp`. Fehlt ohne Ampel voraus.
- **Statistik:** `spatem` und `mapem` zählen die dekodierten Nachrichten.
- **Ansage:** Ereignis `{"type": "event", "kind": "signal-change", "to": "green", "seconds": 4.9, "maneuvers": ["left"]}`;
  `maneuvers` leer = alle Fahrtrichtungen der Zufahrt. CBOR: Ereignis-Art 7 mit den Schlüsseln 14–16.
- **Kreuzende Fußgänger:** Ereignis `{"type": "event", "kind": "crossing", "who": ["pedestrians"], "maneuvers": ["right"]}`;
  `maneuvers` leer = auf allen Fahrtrichtungen. CBOR: Ereignis-Art 8 mit den Schlüsseln 15 und 17.
  Ältere App-Versionen verwerfen die unbekannte Ereignis-Art.
- **Rolle:** Client → Pi `{"type": "config", "role": "pedestrian"}` (CBOR: Nachricht 17). Der Status meldet die
  gültige Rolle zurück (`role`), damit die App sie nach einem Neustart des Pi erneut setzen kann.

Die Kreuzungssicht kommt je nach Weg verschieden:

- **JSON (WebSocket):** Feld `junction` in jedem Lagebild, `null` oder vollständig mit Geometrie:
  `{"stationId": …, "version": 7, "lat": …, "lon": …, "elements": [{"kind": "cycle", "points": [[0, -10], [0.5, -30]],
  "signals": [{"maneuver": "left", "state": "red"}, …], "own": true}, …]}`.
  `points` in Metern nach Osten und Norden ab dem Referenzpunkt; `kind` ist `motor`, `cycle`, `other` oder `crosswalk`.
- **CBOR (BLE), nur auf Bestellung:** Die Geometrie kommt als eigene Nachricht `junction` (Typ 4) über die
  Characteristic des Lagebilds – bei neuer Kreuzung oder Geometrie und zur Sicherheit alle 10 s. Das Lagebild trägt
  unter Schlüssel 6 nur die Phasen in der Reihenfolge der Geometrie und die Indizes der eigenen Elemente.
  An der echten Kreuzung aus den Tests (10 Fahrstreifen, 3 Furten): 195 Byte Geometrie, 19 Byte je Lagebild.
- **Bestellung:** `config` mit `junction` (CBOR: Schlüssel 2). Sie gilt für den BLE-Transport, bis its-rx neu startet;
  die App schickt sie deshalb bei jedem Verbinden. Ob its-rx das kann, zeigt Bit 3 in `features` des Status.
- **`version`** zählt über alle Kreuzungen fort und ändert sich nur mit der Geometrie. Die App zeichnet nichts,
  wenn Version oder Zahl der Signale nicht zur gehaltenen Geometrie passen.

Ältere App-Versionen ignorieren die neuen Felder und die neue Nachricht.

## Anzeige

In der Hinweiszeile erscheint je Fahrtrichtung ein Signalgeber mit Pfeil, daneben die Entfernung zur Haltlinie.
Die leuchtende Lampe sitzt wie am echten Signalgeber (oben Rot, unten Grün), ist also auch ohne Farbe lesbar.
Die App zeigt dieselbe Anzeige und sagt den Wechsel an, siehe „Ansage vor dem Wechsel“.

**Bedingt verträgliches Grün** (`permissive-Movement-Allowed`, z.B. Abbiegen mit Gegenverkehr) bekommt
einen gestrichelten Ring um die grüne Lampe – dasselbe Zeichen wie die gestrichelte Linie in der
Kreuzungssicht, und ohne Farbe lesbar. Geschütztes Grün (`protected-Movement-Allowed`) bleibt die blanke
Lampe: Dort ist der Weg frei, ohne dass man auf Gegenverkehr achten müsste. Das Gehäuse bleibt davon
unberührt – gestrichelt heißt dort „unbekannt oder aus“. Die Textzeile nennt es ebenfalls
(„Grün, Vorrang beachten“).

> Nicht jede Anlage macht den Unterschied: Die Anlage V01-02 in Wuppertal (Cohda) sendet nur `permissive`,
> die Siemens-Anlagen am Straßenzug beides. Wo eine Anlage alles als `permissive` meldet, steht der Ring
> also auch bei geschütztem Grün.

## Grenzen

- **Keine Signaturprüfung**, wie bei CAM und DENM. Die beobachteten Anlagen senden ohnehin unsigniert.
  Eine gefälschte SPATEM könnte also Grün vortäuschen: Die Anzeige ist eine Hilfe, es gilt das echte Signal.
- **Eigene Radsignale** werden nur erkannt, wenn die MAPEM sie als Fahrstreifen mit Radverkehr beschreibt.
- **Nur TS 103 301 in der bisherigen Kodierung** (Vanetza-r1-Typen). Kreuzungen mit berechneten Fahrstreifen
  oder regionalen Erweiterungen in der Knotenliste werden übergangen.
- **its-sim** erzeugt keine SPATEM/MAPEM. Zum Testen dienen die Unit-Tests und die MQTT-Brücke.
