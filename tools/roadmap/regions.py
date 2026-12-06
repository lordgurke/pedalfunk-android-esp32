# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Regionen der Karten-Verteilung (docs/karten-verteilung.md): Bundesländer, Kantone und Liechtenstein.

Die Karte wird einmal für das ganze Gebiet gekachelt. Jede Kachel gehört zu allen Regionen, deren Fläche sie
berührt – Randkacheln liegen damit vollständig und byte-gleich in beiden Nachbarn.
"""
import math

from shapely import MultiLineString, Polygon, box
from shapely.ops import linemerge, unary_union
from shapely.prepared import prep

from roadmap import ZOOM

# ISO 3166-2 (Liechtenstein: ISO 3166-1), zugleich Dateiname. Namen fest, damit der Index nicht von OSM-Edits abhängt.
REGIONS = {
    "DE-BW": "Baden-Württemberg", "DE-BY": "Bayern", "DE-BE": "Berlin", "DE-BB": "Brandenburg",
    "DE-HB": "Bremen", "DE-HH": "Hamburg", "DE-HE": "Hessen", "DE-MV": "Mecklenburg-Vorpommern",
    "DE-NI": "Niedersachsen", "DE-NW": "Nordrhein-Westfalen", "DE-RP": "Rheinland-Pfalz", "DE-SL": "Saarland",
    "DE-SN": "Sachsen", "DE-ST": "Sachsen-Anhalt", "DE-SH": "Schleswig-Holstein", "DE-TH": "Thüringen",
    "AT-1": "Burgenland", "AT-2": "Kärnten", "AT-3": "Niederösterreich", "AT-4": "Oberösterreich",
    "AT-5": "Salzburg", "AT-6": "Steiermark", "AT-7": "Tirol", "AT-8": "Vorarlberg", "AT-9": "Wien",
    "CH-AG": "Aargau", "CH-AI": "Appenzell Innerrhoden", "CH-AR": "Appenzell Ausserrhoden", "CH-BE": "Bern",
    "CH-BL": "Basel-Landschaft", "CH-BS": "Basel-Stadt", "CH-FR": "Freiburg", "CH-GE": "Genf", "CH-GL": "Glarus",
    "CH-GR": "Graubünden", "CH-JU": "Jura", "CH-LU": "Luzern", "CH-NE": "Neuenburg", "CH-NW": "Nidwalden",
    "CH-OW": "Obwalden", "CH-SG": "St. Gallen", "CH-SH": "Schaffhausen", "CH-SO": "Solothurn", "CH-SZ": "Schwyz",
    "CH-TG": "Thurgau", "CH-TI": "Tessin", "CH-UR": "Uri", "CH-VD": "Waadt", "CH-VS": "Wallis", "CH-ZG": "Zug",
    "CH-ZH": "Zürich",
    "LI": "Liechtenstein",
}

# Staaten, die als Ganzes eine Region sind
WHOLE_COUNTRIES = {"LI"}


def country_of(region):
    """Staat (ISO 3166-1) einer Regions-ID"""
    return region.split("-", 1)[0]


def region_of_boundary(tags):
    """Regions-ID einer Verwaltungsgrenze aus ihren OSM-Tags, None wenn sie keine unserer Regionen ist"""
    if tags.get("boundary") != "administrative":
        return None
    level = tags.get("admin_level")
    if level == "4" and tags.get("ISO3166-2") in REGIONS:
        return tags["ISO3166-2"]
    if level == "2":
        if tags.get("ISO3166-1") in WHOLE_COUNTRIES:
            return tags["ISO3166-1"]
    return None


def tile_bounds(tile_x, tile_y, zoom=ZOOM):
    """(West, Süd, Ost, Nord) einer Kachel in WGS84"""
    count = 1 << zoom

    def latitude(y):
        return math.degrees(math.atan(math.sinh(math.pi * (1 - 2 * y / count))))

    return (tile_x / count * 360.0 - 180.0, latitude(tile_y + 1), (tile_x + 1) / count * 360.0 - 180.0, latitude(tile_y))


def tile_range(bounds, zoom=ZOOM):
    """(x_min, y_min, x_max, y_max) der Kacheln, die ein WGS84-Rechteck (West, Süd, Ost, Nord) überdecken"""
    count = 1 << zoom

    def column(longitude):
        return int((longitude + 180.0) / 360.0 * count)

    def row(latitude):
        sine = math.sin(math.radians(latitude))
        return int((0.5 - math.log((1 + sine) / (1 - sine)) / (4 * math.pi)) * count)

    west, south, east, north = bounds
    return column(west), row(north), column(east), row(south)


def assign_tiles(tiles, areas, zoom=ZOOM):
    """
    Ordnet Kacheln den Regionen zu, deren Fläche sie berühren.

    :param tiles: Kacheln (x, y), aufsteigend sortiert
    :param areas: {Regions-ID: shapely-Fläche in WGS84}
    :return: {Regions-ID: [(x, y), ...]} in der Reihenfolge von tiles
    """
    assigned = {}
    for region, area in areas.items():
        x_min, y_min, x_max, y_max = tile_range(area.bounds, zoom)
        prepared = prep(area)
        assigned[region] = [
            tile for tile in tiles
            if x_min <= tile[0] <= x_max and y_min <= tile[1] <= y_max
            and prepared.intersects(box(*tile_bounds(tile[0], tile[1], zoom)))
        ]
    return assigned


def distance_meters(first, second):
    """Abstand zweier Punkte (Länge, Breite) auf der Kugel"""
    longitude_1, latitude_1, longitude_2, latitude_2 = map(math.radians, (*first, *second))
    haversine = (math.sin((latitude_2 - latitude_1) / 2) ** 2
                 + math.cos(latitude_1) * math.cos(latitude_2) * math.sin((longitude_2 - longitude_1) / 2) ** 2)
    return 2 * 6371008.8 * math.asin(math.sqrt(haversine))


def close_rings(lines):
    """
    Setzt Grenzstücke zu Ringen zusammen und verbindet lose Enden gerade mit dem nächstgelegenen losen Ende.

    Gedacht für Grenzen am Rand des Auszugs: Dort fehlen Wege, die ganz außerhalb liegen.

    :param lines: Linienzüge [(Länge, Breite), ...] in beliebiger Reihenfolge und Richtung
    :return: (Ringe, Lücken) – Lücken als [(Meter, von, bis), ...]
    """
    usable = [line for line in lines if len(line) >= 2]
    if not usable:
        return [], []
    merged = linemerge(MultiLineString(usable))
    pieces = [list(piece.coords) for piece in (merged.geoms if hasattr(merged, "geoms") else [merged])]
    rings = [piece for piece in pieces if piece[0] == piece[-1]]
    open_chains = [piece for piece in pieces if piece[0] != piece[-1]]
    gaps = []
    while open_chains:
        chain = open_chains.pop(0)
        while True:
            end = chain[-1]
            nearest, nearest_distance, reverse = None, distance_meters(end, chain[0]), False
            for position, other in enumerate(open_chains):
                for candidate, reversed_candidate in ((other[0], False), (other[-1], True)):
                    distance = distance_meters(end, candidate)
                    if distance < nearest_distance:
                        nearest, nearest_distance, reverse = position, distance, reversed_candidate
            if nearest is None:
                gaps.append((nearest_distance, end, chain[0]))
                chain.append(chain[0])
                rings.append(chain)
                break
            other = open_chains.pop(nearest)
            if reverse:
                other.reverse()
            gaps.append((nearest_distance, end, other[0]))
            chain.extend(other)
    return rings, gaps


def area_from_lines(outer_lines, inner_lines):
    """
    Fläche einer Grenze, deren Wege nicht alle vorliegen.

    :return: (shapely-Fläche, Lücken wie bei close_rings)
    :raises ValueError: wenn sich keine gültige Fläche ergibt
    """
    outer_rings, gaps = close_rings(outer_lines)
    inner_rings, inner_gaps = close_rings(inner_lines)
    polygons = [Polygon(ring) for ring in outer_rings if len(ring) >= 4]
    holes = [Polygon(ring) for ring in inner_rings if len(ring) >= 4]
    if not polygons or not all(polygon.is_valid for polygon in polygons + holes):
        raise ValueError("Grenze ergibt keine gültige Fläche")
    area = unary_union(polygons)
    if holes:
        area = area.difference(unary_union(holes))
    if area.is_empty or not area.is_valid:
        raise ValueError("Grenze ergibt keine gültige Fläche")
    return area, gaps + inner_gaps
