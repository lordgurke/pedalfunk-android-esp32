# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
GPX-Aufzeichnung einer Fahrt als Zeitreihe für die Simulation.

Gelesen werden nur die Trackpunkte mit Zeitstempel. Tempo und Kurs stehen selten in der Datei und werden
aus aufeinanderfolgenden Punkten errechnet.
"""
import datetime
import math
import xml.etree.ElementTree as ElementTree

from geometry import LocalFrame, angle_difference, bearing, distance

MAX_FILE_BYTES = 20 * 1024 * 1024
MAX_POINTS = 200_000
# Längere Pausen zwischen zwei Punkten sind Standzeiten (viele Geräte zeichnen im Stand nichts auf)
PAUSE_SECONDS = 6.0
# Ohne Angabe: so schnell fährt das Rad nach einer Pause wieder los
RESTART_SPEED_MPS = 3.0
# Darunter gilt das Rad als stehend, der Kurs bleibt dann wie er war
STANDSTILL_MPS = 0.5


class GpxError(ValueError):
    pass


def parse_time(text):
    try:
        moment = datetime.datetime.fromisoformat(text.strip().replace("Z", "+00:00"))
    except ValueError as error:
        raise GpxError(f"Zeitstempel nicht lesbar: {text!r}") from error
    if moment.tzinfo is None:
        moment = moment.replace(tzinfo=datetime.timezone.utc)
    return moment.timestamp()


def load_gpx(path):
    """
    Trackpunkte als [(Sekunden seit dem ersten Punkt, Breite, Länge), ...], zeitlich aufsteigend.
    Die Datei kommt von außen: Größe, Wertebereiche und Reihenfolge werden geprüft.
    """
    with open(path, "rb") as source:
        data = source.read(MAX_FILE_BYTES + 1)
    if len(data) > MAX_FILE_BYTES:
        raise GpxError("GPX-Datei ist zu groß")
    if b"<!ENTITY" in data or b"<!DOCTYPE" in data:
        raise GpxError("GPX-Datei mit DOCTYPE/ENTITY wird nicht gelesen")
    try:
        root = ElementTree.fromstring(data)
    except ElementTree.ParseError as error:
        raise GpxError(f"GPX-Datei ist kein gültiges XML: {error}") from error

    points = []
    for element in root.iter():
        if element.tag.rsplit("}", 1)[-1] != "trkpt":
            continue
        time_text = next((child.text for child in element if child.tag.rsplit("}", 1)[-1] == "time" and child.text), None)
        if time_text is None:
            continue
        try:
            latitude = float(element.get("lat"))
            longitude = float(element.get("lon"))
        except (TypeError, ValueError) as error:
            raise GpxError("Trackpunkt ohne gültige Koordinaten") from error
        if not (-90.0 <= latitude <= 90.0 and -180.0 <= longitude <= 180.0):
            raise GpxError("Koordinaten außerhalb des gültigen Bereichs")
        points.append((parse_time(time_text), latitude, longitude))
        if len(points) > MAX_POINTS:
            raise GpxError("GPX-Datei hat zu viele Trackpunkte")
    if len(points) < 2:
        raise GpxError("GPX-Datei enthält keine Trackpunkte mit Zeitstempel")

    points.sort(key=lambda point: point[0])
    start = points[0][0]
    cleaned = []
    for moment, latitude, longitude in points:
        seconds = moment - start
        # Doppelte Zeitstempel: der erste Punkt gilt
        if cleaned and seconds <= cleaned[-1][0]:
            continue
        cleaned.append((seconds, latitude, longitude))
    if len(cleaned) < 2:
        raise GpxError("GPX-Datei enthält keine zeitlich fortschreitenden Trackpunkte")
    return cleaned


def cut_section(points, start=None, end=None, start_near=None, end_near=None):
    """
    Ausschnitt der Fahrt: Zeiten in Sekunden ab Aufzeichnungsbeginn oder der Trackpunkt, der einer
    Koordinate am nächsten liegt. Die Zeit läuft im Ergebnis wieder ab 0.
    """
    def nearest_time(target, after=0.0):
        frame = LocalFrame(target[0], target[1])
        candidates = [point for point in points if point[0] >= after]
        if not candidates:
            raise GpxError("Kein Trackpunkt nach dem Abschnittsbeginn")
        best = min(candidates, key=lambda point: distance((0.0, 0.0), frame.to_local(point[1], point[2])))
        return best[0]

    first = nearest_time(start_near) if start_near is not None else (start or 0.0)
    last = nearest_time(end_near, first) if end_near is not None else (end if end is not None else points[-1][0])
    section = [(seconds - first, latitude, longitude) for seconds, latitude, longitude in points if first <= seconds <= last]
    if len(section) < 2:
        raise GpxError("Der gewählte Abschnitt enthält weniger als zwei Trackpunkte")
    return section


def to_local_track(points, frame):
    """[(t, (Ost, Nord)), ...] – Pausen werden zu Stillstand am vorigen Punkt mit anschließender Anfahrt"""
    track = []
    for index, (seconds, latitude, longitude) in enumerate(points):
        position = frame.to_local(latitude, longitude)
        if track:
            previous_time, previous_position = track[-1]
            gap = seconds - previous_time
            if gap > PAUSE_SECONDS:
                # Tempo des folgenden Abschnitts, sonst ein übliches Anfahrtempo
                speed = RESTART_SPEED_MPS
                if index + 1 < len(points):
                    next_seconds, next_latitude, next_longitude = points[index + 1]
                    next_gap = next_seconds - seconds
                    if 0.0 < next_gap <= PAUSE_SECONDS:
                        speed = max(distance(position, frame.to_local(next_latitude, next_longitude)) / next_gap, 1.0)
                moving = min(gap, distance(previous_position, position) / speed)
                if gap - moving > 0.5:
                    track.append((seconds - moving, previous_position))
        track.append((seconds, position))
    return track


def position_at(track, seconds, hint=0):
    """(Position, Index) zur Zeit `seconds`; `hint` beschleunigt das fortlaufende Abfragen"""
    index = max(0, min(hint, len(track) - 2))
    while index + 2 < len(track) and track[index + 1][0] <= seconds:
        index += 1
    while index > 0 and track[index][0] > seconds:
        index -= 1
    (time_a, a), (time_b, b) = track[index], track[index + 1]
    fraction = max(0.0, min(1.0, (seconds - time_a) / (time_b - time_a)))
    return (a[0] + (b[0] - a[0]) * fraction, a[1] + (b[1] - a[1]) * fraction), index


def ego_samples(track, interval, speed_seconds=6.0, heading_seconds=2.0):
    """
    Fahrt in festem Zeitraster: [(Position, Tempo m/s, Kurs Grad), ...].

    Tempo und Kurs kommen aus der Strecke über ein Zeitfenster. Für das Tempo ist es länger: Viele Geräte
    zeichnen etwa alle 10 m auf und runden die Zeit, zwischen zwei Punkten schwankt das Tempo dann scheinbar
    um ein Drittel. Der Kurs braucht ein kurzes Fenster, sonst werden Kurven zu weit ausgerundet.
    Im Stand bleibt der letzte Kurs stehen.
    """
    duration = track[-1][0]
    count = int(math.floor(duration / interval)) + 1
    positions = []
    hint = 0
    for index in range(count):
        position, hint = position_at(track, index * interval, hint)
        positions.append(position)
    # Weglänge entlang der Spur, damit das Tempo in Kurven nicht über die Sehne gemessen wird
    travelled = [0.0]
    for a, b in zip(positions, positions[1:]):
        travelled.append(travelled[-1] + distance(a, b))

    speed_reach = max(1, int(round(speed_seconds / 2.0 / interval)))
    heading_reach = max(1, int(round(heading_seconds / 2.0 / interval)))
    samples = []
    heading = None
    for index, position in enumerate(positions):
        first, last = max(index - speed_reach, 0), min(index + speed_reach, count - 1)
        speed = (travelled[last] - travelled[first]) / ((last - first) * interval) if last > first else 0.0
        # Ob das Rad gerade steht, entscheidet das kurze Fenster – sonst rollte es im Stand scheinbar weiter
        near_first, near_last = max(index - heading_reach, 0), min(index + heading_reach, count - 1)
        near_speed = (travelled[near_last] - travelled[near_first]) / ((near_last - near_first) * interval) \
            if near_last > near_first else 0.0
        moving = near_speed >= STANDSTILL_MPS
        if moving and distance(positions[near_first], positions[near_last]) > 0.0:
            heading = bearing(positions[near_first], positions[near_last])
        samples.append([position, max(speed, STANDSTILL_MPS) if moving else 0.0, heading])

    # Vor der ersten Bewegung gilt der erste bekannte Kurs
    first_heading = next((sample[2] for sample in samples if sample[2] is not None), 0.0)
    for sample in samples:
        if sample[2] is None:
            sample[2] = first_heading
    return [tuple(sample) for sample in samples]


def yaw_rates(headings, interval):
    """Drehrate in Grad/s nach ETSI-Vorzeichen (positiv = gegen den Uhrzeigersinn, also Linkskurve)"""
    rates = [0.0]
    for previous, current in zip(headings, headings[1:]):
        rates.append(-angle_difference(current, previous) / interval)
    return rates
