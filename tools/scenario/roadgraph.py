# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Straßennetz aus der Offline-Karte (Format CBRM, siehe tools/roadmap/roadmap.py) als Graph zum Routen.

Die Karte ist für die Anzeige vereinfacht: An Einmündungen fehlt dem durchgehenden Linienzug oft der gemeinsame
Punkt. Deshalb werden Linienzüge hier dort verbunden, wo sie sich auf derselben Ebene berühren oder kreuzen.
"""
import heapq
import math
import os
import struct
import sys
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "roadmap"))
import roadmap  # noqa: E402

from geometry import distance, project_on_segment, segment_intersection  # noqa: E402

# Linienzüge treffen sich, wenn sie sich so nahe kommen (Rundung auf Karteneinheiten, ca. 0,4 m)
TOUCH_METERS = 1.0
# Das Ende eines Linienzugs darf weiter neben der Straße liegen, in die er mündet: Die Karte ist auf 1,5 m
# vereinfacht, der gemeinsame Punkt fehlt dem durchgehenden Linienzug dann und er verläuft leicht daneben
END_TOUCH_METERS = 2.5
# So weit darf ein Stützpunkt von der nächsten Straße entfernt sein
SNAP_METERS = 40.0
# Rasterweite der Suche nach Nachbarn
CELL_METERS = 40.0
MAX_SEGMENTS = 400_000


class RouteError(ValueError):
    pass


def unproject(x, y, zoom):
    """Globale Karteneinheiten -> (Breite, Länge)"""
    scale = (2 ** zoom) * roadmap.EXTENT
    longitude = x / scale * 360.0 - 180.0
    latitude = math.degrees(math.atan(math.sinh(math.pi * (1.0 - 2.0 * y / scale))))
    return latitude, longitude


def read_lines(path, south, west, north, east):
    """
    Linienzüge aller Kacheln, die das Gebiet berühren: [(Klasse, Kennzeichen, [(Breite, Länge), ...]), ...]
    """
    with open(path, "rb") as source:
        magic, zoom, count = roadmap.HEADER.unpack(source.read(roadmap.HEADER.size))
        if magic != roadmap.MAGIC:
            raise RouteError("Kartendatei hat nicht das Format CBRM2 (ältere Karten kennen keine Einbahnstraßen)")
        if count > 5_000_000:
            raise RouteError("Kartendatei ist beschädigt")
        index = source.read(roadmap.INDEX_ENTRY.size * count)
        if len(index) != roadmap.INDEX_ENTRY.size * count:
            raise RouteError("Kartendatei ist abgeschnitten")

        first_x, first_y = roadmap.project(west, north, zoom)
        last_x, last_y = roadmap.project(east, south, zoom)
        tile_range = (int(first_x // roadmap.EXTENT), int(last_x // roadmap.EXTENT),
                      int(first_y // roadmap.EXTENT), int(last_y // roadmap.EXTENT))
        if (tile_range[1] - tile_range[0] + 1) * (tile_range[3] - tile_range[2] + 1) > 64:
            raise RouteError("Das Gebiet des Szenarios ist zu groß für die Wegsuche")

        lines = []
        for position in range(count):
            tile_x, tile_y, offset, length = roadmap.INDEX_ENTRY.unpack_from(index, position * roadmap.INDEX_ENTRY.size)
            if not (tile_range[0] <= tile_x <= tile_range[1] and tile_range[2] <= tile_y <= tile_range[3]):
                continue
            source.seek(offset)
            try:
                decoded = roadmap.decode_tile(zlib.decompress(source.read(length)))
            except (zlib.error, struct.error) as error:
                raise RouteError(f"Kachel {tile_x}/{tile_y} der Karte ist beschädigt") from error
            for kind, flags, _speed, points in decoded:
                lines.append((kind, flags, [
                    unproject(tile_x * roadmap.EXTENT + x, tile_y * roadmap.EXTENT + y, zoom) for x, y in points]))
    return lines


class RoadGraph:
    """
    Straßennetz im lokalen Meter-Koordinatensystem.

    @param lines        [(Klasse, Kennzeichen, [(Ost, Nord), ...]), ...]
    @param maximum_kind höchste Straßenklasse, die befahren wird (2 = nur Straßen, 3 = auch Rad-/Feldwege)
    @param stops        Punkte, an denen das Netz betreten oder verlassen wird; sie werden zu Knoten
    """

    def __init__(self, lines, maximum_kind=2, stops=()):
        self.segments = []
        for kind, flags, points in lines:
            if kind > maximum_kind:
                continue
            layer = roadmap.layer_of(flags)
            forward = not flags & roadmap.FLAG_ONEWAY_REVERSE
            backward = not flags & roadmap.FLAG_ONEWAY_FORWARD
            roundabout = bool(flags & roadmap.FLAG_ROUNDABOUT)
            last = len(points) - 2
            for index, (a, b) in enumerate(zip(points, points[1:])):
                if distance(a, b) > 0.0:
                    # Die letzten beiden Angaben: Ist a bzw. b ein Ende des Linienzugs?
                    self.segments.append((a, b, layer, forward, backward, index == 0, index == last, roundabout))
        if len(self.segments) > MAX_SEGMENTS:
            raise RouteError("Zu viele Straßen im Gebiet des Szenarios")

        self.nodes = []
        self._node_cells = {}
        self.edges = {}
        self.stop_nodes = []
        self._build(list(stops))

    def _cell(self, point, size):
        return (int(math.floor(point[0] / size)), int(math.floor(point[1] / size)))

    def _node(self, point):
        """Knoten an dieser Stelle; Punkte, die auf Rundung zusammenfallen, teilen sich einen Knoten"""
        cell = self._cell(point, TOUCH_METERS)
        for dx in (-1, 0, 1):
            for dy in (-1, 0, 1):
                for candidate in self._node_cells.get((cell[0] + dx, cell[1] + dy), ()):
                    if distance(self.nodes[candidate], point) <= TOUCH_METERS:
                        return candidate
        self.nodes.append(point)
        self._node_cells.setdefault(cell, []).append(len(self.nodes) - 1)
        return len(self.nodes) - 1

    def _build(self, stops):
        # Raster über die Abschnitte, um Berührungen zu finden
        grid = {}
        for number, (a, b, *_rest) in enumerate(self.segments):
            # Mit Rand: Was sich über eine Rastergrenze hinweg nur fast berührt, muss sich trotzdem finden
            low = self._cell((min(a[0], b[0]) - END_TOUCH_METERS, min(a[1], b[1]) - END_TOUCH_METERS), CELL_METERS)
            high = self._cell((max(a[0], b[0]) + END_TOUCH_METERS, max(a[1], b[1]) + END_TOUCH_METERS), CELL_METERS)
            for x in range(low[0], high[0] + 1):
                for y in range(low[1], high[1] + 1):
                    grid.setdefault((x, y), []).append(number)

        # Je Abschnitt die Stellen (Anteil 0..1), an denen er geteilt wird
        splits = [[0.0, 1.0] for _ in self.segments]
        # Einmündungen: (Ende eines Linienzugs, Fußpunkt auf der Straße daneben)
        links = []
        seen = set()
        for members in grid.values():
            for first_position, first in enumerate(members):
                for second in members[first_position + 1:]:
                    if (first, second) in seen:
                        continue
                    seen.add((first, second))
                    a1, a2, layer_a = self.segments[first][:3]
                    b1, b2, layer_b = self.segments[second][:3]
                    if layer_a != layer_b:
                        # Brücke über Straße: kein Übergang
                        continue
                    crossing = segment_intersection(a1, a2, b1, b2)
                    if crossing:
                        splits[first].append(crossing[0])
                        splits[second].append(crossing[1])
                        continue
                    # Ende des einen Abschnitts liegt auf dem anderen (Einmündung ohne gemeinsamen Punkt)
                    for target, source in ((first, second), (second, first)):
                        target_a, target_b = self.segments[target][:2]
                        source_a, source_b, _layer, _forward, _backward, a_is_end, b_is_end, _ring = self.segments[source]
                        for endpoint, is_line_end in ((source_a, a_is_end), (source_b, b_is_end)):
                            gap, fraction, foot = project_on_segment(endpoint, target_a, target_b)
                            if gap <= TOUCH_METERS:
                                splits[target].append(fraction)
                            elif is_line_end and gap <= END_TOUCH_METERS:
                                splits[target].append(fraction)
                                links.append((endpoint, foot))

        # Stützpunkte auf den nächsten Abschnitt setzen
        stop_positions = []
        for stop in stops:
            best = None
            cell = self._cell(stop, CELL_METERS)
            reach = int(math.ceil(SNAP_METERS / CELL_METERS))
            candidates = set()
            for x in range(cell[0] - reach, cell[0] + reach + 1):
                for y in range(cell[1] - reach, cell[1] + reach + 1):
                    candidates.update(grid.get((x, y), ()))
            for number in candidates:
                gap, fraction, foot = project_on_segment(stop, self.segments[number][0], self.segments[number][1])
                if gap <= SNAP_METERS and (best is None or gap < best[0]):
                    best = (gap, number, fraction, foot)
            if best is None:
                raise RouteError(f"Kein befahrbarer Weg im Umkreis von {SNAP_METERS:.0f} m um einen Stützpunkt")
            splits[best[1]].append(best[2])
            stop_positions.append(best[3])

        for (a, b, _layer, forward, backward, _a_is_end, _b_is_end, roundabout), fractions in zip(self.segments, splits):
            ordered = sorted(set(max(0.0, min(1.0, fraction)) for fraction in fractions))
            previous = self._node(a)
            for fraction in ordered[1:]:
                point = (a[0] + (b[0] - a[0]) * fraction, a[1] + (b[1] - a[1]) * fraction)
                current = self._node(point)
                if current != previous:
                    length = distance(self.nodes[previous], self.nodes[current])
                    oneway = not (forward and backward)
                    if forward:
                        self.edges.setdefault(previous, []).append((current, length, oneway, roundabout))
                    if backward:
                        self.edges.setdefault(current, []).append((previous, length, oneway, roundabout))
                previous = current
        for endpoint, foot in links:
            first, second = self._node(endpoint), self._node(foot)
            if first != second:
                length = distance(self.nodes[first], self.nodes[second])
                self.edges.setdefault(first, []).append((second, length, False, False))
                self.edges.setdefault(second, []).append((first, length, False, False))
        self.stop_nodes = [self._node(position) for position in stop_positions]

    def shortest_path(self, start, goal):
        """Knotenfolge des kürzesten erlaubten Wegs, None wenn es keinen gibt"""
        best = {start: 0.0}
        previous = {}
        queue = [(0.0, start)]
        while queue:
            travelled, node = heapq.heappop(queue)
            if node == goal:
                path = [node]
                while path[-1] in previous:
                    path.append(previous[path[-1]])
                return path[::-1]
            if travelled > best.get(node, math.inf):
                continue
            for neighbour, length, _oneway, _roundabout in self.edges.get(node, ()):
                candidate = travelled + length
                if candidate < best.get(neighbour, math.inf):
                    best[neighbour] = candidate
                    previous[neighbour] = node
                    heapq.heappush(queue, (candidate, neighbour))
        return None

    def route(self):
        """
        Weg über alle Stützpunkte in ihrer Reihenfolge.

        @return (Punkte, einbahn) – einbahn[i] sagt, ob der Abschnitt ab Punkt i eine Einbahnstraße ist
        """
        points, oneway, _roundabout = self.route_details()
        return points, oneway

    def route_details(self):
        """
        Wie route(), zusätzlich mit kreisverkehr[i]: Der Abschnitt ab Punkt i gehört zu einem Kreisverkehr
        """
        if len(self.stop_nodes) < 2:
            raise RouteError("Eine Route braucht mindestens zwei Stützpunkte")
        nodes = [self.stop_nodes[0]]
        for start, goal in zip(self.stop_nodes, self.stop_nodes[1:]):
            if start == goal:
                continue
            path = self.shortest_path(start, goal)
            if path is None:
                raise RouteError("Zwischen zwei Stützpunkten gibt es laut Karte keinen befahrbaren Weg "
                                 "(Einbahnstraße in Gegenrichtung? Stützpunkt auf der falschen Fahrbahn?)")
            nodes.extend(path[1:])
        if len(nodes) < 2:
            raise RouteError("Alle Stützpunkte liegen an derselben Stelle der Karte")
        oneway = []
        roundabout = []
        for a, b in zip(nodes, nodes[1:]):
            edge = next(edge for edge in self.edges[a] if edge[0] == b)
            oneway.append(edge[2])
            roundabout.append(edge[3])
        oneway.append(oneway[-1])
        roundabout.append(roundabout[-1])
        return [self.nodes[node] for node in nodes], oneway, roundabout
