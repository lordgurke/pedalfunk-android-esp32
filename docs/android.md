# Pedalfunk (Android-App)

Die App empfängt über einen **ESP32-C5 am USB des Smartphones**, sagt Warnungen an (Sprache, Ton,
Vibration, Heads-up-Benachrichtigung) und zeigt das Lagebild. Dekodiert und bewertet wird in der
App selbst (`ReceiverEngine`), mit demselben Code wie its-rx auf dem Pi. Die Position kommt vom Smartphone.

> Die Anbindung an einen Pi per Bluetooth hatte die App früher auch; sie ist entfernt
> (Entscheidung vom 2026-10-26: zu klobig, zu schlechter Empfang). Der Pi-Teil des Projekts
> (`src/its-rx`, `ansible`, `kernel`) bleibt bestehen und ist davon unberührt – nur spricht die
> App nicht mehr mit ihm. Die Protokollschicht (CBOR) ist weiterhin mit its-rx geteilt und wird
> gegen dieselben Testvektoren geprüft.

> Stand: Gebaut und mit Unit-Tests geprüft (Protokoll gegen die gemeinsamen Testvektoren, Warnlogik).
> Auf einem Gerät ist die App noch nicht getestet.

## Bauen

```bash
docker compose run --rm build-android    # Tests + dist/pedalfunk-esp32.apk
```

- **Signierschlüssel:** Der Build erzeugt ihn einmalig unter `build/android/` (nicht im Git).
  **Sichern!** Mit einem neuen Schlüssel lässt sich die App nicht mehr aktualisieren, nur deinstallieren und neu installieren.

## Installieren

Per USB mit `adb install -r dist/pedalfunk-esp32.apk`, oder die APK aufs Smartphone kopieren und öffnen.
Dafür musst du „Unbekannte Apps installieren“ für den Dateimanager erlauben.

## Erster Start

Beim ersten Start führt die App durch die **Einrichtung** – ein Schritt je Seite, jeder überspringbar.
Später wieder erreichbar unter **Menü → Einrichtung**; dort zeigt jeder Schritt, ob er schon sitzt.

| Schritt | Was passiert |
|---|---|
| Willkommen | Was die App tut, und dass es immer das gilt, was man selbst sieht |
| Standort | Laufzeit-Berechtigung. „Bei Nutzung der App“ genügt, der Empfang läuft als Vordergrunddienst |
| Benachrichtigungen | Laufzeit-Berechtigung. Ohne sie bleiben Ton und Vibration, aber nichts zu sehen |
| Sperrbildschirm | Sondererlaubnis für Vollbild-Warnungen; die App öffnet die Systemseite |
| Akku-Ausnahme | Ebenfalls über die Systemseite. Ohne sie hält Android die App im Hintergrund an |
| ESP32 am USB | Erklärung. Steckt schon einer, lässt sich der Zugriff gleich erteilen |
| Straßenkarte | Führt auf die Kartenseite: Region laden oder Datei wählen |

> **USB-Zugriff lässt sich nicht vorab erteilen.** Android vergibt ihn nur für ein angestecktes Gerät.
> Steckt beim Einrichten keiner, kommt die Frage beim ersten Anstecken – dort den Haken bei
> „Immer für dieses Gerät verwenden“ setzen, dann kommt sie nicht wieder.

**Danach startet der Empfang von selbst**, sobald die App im Vordergrund ist. Es gibt nur einen Weg zum
Empfänger, also gibt es nichts zu wählen: Steckt kein ESP, wartet der Dienst auf ihn – das ist der richtige
Zustand, nicht „gestoppt“. Beendet wird über **Menü → Beenden**.

> Der Vordergrunddienst meldet sich mit dem Typ an, der gerade gilt: `connectedDevice` nur bei
> gestecktem ESP32, sonst `location` oder – wenn auch der Standort fehlt – `specialUse`. Seit Android 14
> beendet das System die App, wenn der Typ nicht zur Lage passt; `connectedDevice` ohne Gerät ist nicht
> erlaubt. Steckt der ESP32 später dazu, zieht der Dienst den Typ nach.

Noch zu empfehlen:

- Bei **OxygenOS** zusätzlich zur Akku-Ausnahme: Einstellungen → Apps → Pedalfunk → Akku →
  **„Nicht einschränken“**, und „Automatischer Start“ erlauben, falls angeboten. In der Übersicht der
  zuletzt verwendeten Apps die App **sperren** (Schloss-Symbol).
- **Menü → Debug → „Benachrichtigungen testen“:** Sprachausgabe, Ton und Vibration je Stufe prüfen
  (Hinweis, Gelb, Rot). Die Meldung kommt nach fünf Sekunden.
  Deutsche Sprachausgabe muss installiert sein: Einstellungen → System → Sprache → Sprachausgabe.
- **Menü → Debug → „Strecke aufzeichnen“:** Fahrt zum späteren Auswerten aufzeichnen, auch ohne
  Empfänger – siehe [aufzeichnung.md](aufzeichnung.md).

## Verhalten

| Ereignis | Ausgabe |
|---|---|
| Warnung beginnt (Gelb) | Hinweiston, „Links ein Auto“, kurze Vibration |
| Warnung beginnt/steigt auf Rot | harter Warnton, „Rechts ein Lkw“, dreifache Vibration, unterbricht laufende Ansagen |
| Warnung besteht (Gelb) | Piepsen wie bei der Einparkhilfe: je näher das Fahrzeug, desto schneller (40 m: jede Sekunde, 5 m: alle 0,15 s) |
| Warnung besteht (Rot) | der harte Warnton wiederholt sich alle 0,8 s |
| Nur die Richtung ändert sich | nichts (Anzeige aktualisiert sich) |
| Warnung endet | nichts |
| Einsatzfahrzeug mit Blaulicht/Martinshorn | Hinweiston, „Hinten ein Einsatzfahrzeug“, kurze Vibration |
| DENM (Baustelle, Stauende …) | Hinweiston, „Baustelle in 150 Metern“ |
| Verbindung länger als 5 s weg | „Verbindung zum Warner verloren“ |

Die eingeblendete Benachrichtigung zu einer Warnung ist lautlos: Ton und Vibration macht die App selbst.
Sonst käme zusätzlich der Benachrichtigungston des Systems.

- **Ansagen** nennen die Richtung zuerst. Die Dringlichkeit trägt der Ton davor, nicht der Text.
- **Steht der Empfang still**, bleibt die Karte stehen, das eigene Symbol tritt ab und darüber liegt
  ein Warndreieck mit dem Grund darunter: „ESP nicht angeschlossen“, „ESP meldet sich nicht“,
  „Funkempfänger nicht bereit“ oder „Keine Position“. Ein leeres Lagebild sähe sonst aus wie „nichts in
  der Nähe“ – der gefährlichste aller Irrtümer. Die Karte kommt vom Smartphone und hat mit dem Empfänger
  nichts zu tun; nur ohne Position fehlt auch sie.

  Die Reihenfolge der Gründe: Ohne Position zuerst (dann fehlt auch die Karte), danach der Empfänger,
  zuletzt sein Funk.

  Der Hinweis liegt als eigene Schicht über dem Lagebild, nicht darin: Dessen Koordinatensystem
  bekommt seinen Maßstab erst beim Zeichnen, und ohne Position wird gar nicht gezeichnet – ausgerechnet
  dann soll der Hinweis aber stehen.
- **Eigene Geschwindigkeit** steht unter dem Lagebild rechts neben dem Tempolimit, in einem Kasten mit
  hellgrauem Rahmen. Über dem Limit wird die Schrift gelb, ab 5 km/h darüber rot. Ohne bekanntes Limit
  (und auf Wegen ohne Limit) bleibt sie weiß – die 5 km/h sind Luft für Messfehler und den Vorlauf des
  Tachos, damit nicht jede Ungenauigkeit alles rot färbt.
- **Piepsen nach Abstand** läuft unabhängig von der Sprachausgabe und auch unter der Ansage weiter. Es gilt das nächste Fahrzeug,
  vor dem gewarnt wird; Fahrzeuge, die für das Rad bremsen („Aufmerksamkeit“), piepsen nicht. Dafür holt die App das
  Lagebild während einer Warnung auch im Hintergrund. Kommt 2 s lang kein Lagebild, verstummt das Piepsen.
- **Einstellungen** (im Menü), wirken sofort. Die Vorgaben sind zurückhaltend – unterwegs soll das Smartphone
  nicht dauernd reden, und was wirklich wichtig ist, bleibt hörbar:

  | Einstellung | Vorgabe |
  |---|---|
  | Sprachausgabe gelbe Warnung | **aus** (Ton und Vibration bleiben) |
  | Sprachausgabe rote Warnung | **kurz** („Neun Uhr!“) |
  | Zustand ansagen | **aus** |
  | Blinker-Klicken | **aus** |
  | Warnungen als Benachrichtigung | **aus** (das Aufwecken des Bildschirms ist davon unabhängig) |

- **Einstellungen** (im Menü), wirken sofort:
  - Richtungsangaben als „Hinten links“ oder als Uhrzeit „Auf sieben Uhr“ (12 Uhr = vorn). Die Uhrzeit gibt es nur
    mit bekannter Fahrtrichtung und einem its-rx, das sie mitsendet; sonst bleibt es bei der bisherigen Angabe.
  - Sprachausgabe, getrennt einstellbar. Ist sie aus, bleiben Töne und Vibration:
    - Gelbe Warnung und rote Warnung je vollständig („Auf neun Uhr ein Auto“), kurz („Neun Uhr!“) oder aus.
      „Aufmerksamkeit“ (ein Fahrzeug bremst für das Rad) zählt zu Gelb.
    - Ampel-Countdown („Noch fünf Sekunden bis Grün“); aus: nur der Hinweiston.
    - „Fußgänger kreuzen“ beim Sprung der eigenen Ampel auf Grün, siehe
      [ampeln.md](ampeln.md#ansage-fußgänger-kreuzen); aus: auch kein Ton.
    - Einsatzfahrzeuge und Gefahrenstellen; aus: nur der Hinweiston.
    - Zustand („Warner verbunden“, „Verbindung verloren“, „Funkempfänger nicht bereit“); aus: stumm, diese
      Meldungen haben keinen Ton. Einen Ausfall hört man dann nicht.
  - Warnungen als Benachrichtigung einblenden (Standard: an). Android reicht sie auch an eine gekoppelte
    Smartwatch weiter – nützlich, wenn das Smartphone nicht am Lenker sitzt. Aus: kein Banner mehr über dem Lagebild
    oder anderen Apps und nichts auf der Uhr; Ansage, Töne und Vibration bleiben. Die Dauer-Benachrichtigung des Dienstes bleibt.
  - Bildschirm bei Warnungen aufwecken (Standard: an), siehe [Bildschirm aufwecken](#bildschirm-aufwecken).
    Beide Schalter sind unabhängig voneinander.
  - Unkritische Fahrzeuge im Lagebild ein- oder ausblenden.
  - Ampeln der ganzen Kreuzung zeigen (Standard: aus), siehe [ampeln.md](ampeln.md#ganze-kreuzung-im-lagebild).
    Braucht ein its-rx, das die Kreuzungssicht kennt; bei einem älteren bleibt der Schalter ohne Wirkung.
  - Staumeldungen ansagen (Standard: aus). Angezeigt werden sie immer. An Ampeln melden Autos häufig „Stau“.
  - Fahrtrichtung „Nur GNSS“ (Standard) oder „GNSS + Gyroskop“, siehe unten.
- **Entfernte Fahrzeuge** (über 150 m) erscheinen als Sprechblase am Rand, die Spitze zeigt in ihre Richtung.
- **Musik und Navigation** werden für Ansagen kurz leiser gestellt (Audio-Ducking wie bei Navigationsansagen).
- **Lagebild** (App im Vordergrund): Der Bildschirm bleibt an, das Lagebild kommt mit 5 Hz.
  Im Hintergrund kommen nur noch Events und alle 20 s ein Status, das spart Akku.
- **Smartphone-GPS:** läuft nur, solange its-rx keinen eigenen GNSS-Fix meldet (Ausnahme: feste Position, siehe unten). Die Statusanzeige zeigt die aktive Quelle.

## Aufbau der Oberfläche

- **Kopfleiste**, von links:
  - Menü (klappt von links auf).
  - Modus als Piktogramm in der blau-grünen Plakette. Tippen öffnet die Auswahl: Fahrrad, E-Scooter, zu Fuß,
    Auto, Motorrad. Der Modus bestimmt die Ampelauswahl, siehe [ampeln.md](ampeln.md). E-Scooter verhalten sich
    wie Fahrräder (auch auf Radwegen), Motorräder wie Autos; nur das Piktogramm unterscheidet sich.
  - Statusanzeige: grün bei „Verbunden“, sonst rot mit dem Zustand, darunter die Positionsquelle.
    Tippen verbindet bzw. trennt (startet bzw. beendet den Dienst).
- **Kopfleiste:** Menü, das Verkehrsmittel als blaue Plakette (Verkehrsblau wie ein StVO-Gebotszeichen),
  drei Statussymbole und rechts der Kompass.

  | Symbol | Kürzel | Grün hinterlegt | Gelb hinterlegt, Warnzeichen in der Ecke |
  |---|---|---|---|
  | Chip | ESP | Empfänger verbunden | kein ESP32 am USB |
  | Antenne | ITS | Funk bereit | Funk nicht bereit, oder der Empfänger meldet sich gar nicht |
  | Satellit | GNSS | Position vorhanden | keine Position |

  - **Auf Gelb wird das Symbol dunkel** – weiß darauf käme nur auf 2,1:1 Kontrast und bliebe unleserlich.
    Auf dem gedämpften Grün (`status_ok`) bleibt es weiß und kommt auf 4,5:1; die Hinterlegung selbst hebt
    sich mit 3,9:1 vom Seitenhintergrund ab. Ein kräftigeres Grün wie die Akzentfarbe hätte unter dem
    weißen Symbol nur 2,3:1.
  - **Das Warnzeichen in der Ecke** sagt dasselbe ohne Farbe – auf die Hinterlegung allein wäre bei
    Rot-Grün-Blindheit kein Verlass. Es liegt teils auf der gelben Hinterlegung, teils auf dem
    Seitenhintergrund und ist deshalb hell gefüllt mit dunklem Rand.
  - **Ein Tippen auf die Symbole zeigt den Zustand im Klartext**, dazu die Zähler der Engine (dieselben
    wie auf der Debug-Seite). Angehalten wird über **Menü → Beenden**.

  Der **Kompass** zeigt mit der roten Spitze nach Norden. Das Lagebild liegt in Fahrtrichtung (oben ist
  voraus), die Nadel dreht also entgegen dem eigenen Kurs. Ohne bekannten Kurs bleibt er leer.

  Dann steht oben mittig im Lagebild ein **„N"**: Ohne eigenen Kurs kann es nicht in Fahrtrichtung liegen und
  liegt nach Norden, das Zeichen sagt also, dass oben Norden ist und nicht voraus. Es kommt, sobald ein
  gezeigtes Fahrzeug über seine absolute Peilung gesetzt werden muss, und verschwindet mit dem ersten Kurs.
  Einen Kurs übernimmt its-rx erst ab 0,8 m/s (`positioning.min-speed-for-course`) oder wenn das Smartphone ihn
  als auch im Stand verlässlich meldet (Sensorfusion) – startet man die App im Stand, liegt das Lagebild
  deshalb zunächst nach Norden.
- **Menü:** Modus, Einstellungen, Karten, Einrichtung, Debug; unten Version und „Beenden“
  (beendet auch den Dienst).
  - **Karten:** geladene Karten, aus Datei laden, löschen, siehe [karte.md](karte.md). Regionen (Bundesländer,
    Kantone) lassen sich vom Kartenserver laden, nur auf Knopfdruck, siehe
    [karten-verteilung.md](karten-verteilung.md#app). Mit „Dieselben Regionen auf den Warner laden“ (Standard: an)
    bestellt die App sie auch beim Pi; der holt sie selbst, sobald er Netz hat. Die Seite zeigt, wie viele
    Regionen dort schon liegen. Braucht einen Pi mit eingerichtetem Lade-Dienst.
  - **Debug:** aktuelle Position mit Kurs und Genauigkeit, feste Position, Probe-Meldungen je Stufe,
    Akku-Ausnahme, Aufzeichnung. Die Genauigkeit gibt es nur, wenn das Smartphone die Position liefert.
- **Lagebild**, darunter links die Ampel der eigenen Zufahrt, rechts Tempolimit (mit Karte) und ganz rechts die
  eigene Geschwindigkeit.
- **Stau** steht im Lagebild statt in der Hinweiszeile: im Ausschnitt eine halbtransparente gelbe Wellenlinie am
  gemeldeten Ort, außerhalb das Stau-Schild mit Entfernung in einer Sprechblase am Rand. its-rx kennt bisher nur
  den Ort der Meldung, nicht die betroffene Strecke.
- **Hinweis beim Start** (experimentell, Verkehrsregeln gelten, Blick auf die Straße): kommt je Start einmal und
  lässt sich mit „Nicht mehr anzeigen“ abschalten.

### Declutter-Mode

Sobald eine konkrete Warnung steht (gelb oder rot), räumt das Lagebild auf und zeigt nur noch die eine Lage:

| | Sonst | Bei Gelb oder Rot |
|---|---|---|
| Sichtweite | wie eingestellt bzw. nach Tempo | so nah wie möglich, aber Fahrzeug und sein Weg bleiben im Bild |
| warnendes Fahrzeug | Symbol am Bildrand in Peilungsrichtung | Symbol an der wirklichen Stelle, darunter eine durchscheinende Scheibe in der Warnfarbe |
| vorhergesagter Weg | – | gepunktete magenta Linie ab dem Fahrzeug |
| Karte, Kreuzung, unkritische Fahrzeuge, Stau | normal | auf 30 % Deckkraft zurückgenommen |
| eigenes Symbol | normal | unverändert |

- **Die Sichtweite wird eingepasst**, nicht auf die nächste Stufe gestellt: Maßgeblich ist der weiteste Punkt,
  der ins Bild muss – das Fahrzeug selbst und das Ende seines Wegs –, begrenzt auf 25 bis 150 m wie sonst auch.
  Passt das Fahrzeug trotzdem nicht (Grenze der Sichtweite, oder sein Abstand ist unbekannt), bleibt es als
  Symbol am Rand wie bisher. Der Randbalken zeigt die Richtung in beiden Fällen.
- **Das eigene Symbol bleibt unangetastet.** Es ist der Bezugspunkt, an dem alles andere gemessen wird;
  zurückgenommen machte es das Bild nur unruhig.
- **Die Scheibe liegt unter allen Symbolen** (eigene Ebene `#focus`, unter Randbalken und eigenem Symbol)
  und ist durchscheinend. Sie führt den Blick an die Stelle, verdeckt dort aber weder das Fahrzeug noch die
  Fahrbahn darunter.
- **Haltezeit 2,5 s** nach dem Ende der Warnung, damit kurze Hinweise die Anzeige nicht hin- und herschalten –
  ein „bremst für einen“ dauert oft nur wenige Sekunden.
- **Den Weg kennt nur die Karte.** Er kommt aus `JunctionAdvisor::predictedPath()`, also derselben Vorhersage,
  mit der bewertet wurde – gezeichnet wird nie etwas anderes als das, was die Warnung ausgelöst hat. Ohne
  geladene Karte, unter dem Mindesttempo oder wo die Karte nichts Besseres weiß als Tempo und Drehrate gibt es
  keinen Weg; dann bleiben Scheibe und eingepasste Sichtweite, die Linie fehlt.
- Übertragen wird der Weg als Versatz in Ost/Nord ab der Position des Fahrzeugs (CBOR-Schlüssel 14 in
  `objects`, 1/10 m; siehe `src/protocol/message_cbor.hpp`) und nur für warnende Fahrzeuge – sonst trüge jede
  Nachricht Wege, die niemand zeichnet.

## Bildschirm aufwecken

Bei einer gelben oder roten Warnung schaltet die App den Bildschirm ein und zeigt das Lagebild im Vollbild, auch
über dem Sperrbildschirm.

- **Freigabe nötig:** Android verlangt dafür ab Version 14 die Sonderfreigabe „Vollbild-Benachrichtigungen“.
  Einstellungen der App → „Freigabe öffnen“. Ohne sie bleibt der Bildschirm aus, die Warnung kommt als Banner.
- **Nur bei ausgeschaltetem oder gesperrtem Bildschirm.** Ist der Bildschirm an und eine andere App im Vordergrund,
  blendet Android nur das Banner ein; Tippen darauf öffnet das Lagebild.
- **Eigener Schalter**, unabhängig vom Banner. Nur Aufwecken: Bei eingeschaltetem, entsperrtem Bildschirm
  erscheint nichts. Nur Banner: Bei ausgeschaltetem Bildschirm steht die Warnung lediglich auf dem Sperrbildschirm.
- **Technisch eine Benachrichtigung:** Auch das Aufwecken läuft über den Kanal „Warnungen“. Wer diesen Kanal in
  den Android-Einstellungen stummschaltet oder sperrt, schaltet beides ab.
- **Testen:** Menü → Debug → „Gelb“ oder „Rot“ tippen und den Bildschirm sofort ausschalten.

## ESP32 am USB

- **Anstecken:** Die Buchse **„USB“** des Boards kommt ans Smartphone, nicht die Buchse „UART“.
  Android bietet an, Pedalfunk zu öffnen. Mit **„Immer“** ist die USB-Freigabe erteilt, sonst
  fragt die App beim Verbinden („USB-Freigabe bestätigen“).
- **Engine:** Die Bibliothek `libitsengine.so` dekodiert und bewertet mit demselben Code wie its-rx
  (`citsbike-core`). Heraus kommen dieselben CBOR-Nachrichten.
- **Position:** Sie kommt vom Smartphone. Die Karten liest die Engine aus den Dateien der App und liest
  sie neu ein, sobald sich etwas ändert.
- **Abziehen:** Die Statusanzeige zeigt „ESP32 getrennt“. Nach 5 s ohne neue Verbindung kommt
  „Verbindung verloren“. Solange der ESP liefert, hält die App die CPU wach.
- **„Funkempfänger nicht bereit“:** Das kommt erst, wenn der ESP 5 s nach dem Anstecken noch
  keinen fertigen Funk meldet. Er braucht nach dem Start einen Moment.

### Debug-Seite: ESP32 am USB

- **Zähler:** ESP (Firmware, Kanal, empfangen, verworfen), USB-Strom (Datensätze, Fehler),
  802.11 (FCS, verworfen nach Grund) und Dekoder (CAM, DENM, SPATEM, MAPEM), jede Sekunde neu.
- **USB-Strom mitschneiden:** Schreibt den Strom vom ESP in eine Datei, dazu die eigene Position
  (Datensatz `0x11`, siehe [esp32.md](esp32.md)). **„Letzten Mitschnitt teilen“** gibt den jüngsten
  abgeschlossenen Mitschnitt heraus. Am Rechner wertet `tools/record/report.sh` ihn aus
  ([mitschnitt.md](mitschnitt.md)) – die Datei allein genügt, es braucht keine zweite Spur daneben.
  **Sie enthält den gefahrenen Weg.**
- **Mitschnitt abspielen:** Spielt eine Mitschnitt-Datei (`.pfusb`) im ursprünglichen Takt statt
  des ESP ab, in Schleife, bis „Abspielen beenden“. Damit lässt sich der ganze Weg am Smartphone
  ohne ESP prüfen.
  - **Die Position kommt dabei aus der Datei**, nicht vom Smartphone: Eine Fahrt wird da nachgefahren, wo sie
    stattfand, mit Ampelanzeige und Ansagen. Solange abgespielt wird, schickt die App keine eigene
    Position an die Engine. Im Fahrbetrieb nimmt die Engine Positionen aus dem Strom nicht an.
  - Trägt ein Mitschnitt keine Positionen, bleibt es bei der Position des Smartphones. esp-sim legt sie auf
    Wunsch dazu (`--position`, `--scenario`), siehe [esp32.md](esp32.md).
  - Einen Mitschnitt ohne Hardware erzeugt esp-sim, siehe [esp32.md](esp32.md).

## Fehlerbilder

| Symptom | Ursache / Abhilfe |
|---|---|
| Keine Ansagen im Hintergrund | Akku-Optimierung / OxygenOS-Hintergrundbeschränkung (siehe oben) |
| Keine Sprachausgabe, nur Ton | Deutsche TTS-Stimme fehlt |
| „Warte auf ESP32 am USB …“ bleibt | Board an der Buchse „UART“ statt „USB“, Kabel nur zum Laden, oder kein ESP gesteckt |
| „ESP32 verbunden“, aber „Funkempfänger nicht bereit“ | Firmware hat nicht auf 802.11p umgeschaltet; Zähler auf der Debug-Seite (ESP: Funk) |

## Fahrtrichtung und Drehrate

Liefert das Smartphone die Position, kommt die Fahrtrichtung standardmäßig nur aus GNSS (Bewegungsrichtung): Im Stand
friert sie ein, und sie kommt nur etwa einmal pro Sekunde.

Mit **„GNSS + Gyroskop“** führt das Gyroskop den Kurs zwischen den GNSS-Werten und im Stand weiter. Jeder brauchbare
GNSS-Kurs (ab etwa 7 km/h) korrigiert ihn ein Stück. Der Kompass wird nicht benutzt – Rahmen, Motor und
Magnethalterungen stören ihn.

- **Einbaulage egal:** Die Drehung wird auf die Schwerkraftrichtung projiziert. Das Smartphone muss aber fest am Rad sitzen;
  in der Jackentasche taugt der Modus nicht.
- **Drehrate:** its-rx bekommt zusätzlich die Drehrate und rechnet die eigene Bahn als Bogen voraus statt als Gerade.
  In Kurven gilt ein Fahrzeug, das nur demselben Bogen folgt, nicht mehr als „dreht ein“.
- **Kurven-Pfeil und Blinker-Klicken:** Misst das Gyroskop mindestens eine halbe Sekunde lang eine Drehung von
  8 °/s oder mehr (ab etwa 7 km/h), blinkt am eigenen Symbol ein Pfeil nach links oder rechts, und die App klickt wie
  ein Blinker-Relais – auch bei ausgeschaltetem Bildschirm. Beides endet, wenn die Drehrate eine halbe Sekunde unter
  4 °/s liegt. Das zeigt die Kurve, die man gerade fährt und mit der its-rx die eigene Bahn rechnet – keine Absicht:
  Vor dem Einlenken gibt es weder Pfeil noch Klicken. Das Klicken lässt sich in den Einstellungen abschalten.
- **Verlässlichkeit:** Ohne GNSS-Korrektur gilt der Kurs höchstens 10 Minuten. Nach einer Sensorpause setzt der nächste
  GNSS-Kurs hart neu auf.
- **Stand:** Die Rechnung ist per Unit-Test geprüft, auf der Straße noch nicht erprobt.

## Simulation (Test)

Unter Menü → Debug („Feste Position“) lassen sich Breite, Länge, Fahrtrichtung und Geschwindigkeit fest hinterlegen. Die App schickt
diese Werte dann einmal pro Sekunde statt der echten Position an die Engine. Die Statusanzeige zeigt „Position: SIMULIERT“.

- **Plus Code statt Koordinaten:** Das Feld „Plus Code“ nimmt Codes an, wie Karten-Apps sie anzeigen
  (`9F397552+CR`), und trägt mit „Als Breite und Länge eintragen“ die Mitte des Kästchens ein (etwa 14 m groß).
  Verkürzte Codes mit Ortsangabe (`7552+CR Wuppertal`) beziehen sich auf die bisher eingetragene Position und
  treffen nur, wenn die im Umkreis von grob 40 km liegt; der Ortsname selbst wird nicht ausgewertet.
- Die Position steht fest, auch wenn eine Geschwindigkeit eingestellt ist.
- Die Fahrtrichtung gilt auch bei 0 km/h.
- **Kennzeichnung:** Im Lagebild steht „Simulation“, solange die feste Position gilt. Schaltet man sie aus,
  gilt nach etwa 3 s wieder die echte Position des Smartphones.
- **Vor der Fahrt ausschalten.**

Kurs im Stand, Drehrate und Simulation brauchen ein its-rx, das die neuen Felder der Positionsmeldung kennt. Die App
erkennt das am Status und lässt die Felder bei einem älteren its-rx weg.
