# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Geometrie für den Szenario-Übersetzer: lokales Meter-Koordinatensystem und Linienzüge.

Punkte sind (Ost, Nord) in Metern relativ zu einem Ursprung. Kurse laufen im Uhrzeigersinn ab Nord.
"""
import math

EARTH_RADIUS_M = 6371008.8


class LocalFrame:
    """Äquirektangulare Projektion um einen Ursprung – auf wenige Kilometer genauer als jedes GNSS"""

    def __init__(self, latitude, longitude):
        self.latitude = latitude
        self.longitude = longitude
        self.cos_latitude = math.cos(math.radians(latitude))

    def to_local(self, latitude, longitude):
        east = math.radians(longitude - self.longitude) * EARTH_RADIUS_M * self.cos_latitude
        north = math.radians(latitude - self.latitude) * EARTH_RADIUS_M
        return (east, north)

    def to_geo(self, point):
        latitude = self.latitude + math.degrees(point[1] / EARTH_RADIUS_M)
        longitude = self.longitude + math.degrees(point[0] / (EARTH_RADIUS_M * self.cos_latitude))
        return (latitude, longitude)


def distance(a, b):
    return math.hypot(b[0] - a[0], b[1] - a[1])


def bearing(a, b):
    """Kurs von a nach b in Grad (0 = Nord, 90 = Ost)"""
    return math.degrees(math.atan2(b[0] - a[0], b[1] - a[1])) % 360.0


def angle_difference(a, b):
    """Kleinster Winkel von b nach a in Grad, -180..180"""
    return (a - b + 180.0) % 360.0 - 180.0


def cumulative_lengths(points):
    lengths = [0.0]
    for a, b in zip(points, points[1:]):
        lengths.append(lengths[-1] + distance(a, b))
    return lengths


def point_at(points, lengths, position):
    """Punkt auf dem Linienzug bei der Weglänge `position` (an den Enden begrenzt)"""
    if position <= 0.0:
        return points[0]
    if position >= lengths[-1]:
        return points[-1]
    low, high = 0, len(lengths) - 1
    while high - low > 1:
        middle = (low + high) // 2
        if lengths[middle] <= position:
            low = middle
        else:
            high = middle
    span = lengths[high] - lengths[low]
    fraction = (position - lengths[low]) / span if span > 0.0 else 0.0
    a, b = points[low], points[high]
    return (a[0] + (b[0] - a[0]) * fraction, a[1] + (b[1] - a[1]) * fraction)


def resample(points, spacing):
    """Linienzug mit Punkten in festem Abstand, Anfang und Ende bleiben erhalten"""
    lengths = cumulative_lengths(points)
    total = lengths[-1]
    if total <= 0.0:
        return [points[0]]
    count = max(1, int(math.ceil(total / spacing)))
    return [point_at(points, lengths, total * index / count) for index in range(count + 1)]


def smooth(points, radius):
    """Gleitender Mittelwert über ±radius Punkte: rundet Ecken, die Enden bleiben fest"""
    if radius <= 0 or len(points) < 3:
        return list(points)
    result = []
    last = len(points) - 1
    for index in range(len(points)):
        reach = min(radius, index, last - index)
        window = points[index - reach:index + reach + 1]
        result.append((sum(p[0] for p in window) / len(window), sum(p[1] for p in window) / len(window)))
    return result


def offset_right(points, amounts):
    """Verschiebt jeden Punkt um amounts[i] Meter nach rechts (in Laufrichtung gesehen)"""
    result = []
    last = len(points) - 1
    for index, point in enumerate(points):
        before = points[max(index - 1, 0)]
        after = points[min(index + 1, last)]
        length = distance(before, after)
        if length <= 0.0 or amounts[index] == 0.0:
            result.append(point)
            continue
        # Rechts von (dx, dy) liegt (dy, -dx)
        direction = ((after[0] - before[0]) / length, (after[1] - before[1]) / length)
        result.append((point[0] + direction[1] * amounts[index], point[1] - direction[0] * amounts[index]))
    return result


def project_on_segment(point, a, b):
    """(Abstand, Anteil 0..1, Fußpunkt) von point auf der Strecke a–b"""
    dx, dy = b[0] - a[0], b[1] - a[1]
    length_squared = dx * dx + dy * dy
    fraction = 0.0
    if length_squared > 0.0:
        fraction = max(0.0, min(1.0, ((point[0] - a[0]) * dx + (point[1] - a[1]) * dy) / length_squared))
    foot = (a[0] + dx * fraction, a[1] + dy * fraction)
    return distance(point, foot), fraction, foot


def segment_intersection(a1, a2, b1, b2):
    """Schnittpunkt zweier Strecken als (Anteil auf a, Anteil auf b, Punkt) oder None (parallel, kein Schnitt)"""
    rx, ry = a2[0] - a1[0], a2[1] - a1[1]
    sx, sy = b2[0] - b1[0], b2[1] - b1[1]
    denominator = rx * sy - ry * sx
    if abs(denominator) < 1e-12:
        return None
    t = ((b1[0] - a1[0]) * sy - (b1[1] - a1[1]) * sx) / denominator
    u = ((b1[0] - a1[0]) * ry - (b1[1] - a1[1]) * rx) / denominator
    if not (0.0 <= t <= 1.0 and 0.0 <= u <= 1.0):
        return None
    return t, u, (a1[0] + rx * t, a1[1] + ry * t)
