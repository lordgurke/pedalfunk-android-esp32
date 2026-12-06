# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Straßenkarte für die Offline-Anzeige: Kachelung, Vereinfachung und Dateiformat.

Die Karte enthält nur Straßen und Wege als Linienzüge in vier Klassen, je Linienzug mit Tempolimit und
Einbahn-Kennzeichen. Sie liegt in Web-Mercator-Kacheln einer festen Zoomstufe; innerhalb einer Kachel sind
Koordinaten ganzzahlig (0..EXTENT). Linienzüge laufen in der Richtung des OSM-Wegs.

Dateiformat "CBRM2" (Little Endian), Gegenstücke: Android-App (RoadMapFile.kt) und src/public/app.js

    Kopf (16 Byte):   Magic "CBRM2\\0\\0\\0", u8 Zoom, u8 Karten-Kennzeichen, 2 Byte reserviert,
                      u32 Anzahl Kacheln
    Index:            je Kachel u32 x, u32 y, u64 Offset, u32 Länge – aufsteigend nach (x, y)
    Kacheldaten:      je Kachel zlib-komprimiert:
                        u16 Anzahl Linienzüge, dann je Linienzug
                        u8 Klasse, u8 Kennzeichen, u8 Tempolimit, u16 Punktzahl n, u16 x0, u16 y0,
                        danach (n-1) mal i16 dx, i16 dy
                      danach, nur wenn das Karten-Kennzeichen Bit 0 trägt:
                        u16 Anzahl Ampeln, je Ampel u16 x, u16 y, i8 Ebene

    Karten-Kennzeichen: Bit 0 – die Kacheln führen Ampeln (ältere Karten haben das Byte auf 0, dort ist
                      unbekannt, ob es an einer Stelle Ampeln gibt). Der Block steht hinter den
                      Linienzügen, damit ältere Leser ihn überlesen.

    Klasse:           Bit 0–3 Straßenklasse, darüber Radweg-Kennzeichen (ältere Karten: 0):
                      Bit 4 baulich getrennter Radweg rechts der Straße (in Linienrichtung), Bit 5 links,
                      Bit 6 der Linienzug ist selbst ein Radweg (nicht bloß ein Feld- oder Waldweg)

    Kennzeichen:      Bit 0 Einbahnstraße in Linienrichtung, Bit 1 Einbahnstraße gegen die Linienrichtung,
                      Bit 2 für Radfahrer in Gegenrichtung frei, Bit 3 Kreisverkehr,
                      Bit 4–7 Ebene als Zweierkomplement (-8..7; 0 = ebenerdig, Brücken darüber, Tunnel darunter)
    Tempolimit:       km/h; 0 = unbekannt, 255 = keine Begrenzung

"CBRM1" (ältere Karten) hat dieselbe Struktur ohne die Bytes Kennzeichen und Tempolimit.
"""
import math
import struct
import zlib

MAGIC = b"CBRM2\x00\x00\x00"
ZOOM = 14
EXTENT = 4096
HEADER = struct.Struct("<8sBB2xI")
# Karten-Kennzeichen im Kopf
MAP_HAS_SIGNALS = 1 << 0
INDEX_ENTRY = struct.Struct("<IIQI")
MAX_POINTS = 65535

# Straßenklassen (highway=*): 0 Fernstraße, 1 Hauptstraße, 2 Nebenstraße, 3 Rad-/Feldweg
HIGHWAY_CLASSES = {
    "motorway": 0, "motorway_link": 0, "trunk": 0, "trunk_link": 0,
    "primary": 1, "primary_link": 1, "secondary": 1, "secondary_link": 1, "tertiary": 1, "tertiary_link": 1,
    "unclassified": 2, "residential": 2, "living_street": 2, "service": 2, "road": 2, "pedestrian": 2,
    "cycleway": 3, "path": 3, "track": 3,
}
# Zufahrten und Parkplatzgassen blähen die Karte nur auf
SKIPPED_SERVICE = {"parking_aisle", "driveway", "drive-through", "emergency_access"}


# Knoten, an denen eine Lichtsignalanlage steht: an der Fahrbahn oder als ampelgeregelte Furt
def is_traffic_signal(tags):
    """Trägt dieser Knoten eine Ampel? (highway=traffic_signals bzw. eine Furt mit Signal)"""
    if tags.get("highway") == "traffic_signals":
        return True
    if tags.get("crossing") == "traffic_signals" or tags.get("crossing:signals") == "yes":
        return True
    # Älteres Tagging an Furten
    return tags.get("crossing_ref") == "pelican"


def highway_class(tags):
    """Klasse eines Wegs aus seinen Tags, None wenn er nicht in die Karte gehört"""
    kind = HIGHWAY_CLASSES.get(tags.get("highway"))
    if kind is None:
        return None
    if tags.get("highway") == "service" and tags.get("service") in SKIPPED_SERVICE:
        return None
    if tags.get("area") == "yes":
        return None
    return kind


FLAG_ONEWAY_FORWARD = 1 << 0
FLAG_ONEWAY_REVERSE = 1 << 1
FLAG_BICYCLE_BOTH_WAYS = 1 << 2
# Teil eines Kreisverkehrs: Wer hier fährt, folgt dem Ring, bis er (mit Blinker) ausfährt
FLAG_ROUNDABOUT = 1 << 3

LAYER_SHIFT = 4
LAYER_MINIMUM = -8
LAYER_MAXIMUM = 7

SPEED_UNKNOWN = 0
SPEED_UNLIMITED = 255
# Schrittgeschwindigkeit (verkehrsberuhigter Bereich)
SPEED_WALK = 7
# Angaben wie maxspeed=DE:urban oder zone:maxspeed=DE:30
IMPLICIT_SPEEDS = {
    "de:urban": 50, "de:rural": 100, "de:motorway": SPEED_UNLIMITED, "de:living_street": SPEED_WALK,
    "de:walk": SPEED_WALK, "de:zone30": 30, "de:zone:30": 30, "de:30": 30, "de:zone20": 20, "de:zone:20": 20,
    "de:20": 20, "de:zone10": 10, "de:zone:10": 10, "de:10": 10, "de:bicycle_road": 30,
}


def parse_speed(value):
    """Ein maxspeed-Wert als km/h, SPEED_UNLIMITED oder None, wenn nicht deutbar"""
    if not value:
        return None
    text = value.strip().lower()
    if text in ("none", "no"):
        return SPEED_UNLIMITED
    if text == "walk":
        return SPEED_WALK
    if text in IMPLICIT_SPEEDS:
        return IMPLICIT_SPEEDS[text]
    factor = 1.0
    if text.endswith("mph"):
        text, factor = text[:-3].strip(), 1.609344
    elif text.endswith("km/h"):
        text = text[:-4].strip()
    if not text.isdigit():
        return None
    speed = round(int(text) * factor)
    return speed if 1 <= speed <= 254 else None


def speed_limit(tags):
    """
    Tempolimit eines Wegs: ausdrücklich getaggt, sonst aus Zonen-/Quellangaben.
    Aus dem Straßentyp wird nur der verkehrsberuhigte Bereich abgeleitet – geraten wird nicht.
    """
    for key in ("maxspeed", "zone:maxspeed", "maxspeed:type", "source:maxspeed"):
        speed = parse_speed(tags.get(key))
        if speed is not None:
            return speed
    if tags.get("highway") == "living_street":
        return SPEED_WALK
    return SPEED_UNKNOWN


def oneway_flags(tags):
    """Einbahn-Kennzeichen eines Wegs"""
    oneway = (tags.get("oneway") or "").lower()
    if oneway in ("yes", "true", "1"):
        flags = FLAG_ONEWAY_FORWARD
    elif oneway in ("-1", "reverse"):
        flags = FLAG_ONEWAY_REVERSE
    elif oneway not in ("no", "false", "0") and (
            tags.get("junction") in ("roundabout", "circular") or tags.get("highway") in ("motorway", "motorway_link")):
        # Kreisverkehre und Autobahnen sind auch ohne Tag Einbahnstraßen
        flags = FLAG_ONEWAY_FORWARD
    else:
        return 0
    opposite_cycleway = any(
        (tags.get(key) or "").startswith("opposite")
        for key in ("cycleway", "cycleway:left", "cycleway:right", "cycleway:both"))
    if tags.get("oneway:bicycle") == "no" or opposite_cycleway:
        flags |= FLAG_BICYCLE_BOTH_WAYS
    return flags


def layer(tags):
    """
    Ebene eines Wegs: das layer-Tag, sonst +1 für Brücken und -1 für Tunnel.
    Zwei Wege, die sich auf verschiedenen Ebenen kreuzen, treffen sich nicht.
    """
    try:
        value = int((tags.get("layer") or "").strip())
    except ValueError:
        value = None
    if value is None:
        if tags.get("bridge") not in (None, "no"):
            value = 1
        elif tags.get("tunnel") not in (None, "no"):
            value = -1
        else:
            value = 0
    return max(LAYER_MINIMUM, min(LAYER_MAXIMUM, value))


# Radweg-Kennzeichen: stehen in der Datei in den oberen Bits des Klassen-Bytes, hier oberhalb des Kennzeichen-Bytes
FLAG_CYCLE_TRACK_RIGHT = 1 << 8
FLAG_CYCLE_TRACK_LEFT = 1 << 9
FLAG_CYCLEWAY = 1 << 10
CYCLE_FLAGS_SHIFT = 8
CYCLE_FLAGS_MASK = 0x07
KIND_MASK = 0x0F


def cycle_flags(tags):
    """
    Radweg-Kennzeichen eines Wegs.

    Baulich getrennte Radwege sind in OSM entweder eine Eigenschaft der Straße (cycleway=track, je Seite in
    Richtung des Wegs) oder ein eigener Weg (highway=cycleway bzw. ein Pfad, der für Räder ausgewiesen ist).
    Radfahrstreifen auf der Fahrbahn (cycleway=lane) zählen nicht: Dort fährt man im Verkehr.
    """
    highway = tags.get("highway")
    if highway == "cycleway" or (highway in ("path", "track") and tags.get("bicycle") == "designated"):
        return FLAG_CYCLEWAY
    both = tags.get("cycleway:both") == "track"
    plain = tags.get("cycleway") == "track"
    oneway = oneway_flags(tags) & (FLAG_ONEWAY_FORWARD | FLAG_ONEWAY_REVERSE)
    flags = 0
    if both or plain or tags.get("cycleway:right") == "track":
        flags |= FLAG_CYCLE_TRACK_RIGHT
    # cycleway=track ohne Seitenangabe: an einer Einbahnstraße nur rechts
    if both or (plain and not oneway) or tags.get("cycleway:left") == "track":
        flags |= FLAG_CYCLE_TRACK_LEFT
    return flags


def road_flags(tags):
    """Kennzeichen eines Wegs: Einbahn-Kennzeichen, Kreisverkehr, Ebene und (ab Bit 8) Radweg-Kennzeichen"""
    roundabout = FLAG_ROUNDABOUT if tags.get("junction") in ("roundabout", "circular") else 0
    return oneway_flags(tags) | roundabout | ((layer(tags) & 0x0F) << LAYER_SHIFT) | cycle_flags(tags)


def layer_of(flags):
    """Ebene aus dem Kennzeichen-Byte"""
    value = (flags >> LAYER_SHIFT) & 0x0F
    return value - 16 if value >= 8 else value


def project(longitude, latitude, zoom=ZOOM):
    """WGS84 -> globale Kachelkoordinaten in Einheiten (Kachel * EXTENT), y wächst nach Süden"""
    scale = (1 << zoom) * EXTENT
    x = (longitude + 180.0) / 360.0 * scale
    sin_latitude = math.sin(math.radians(max(min(latitude, 85.0511), -85.0511)))
    y = (0.5 - math.log((1 + sin_latitude) / (1 - sin_latitude)) / (4 * math.pi)) * scale
    return x, y


def simplify(points, tolerance):
    """Douglas-Peucker; Anfang und Ende bleiben erhalten"""
    if len(points) < 3:
        return list(points)
    keep = [False] * len(points)
    keep[0] = keep[-1] = True
    stack = [(0, len(points) - 1)]
    while stack:
        first, last = stack.pop()
        ax, ay = points[first]
        bx, by = points[last]
        dx, dy = bx - ax, by - ay
        length_squared = dx * dx + dy * dy
        worst, worst_distance = -1, tolerance * tolerance
        for index in range(first + 1, last):
            px, py = points[index]
            if length_squared == 0:
                distance = (px - ax) ** 2 + (py - ay) ** 2
            else:
                t = max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / length_squared))
                distance = (px - ax - t * dx) ** 2 + (py - ay - t * dy) ** 2
            if distance > worst_distance:
                worst, worst_distance = index, distance
        if worst >= 0:
            keep[worst] = True
            stack.append((first, worst))
            stack.append((worst, last))
    return [point for point, kept in zip(points, keep) if kept]


def clip_segment(ax, ay, bx, by, minimum_x, minimum_y, maximum_x, maximum_y):
    """Liang-Barsky: Teil der Strecke im Rechteck oder None"""
    dx, dy = bx - ax, by - ay
    t0, t1 = 0.0, 1.0
    for p, q in ((-dx, ax - minimum_x), (dx, maximum_x - ax), (-dy, ay - minimum_y), (dy, maximum_y - ay)):
        if p == 0:
            if q < 0:
                return None
            continue
        t = q / p
        if p < 0:
            if t > t1:
                return None
            t0 = max(t0, t)
        else:
            if t < t0:
                return None
            t1 = min(t1, t)
    return (ax + t0 * dx, ay + t0 * dy, ax + t1 * dx, ay + t1 * dy)


def split_into_tiles(points):
    """
    Zerlegt einen Linienzug (globale Einheiten) an den Kachelgrenzen.

    :return: {(kachel_x, kachel_y): [Linienzug, ...]} mit ganzzahligen Koordinaten 0..EXTENT relativ zur Kachel
    """
    tiles = {}
    open_lines = {}

    def add(tile, start, end):
        origin_x, origin_y = tile[0] * EXTENT, tile[1] * EXTENT
        local_start = (round(start[0] - origin_x), round(start[1] - origin_y))
        local_end = (round(end[0] - origin_x), round(end[1] - origin_y))
        line = open_lines.get(tile)
        if line is not None and line[-1] == local_start:
            if local_end != local_start:
                line.append(local_end)
            return
        if local_start == local_end:
            return
        line = [local_start, local_end]
        open_lines[tile] = line
        tiles.setdefault(tile, []).append(line)

    for (ax, ay), (bx, by) in zip(points, points[1:]):
        first_x, last_x = sorted((int(ax // EXTENT), int(bx // EXTENT)))
        first_y, last_y = sorted((int(ay // EXTENT), int(by // EXTENT)))
        if first_x == last_x and first_y == last_y:
            add((first_x, first_y), (ax, ay), (bx, by))
            continue
        for tile_x in range(first_x, last_x + 1):
            for tile_y in range(first_y, last_y + 1):
                clipped = clip_segment(ax, ay, bx, by, tile_x * EXTENT, tile_y * EXTENT,
                                       (tile_x + 1) * EXTENT, (tile_y + 1) * EXTENT)
                if clipped:
                    add((tile_x, tile_y), clipped[0:2], clipped[2:4])
    return tiles


def encode_line(kind, line, flags=0, speed=SPEED_UNKNOWN):
    """Ein Linienzug im Kachelformat; zu lange Linienzüge schneidet der Aufrufer vorher"""
    if not 2 <= len(line) <= MAX_POINTS:
        raise ValueError("Linienzug braucht 2 bis 65535 Punkte")
    kind_byte = (kind & KIND_MASK) | (((flags >> CYCLE_FLAGS_SHIFT) & CYCLE_FLAGS_MASK) << 4)
    parts = [struct.pack("<BBBHHH", kind_byte, flags & 0xFF, speed, len(line), line[0][0], line[0][1])]
    for (ax, ay), (bx, by) in zip(line, line[1:]):
        parts.append(struct.pack("<hh", bx - ax, by - ay))
    return b"".join(parts)


class TileCollector:
    """Sammelt die kodierten Linienzüge und Ampeln je Kachel"""

    def __init__(self, tolerance=4.0):
        self.tolerance = tolerance
        self.tiles = {}
        self.counts = {}
        self.points = 0
        # (x, y) -> [(lokales x, lokales y, Ebene), ...]
        self.signals = {}

    def add_signal(self, longitude, latitude, layer=0):
        """Eine kartierte Ampel; die Ebene stammt vom Weg, an dem sie hängt"""
        x, y = project(longitude, latitude)
        tile = (int(x // EXTENT), int(y // EXTENT))
        local = (int(x) % EXTENT, int(y) % EXTENT)
        self.signals.setdefault(tile, []).append((local[0], local[1], clamp_layer(layer)))

    def add_way(self, kind, coordinates, flags=0, speed=SPEED_UNKNOWN):
        """coordinates: [(Länge, Breite), ...] in WGS84, in der Richtung des Wegs"""
        projected = [project(longitude, latitude) for longitude, latitude in coordinates]
        simplified = simplify(projected, self.tolerance)
        if len(simplified) < 2:
            return
        for tile, lines in split_into_tiles(simplified).items():
            buffer = self.tiles.setdefault(tile, bytearray())
            for line in lines:
                for start in range(0, len(line) - 1, MAX_POINTS - 1):
                    chunk = line[start:start + MAX_POINTS]
                    if len(chunk) < 2:
                        continue
                    buffer += encode_line(kind, chunk, flags, speed)
                    self.counts[tile] = self.counts.get(tile, 0) + 1
                    self.points += len(chunk)

    def compressed_tiles(self):
        """[((x, y), zlib-Daten), ...] aufsteigend nach (x, y) – bei gleichem Eingang Byte für Byte gleich"""
        compressed = []
        # Ampeln können in Kacheln liegen, durch die keine Linie läuft (am Kachelrand)
        for tile in sorted(set(self.tiles) | set(self.signals)):
            count = self.counts.get(tile, 0)
            if count > 65535:
                raise ValueError(f"Kachel {tile} hat zu viele Linienzüge ({count})")
            payload = struct.pack("<H", count) + bytes(self.tiles.get(tile, b""))
            payload += encode_signals(self.signals.get(tile, []))
            compressed.append((tile, zlib.compress(payload, 9)))
        return compressed

    def write(self, path):
        """Schreibt die Kartendatei, liefert (Kachelzahl, Dateigröße)"""
        compressed = self.compressed_tiles()
        data = encode_map(compressed, flags=MAP_HAS_SIGNALS)
        with open(path, "wb") as output:
            output.write(data)
        return len(compressed), len(data)


def clamp_layer(layer):
    """Ebene auf den Wertebereich des Formats begrenzen"""
    return max(LAYER_MINIMUM, min(LAYER_MAXIMUM, int(layer)))


def encode_signals(signals):
    """Ampelblock einer Kachel; leer bleibt leer – das kostet zwei Byte und spart eine Fallunterscheidung"""
    if len(signals) > 65535:
        raise ValueError(f"zu viele Ampeln in einer Kachel ({len(signals)})")
    parts = [struct.pack("<H", len(signals))]
    for x, y, layer in signals:
        parts.append(struct.pack("<HHb", x, y, layer))
    return b"".join(parts)


def encode_map(compressed, flags=0):
    """Kartendatei aus fertig komprimierten Kacheln [((x, y), Daten), ...], aufsteigend nach (x, y)"""
    offset = HEADER.size + INDEX_ENTRY.size * len(compressed)
    parts = [HEADER.pack(MAGIC, ZOOM, flags, len(compressed))]
    for (tile_x, tile_y), data in compressed:
        parts.append(INDEX_ENTRY.pack(tile_x, tile_y, offset, len(data)))
        offset += len(data)
    parts.extend(data for _, data in compressed)
    return b"".join(parts)


def read_tile(path, tile_x, tile_y, with_signals=False):
    """Liest eine Kachel zurück (für Tests und Stichproben), siehe decode_tile; None, wenn sie fehlt"""
    with open(path, "rb") as source:
        magic, zoom, flags, count = HEADER.unpack(source.read(HEADER.size))
        if magic != MAGIC:
            raise ValueError("keine CBRM1-Datei")
        index = source.read(INDEX_ENTRY.size * count)
        for position in range(count):
            x, y, offset, length = INDEX_ENTRY.unpack_from(index, position * INDEX_ENTRY.size)
            if (x, y) == (tile_x, tile_y):
                source.seek(offset)
                return decode_tile(zlib.decompress(source.read(length)), with_signals)
    return None


def decode_tile(data, with_signals=False):
    """
    [(Klasse, Kennzeichen, Tempolimit, [(x, y), ...]), ...]

    :param with_signals: zusätzlich die Ampeln als zweites Ergebnis [(x, y, Ebene), ...]
    """
    (count,) = struct.unpack_from("<H", data, 0)
    position = 2
    lines = []
    for _ in range(count):
        kind, flags, speed, points, x, y = struct.unpack_from("<BBBHHH", data, position)
        position += 9
        line = [(x, y)]
        for _ in range(points - 1):
            dx, dy = struct.unpack_from("<hh", data, position)
            position += 4
            x, y = x + dx, y + dy
            line.append((x, y))
        lines.append((kind & KIND_MASK, flags | (((kind >> 4) & CYCLE_FLAGS_MASK) << CYCLE_FLAGS_SHIFT), speed, line))
    if not with_signals:
        return lines
    return lines, decode_signals(data, position)


def decode_signals(data, position):
    """Ampelblock hinter den Linienzügen; fehlt er (ältere Karte), ist die Liste leer"""
    if position + 2 > len(data):
        return []
    (count,) = struct.unpack_from("<H", data, position)
    position += 2
    signals = []
    for _ in range(count):
        if position + 5 > len(data):
            break
        x, y, layer = struct.unpack_from("<HHb", data, position)
        position += 5
        signals.append((x, y, layer))
    return signals
