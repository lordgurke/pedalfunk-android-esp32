# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Auswertung aufgezeichneter Fahrten (App: "Aufzeichnung", Format siehe RideLog.kt).

Die Aufzeichnung enthält Rohdaten. Was its-rx daraus mit der Karte schließt (Radweg, Ebene), rechnet
its-map-query aus denselben Regeln wie im Fahrbetrieb nach – so lässt sich jede Fahrt nach einer Korrektur
erneut prüfen. Die Markier-Tasten liefern dazu, wo man wirklich gefahren ist.
"""
import gzip
import math

HEADER = "# citsbike-ride 1"
MARK_CYCLE_TRACK = "cycle-track"
# Radstreifen: Teil der Fahrbahn – die Karte muss dort "kein Radweg" sagen
MARK_CYCLE_LANE = "cycle-lane"
MARK_CARRIAGEWAY = "carriageway"
MARK_BRIDGE = "bridge"
MARK_UNDERPASS = "underpass"
MARK_NOTE = "note"
# Diese Marken gelten, bis eine andere von ihnen kommt; die übrigen bezeichnen einen Augenblick
SURFACE_MARKS = (MARK_CYCLE_TRACK, MARK_CYCLE_LANE, MARK_CARRIAGEWAY)
TURNS = ("none", "left", "right")
# Gegen kaputte oder böswillige Dateien
MAXIMUM_LINES = 20_000_000
MAXIMUM_LINE_LENGTH = 300
EGO_INTERVAL = 0.2
# Brücke/Unterführung: So lange vor und nach der Marke muss die Karte die Ebene zeigen
LAYER_WINDOW_SECONDS = 6.0
# Die nächste Marke Radweg/Radstreifen/Fahrbahn gilt als Ende des Bauwerks, wenn sie höchstens so viel später kommt
LAYER_SPAN_MAXIMUM_SECONDS = 120.0


class RideError(Exception):
    pass


class Fix:
    """Ein Standort mit dem, was die App daraus abgeleitet hat"""

    def __init__(self, time, latitude, longitude, speed, bearing, accuracy):
        self.time = time
        self.latitude = latitude
        self.longitude = longitude
        self.speed = speed
        self.bearing = bearing
        self.accuracy = accuracy
        self.fused_heading = None
        self.heading_trusted = False
        self.app_yaw_rate = None
        self.app_turn = "none"

    @property
    def heading(self):
        """Kurs wie im Fahrbetrieb: der fusionierte, sobald er verlässlich ist, sonst der GNSS-Kurs"""
        if self.heading_trusted and self.fused_heading is not None:
            return self.fused_heading
        return self.bearing


class Ride:
    def __init__(self):
        self.start_unix_ms = None
        self.device = ""
        self.app_version = ""
        self.fixes = []
        # (Zeit, Marke)
        self.markers = []
        # (Zeit, Kurve) bei jedem Wechsel
        self.turns = []
        # (Zeit, Drehrate um die Hochachse in °/s, positiv = links), aus Gyroskop und Schwerkraft
        self.yaw_rates = []
        self.counts = {"R": 0, "A": 0, "V": 0}
        self.truncated = False

    @property
    def duration(self):
        return self.fixes[-1].time - self.fixes[0].time if len(self.fixes) > 1 else 0.0


def _number(text, minimum, maximum):
    """Zahl im erlaubten Bereich, None bei leerem Feld"""
    if text == "":
        return None
    value = float(text)
    if not math.isfinite(value) or not minimum <= value <= maximum:
        raise ValueError(text)
    return value


def _lines(path):
    opener = gzip.open if str(path).endswith(".gz") else open
    with opener(path, "rt", encoding="utf-8", errors="replace") as stream:
        try:
            for number, line in enumerate(stream):
                if number >= MAXIMUM_LINES:
                    raise RideError("Aufzeichnung hat zu viele Zeilen")
                yield line.rstrip("\r\n")
        except (EOFError, gzip.BadGzipFile, OSError):
            # App wurde beendet, bevor die Datei abgeschlossen war: Was bis dahin lesbar ist, zählt
            yield None


def read_ride(path):
    """
    Liest eine Aufzeichnung. Unlesbare Zeilen werden übersprungen (und gezählt), Zeiten beginnen bei 0.
    """
    ride = Ride()
    origin = None
    gravity = None
    skipped = 0
    first = True
    for line in _lines(path):
        if line is None:
            ride.truncated = True
            break
        if first:
            first = False
            if line != HEADER:
                raise RideError("Keine Fahrt-Aufzeichnung (Kopfzeile fehlt)")
            continue
        if not line or len(line) > MAXIMUM_LINE_LENGTH:
            skipped += bool(line)
            continue
        fields = line.split(",")
        kind = fields[0]
        try:
            nanos = int(fields[1 if kind != "H" else 2])
            if kind == "H":
                ride.start_unix_ms = int(fields[1])
                ride.device, ride.app_version = fields[3], fields[4]
                origin = nanos
                continue
            if origin is None:
                origin = nanos
            time = (nanos - origin) / 1e9
            if kind == "G":
                ride.fixes.append(Fix(time, _number(fields[2], -85.0, 85.0), _number(fields[3], -180.0, 180.0),
                                      _number(fields[4], 0.0, 100.0), _number(fields[5], 0.0, 360.0),
                                      _number(fields[6], 0.0, 100000.0)))
                if ride.fixes[-1].latitude is None or ride.fixes[-1].longitude is None:
                    ride.fixes.pop()
                    raise ValueError("Position fehlt")
            elif kind == "F" and ride.fixes:
                fix = ride.fixes[-1]
                fix.fused_heading = _number(fields[2], 0.0, 360.0)
                fix.heading_trusted = fields[3] == "1"
                fix.app_yaw_rate = _number(fields[4], -2000.0, 2000.0)
                fix.app_turn = fields[5] if fields[5] in TURNS else "none"
            elif kind == "V":
                gravity = [_number(value, -100.0, 100.0) for value in fields[2:5]]
                ride.counts["V"] += 1
            elif kind == "R":
                gyro = [_number(value, -100.0, 100.0) for value in fields[2:5]]
                ride.counts["R"] += 1
                if gravity and None not in gravity and None not in gyro:
                    length = math.sqrt(sum(value * value for value in gravity))
                    if length > 1.0:
                        around_up = sum(a * b for a, b in zip(gyro, gravity)) / length
                        ride.yaw_rates.append((time, math.degrees(around_up)))
            elif kind == "A":
                ride.counts["A"] += 1
            elif kind == "T":
                ride.turns.append((time, fields[2] if fields[2] in TURNS else "none"))
            elif kind == "M":
                ride.markers.append((time, fields[2][:40]))
            else:
                skipped += 1
        except (ValueError, IndexError):
            skipped += 1
    ride.skipped = skipped
    return ride


def positions(ride):
    """Zeilen für its-map-query: je Standort "Breite,Länge,Kurs" – ohne Kurs eine Zeile, die es als unbrauchbar meldet"""
    lines = []
    for fix in ride.fixes:
        heading = fix.heading
        lines.append("%.7f,%.7f,%s" % (fix.latitude, fix.longitude, "" if heading is None else "%.1f" % (heading % 360.0)))
    return lines


def read_map_answers(path, expected):
    """Antworten von its-map-query, je Standort ein dict (None, wenn die Karte nichts sagen konnte)"""
    with open(path, encoding="utf-8") as stream:
        rows = [line.rstrip("\r\n") for line in stream]
    if not rows or not rows[0].startswith("matched,"):
        raise RideError("Kartenantworten haben keine Kopfzeile")
    names = rows[0].split(",")
    rows = rows[1:]
    if len(rows) != expected:
        raise RideError(f"Kartenantworten passen nicht zur Aufzeichnung ({len(rows)} statt {expected} Zeilen)")
    answers = []
    for row in rows:
        fields = row.split(",")
        if len(fields) != len(names) or fields[0] == "":
            answers.append(None)
            continue
        entry = dict(zip(names, fields))
        answers.append({
            "matched": entry["matched"] == "1", "kind": int(entry["kind"]), "layer": int(entry["layer"]),
            "layerAmbiguous": entry["layerAmbiguous"] == "1", "roundabout": entry["roundabout"] == "1",
            "distance": float(entry["distance"]), "cycleTrack": entry["cycleTrack"] == "1",
            "separateCycleway": entry["separateCycleway"] == "1",
            # Fehlen in Antworten eines älteren its-map-query
            "layerAbove": entry.get("layerAbove") == "1", "layerBelow": entry.get("layerBelow") == "1",
        })
    return answers


def surface_truth(ride):
    """Je Standort die zuletzt gedrückte Marke Radweg/Radstreifen/Fahrbahn, None davor"""
    marks = [(time, mark) for time, mark in ride.markers if mark in SURFACE_MARKS]
    truth = []
    index = 0
    current = None
    for fix in ride.fixes:
        while index < len(marks) and marks[index][0] <= fix.time:
            current = marks[index][1]
            index += 1
        truth.append(current)
    return truth


def _distance(a, b):
    """Meter zwischen zwei Standorten (für kurze Strecken)"""
    north = (b.latitude - a.latitude) * 111195.0
    east = (b.longitude - a.longitude) * 111195.0 * math.cos(math.radians(a.latitude))
    return math.hypot(east, north)


def _clock(seconds):
    return "%d:%02d" % (int(seconds) // 60, int(seconds) % 60)


def _shows_level(mark, answer):
    """
    Zeigt die Karte an diesem Standort die markierte Ebene? Der eigene Weg kann ebenerdig bleiben:
    Dann liegt der Ebenenunterschied am Weg, der darunter bzw. darüber quert.

    @return (über den eigenen Weg, über einen querenden Weg)
    """
    if mark == MARK_BRIDGE:
        return answer["matched"] and answer["layer"] > 0, answer["layerBelow"]
    return answer["matched"] and answer["layer"] < 0, answer["layerAbove"]


def _layer_span(fixes, answers, mark, start, end):
    """
    Abschnitt von der Marke bis zur End-Marke: an wie vielen Standorten die Karte die Ebene zeigt und wie weit
    Beginn und Ende der Ebene laut Karte neben den beiden Marken liegen (Sekunden, negativ = Karte früher).
    """
    inside = [any(_shows_level(mark, answers[i])) for i, fix in enumerate(fixes) if start <= fix.time <= end and answers[i]]
    showing = [fix.time for i, fix in enumerate(fixes)
               if start - LAYER_WINDOW_SECONDS <= fix.time <= end + LAYER_WINDOW_SECONDS and answers[i]
               and any(_shows_level(mark, answers[i]))]
    return {
        "end": end, "fixes": len(inside), "showing": sum(inside),
        "startOffset": showing[0] - start if showing else None, "endOffset": showing[-1] - end if showing else None,
    }


def evaluate(ride, answers):
    """
    Vergleicht die Karte mit den Marken.

    @return dict mit Kennzahlen, den Abschnitten zwischen Radweg-/Fahrbahn-Marken und den Brücken-/Unterführungs-Marken
    """
    fixes = ride.fixes
    truth = surface_truth(ride)
    result = {
        "duration": ride.duration,
        "fixes": len(fixes),
        "distance": sum(_distance(a, b) for a, b in zip(fixes, fixes[1:])),
        "withoutHeading": sum(1 for fix in fixes if fix.heading is None),
        "unmatched": sum(1 for answer in answers if answer is not None and not answer["matched"]),
        "cycleTrack": sum(1 for answer in answers if answer and answer["cycleTrack"]),
        "turning": sum(1 for fix in fixes if fix.app_turn != "none"),
        "sections": [],
        "points": [],
    }

    # Abschnitte gleicher Marke
    start = 0
    for index in range(1, len(fixes) + 1):
        if index < len(fixes) and truth[index] == truth[start]:
            continue
        if truth[start] is not None:
            expected = truth[start] == MARK_CYCLE_TRACK
            judged = [(fixes[i], answers[i]) for i in range(start, index) if answers[i] is not None]
            agreeing = sum(1 for _fix, answer in judged if answer["cycleTrack"] == expected)
            # Zusammenhängende Strecken, auf denen die Karte widerspricht
            stretches = []
            for fix, answer in judged:
                if answer["cycleTrack"] == expected:
                    continue
                if stretches and fix.time - stretches[-1][1].time <= 2.5:
                    stretches[-1][1] = fix
                else:
                    stretches.append([fix, fix])
            result["sections"].append({
                "mark": truth[start], "from": fixes[start].time, "to": fixes[index - 1].time,
                "judged": len(judged), "agreeing": agreeing,
                "disagreements": [(a.time, b.time, a.latitude, a.longitude) for a, b in stretches],
            })
        start = index

    for time, mark in ride.markers:
        if mark in SURFACE_MARKS:
            continue
        near = [answers[i] for i, fix in enumerate(fixes) if abs(fix.time - time) <= LAYER_WINDOW_SECONDS and answers[i]]
        layers = sorted({answer["layer"] for answer in near if answer["matched"]})
        point = {"mark": mark, "time": time, "layers": layers, "ambiguous": any(answer["layerAmbiguous"] for answer in near)}
        if mark in (MARK_BRIDGE, MARK_UNDERPASS):
            shown = [_shows_level(mark, answer) for answer in near]
            point["confirmed"] = any(own for own, _crossing in shown)
            point["crossing"] = any(crossing for _own, crossing in shown)
            end = next((later for later, other in ride.markers if later > time and other in SURFACE_MARKS), None)
            if end is not None and end - time <= LAYER_SPAN_MAXIMUM_SECONDS:
                point["span"] = _layer_span(fixes, answers, mark, time, end)
        closest = min(fixes, key=lambda fix: abs(fix.time - time), default=None)
        if closest:
            point["latitude"], point["longitude"] = closest.latitude, closest.longitude
        result["points"].append(point)
    return result


def _offset(seconds, reference):
    """ "3 s vor der Marke" / "gleichzeitig mit der Marke" """
    rounded = round(seconds)
    if rounded == 0:
        return "gleichzeitig mit der %s" % reference
    return "%d s %s der %s" % (abs(rounded), "vor" if rounded < 0 else "nach", reference)


def report_text(ride, result):
    """Bericht als Text"""
    names = {MARK_CYCLE_TRACK: "Radweg", MARK_CYCLE_LANE: "Radstreifen", MARK_CARRIAGEWAY: "Fahrbahn",
             MARK_BRIDGE: "Brücke", MARK_UNDERPASS: "Unterführung", MARK_NOTE: "Marke"}
    lines = []
    fixes = max(result["fixes"], 1)
    lines.append("Fahrt: %s, %.1f km, %d Standorte%s" % (
        _clock(result["duration"]), result["distance"] / 1000.0, result["fixes"],
        " – Datei endet abrupt (App beendet?)" if ride.truncated else ""))
    lines.append("Sensoren: %d Gyroskop-, %d Beschleunigungs-, %d Schwerkraft-Messwerte%s" % (
        ride.counts["R"], ride.counts["A"], ride.counts["V"],
        ", %d unlesbare Zeilen übersprungen" % ride.skipped if ride.skipped else ""))
    lines.append("Karte: %d %% der Standorte auf einem Radweg, %d ohne Kurs, %d keinem Weg zugeordnet" % (
        round(100.0 * result["cycleTrack"] / fixes), result["withoutHeading"], result["unmatched"]))
    lines.append("App: an %d %% der Standorte eine Kurve erkannt, %d Wechsel" % (
        round(100.0 * result["turning"] / fixes), len(ride.turns)))

    if not result["sections"] and not result["points"]:
        lines.append("Keine Marken in der Aufzeichnung – ohne sie gibt es nichts zu vergleichen.")
    for section in result["sections"]:
        judged = max(section["judged"], 1)
        lines.append("")
        lines.append("%s bis %s  markiert: %s – Karte stimmt an %d von %d Standorten zu (%d %%)" % (
            _clock(section["from"]), _clock(section["to"]), names[section["mark"]],
            section["agreeing"], section["judged"], round(100.0 * section["agreeing"] / judged)))
        for start, end, latitude, longitude in section["disagreements"]:
            lines.append("    Widerspruch %s bis %s bei %.6f, %.6f" % (_clock(start), _clock(end), latitude, longitude))
    for point in result["points"]:
        lines.append("")
        where = " bei %.6f, %.6f" % (point["latitude"], point["longitude"]) if "latitude" in point else ""
        if "confirmed" in point:
            if point["confirmed"]:
                verdict = "Karte bestätigt"
            elif point["crossing"]:
                verdict = "Karte bestätigt über einen querenden Weg %s" % ("darunter" if point["mark"] == MARK_BRIDGE else "darüber")
            else:
                verdict = "Karte kennt dort keine solche Ebene"
            lines.append("%s  markiert: %s%s – %s (Ebenen des eigenen Wegs laut Karte: %s%s)" % (
                _clock(point["time"]), names.get(point["mark"], point["mark"]), where, verdict,
                ", ".join(str(layer) for layer in point["layers"]) or "keine",
                ", nicht eindeutig" if point["ambiguous"] else ""))
            span = point.get("span")
            if span:
                line = "    bis %s (%d s): Karte zeigt die Ebene an %d von %d Standorten" % (
                    _clock(span["end"]), round(span["end"] - point["time"]), span["showing"], span["fixes"])
                if span["startOffset"] is not None:
                    line += ", Beginn %s, Ende %s" % (_offset(span["startOffset"], "Marke"), _offset(span["endOffset"], "End-Marke"))
                lines.append(line)
        else:
            lines.append("%s  %s%s" % (_clock(point["time"]), names.get(point["mark"], point["mark"]), where))
    return "\n".join(lines)


def table(ride, answers):
    """Je Standort eine CSV-Zeile mit allem, was bekannt ist (für eigene Auswertungen)"""
    truth = surface_truth(ride)
    rows = ["time,latitude,longitude,speed,gnssBearing,accuracy,fusedHeading,headingTrusted,appYawRate,appTurn,"
            "matched,kind,layer,layerAmbiguous,roundabout,roadDistance,cycleTrack,separateCycleway,layerAbove,layerBelow,marked"]

    def text(value, digits=1):
        return "" if value is None else ("%.*f" % (digits, value))

    for fix, answer, mark in zip(ride.fixes, answers, truth):
        from_map = [""] * 10 if answer is None else [
            int(answer["matched"]), answer["kind"], answer["layer"], int(answer["layerAmbiguous"]), int(answer["roundabout"]),
            answer["distance"], int(answer["cycleTrack"]), int(answer["separateCycleway"]),
            int(answer["layerAbove"]), int(answer["layerBelow"])]
        rows.append(",".join(str(value) for value in [
            "%.2f" % fix.time, "%.7f" % fix.latitude, "%.7f" % fix.longitude, text(fix.speed, 2), text(fix.bearing),
            text(fix.accuracy), text(fix.fused_heading), int(fix.heading_trusted), text(fix.app_yaw_rate), fix.app_turn,
            *from_map, mark or ""]))
    return rows


def _angle_between(a, b, fraction):
    difference = ((b - a + 540.0) % 360.0) - 180.0
    return (a + difference * fraction) % 360.0


def timeline(ride, name):
    """
    Zeitleiste für den Simulator (its-sim --play): die Fahrt des Rads ohne Fahrzeuge, mit der gemessenen Drehrate.

    Standorte ohne Kurs oder Tempo am Anfang werden übersprungen.
    """
    fixes = [fix for fix in ride.fixes if fix.heading is not None and fix.speed is not None]
    if len(fixes) < 2:
        raise RideError("Zu wenige Standorte mit Kurs und Tempo für eine Zeitleiste")
    start, end = fixes[0].time, fixes[-1].time
    samples = []
    fix_index = 0
    rate_index = 0
    steps = int((end - start) / EGO_INTERVAL)
    for step in range(steps + 1):
        time = start + step * EGO_INTERVAL
        while fix_index + 2 < len(fixes) and fixes[fix_index + 1].time <= time:
            fix_index += 1
        a, b = fixes[fix_index], fixes[fix_index + 1]
        fraction = min(max((time - a.time) / (b.time - a.time), 0.0), 1.0) if b.time > a.time else 0.0
        # Gemessene Drehrate, über den Zeitschritt gemittelt
        window = []
        while rate_index < len(ride.yaw_rates) and ride.yaw_rates[rate_index][0] < time + EGO_INTERVAL:
            if ride.yaw_rates[rate_index][0] >= time:
                window.append(ride.yaw_rates[rate_index][1])
            rate_index += 1
        yaw_rate = sum(window) / len(window) if window else (a.app_yaw_rate or 0.0)
        samples.append([
            round(a.latitude + (b.latitude - a.latitude) * fraction, 7),
            round(a.longitude + (b.longitude - a.longitude) * fraction, 7),
            round(a.speed + (b.speed - a.speed) * fraction, 2),
            round(_angle_between(a.heading, b.heading, fraction), 1),
            round(max(min(yaw_rate, 327.0), -327.0), 1),
        ])
    return {
        "version": 1, "name": name, "duration": round(steps * EGO_INTERVAL, 1), "vehicles": [], "trafficLights": [],
        "ego": {"interval": EGO_INTERVAL, "samples": samples},
    }
