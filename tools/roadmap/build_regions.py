#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Baut die Regionskarten für die Karten-Verteilung und legt sie mit signiertem Index ab
(docs/karten-verteilung.md, Format des Index in publish.py).

    build_regions.py --roads <strassen.osm.pbf> --boundaries <grenzen.osm.pbf> --output <ablage>
                     --key <privater-schluessel.pem> --osm-timestamp <ISO 8601> [--regions DE-NW,DE-HE] [--keep-days 14]

Beide Eingaben sind vorgefilterte Auszüge desselben Gebiets (osmium tags-filter, siehe docker/map/publish-maps.sh).
Ohne --regions müssen alle Regionen aus regions.py gebaut werden können; fehlt eine, bricht der Lauf ab und
die bisherige Ablage bleibt, wie sie ist. Fehlen einer Grenze Wege, weil sie außerhalb des Auszugs liegen,
werden die Lücken gerade geschlossen und gemeldet.

Kartendaten: © OpenStreetMap-Mitwirkende, ODbL.
"""
import argparse
import re
import resource
import sys
import time

import osmium
import shapely
from shapely.ops import unary_union

from build_roadmap import RoadHandler
from publish import RegionMap, load_private_key, publish
from regions import REGIONS, area_from_lines, assign_tiles, region_of_boundary
from roadmap import TileCollector, encode_map

TIMESTAMP = re.compile(r"\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z")


class BoundaryMembers(osmium.SimpleHandler):
    """Erster Durchgang: welche Wege gehören zu den Grenzen der Regionen"""

    def __init__(self, wanted):
        super().__init__()
        self.wanted = wanted
        # {Region: {"outer": [Weg-ID, ...], "inner": [...]}}
        self.members = {}

    def relation(self, relation):
        region = region_of_boundary({tag.k: tag.v for tag in relation.tags})
        if region not in self.wanted:
            return
        members = self.members.setdefault(region, {"outer": [], "inner": []})
        for member in relation.members:
            if member.type == "w":
                members["inner" if member.role == "inner" else "outer"].append(member.ref)


class BoundaryHandler(osmium.SimpleHandler):
    """Zweiter Durchgang: Flächen der Regionen aus den Grenz-Relationen, dazu die Linien ihrer Wege"""

    def __init__(self, wanted, members):
        super().__init__()
        self.wanted = wanted
        self.members = members
        self.needed = {way for parts in members.values() for ways in parts.values() for way in ways}
        self.factory = osmium.geom.WKBFactory()
        self.lines = {}
        self.parts = {}

    def way(self, way):
        if way.id in self.needed:
            self.lines[way.id] = [(node.lon, node.lat) for node in way.nodes if node.location.valid()]

    def area(self, area):
        if area.from_way():
            return
        region = region_of_boundary({tag.k: tag.v for tag in area.tags})
        if region not in self.wanted:
            return
        try:
            self.parts.setdefault(region, []).append(shapely.from_wkb(self.factory.create_multipolygon(area)))
        except RuntimeError:
            pass

    def areas(self):
        """
        :return: ({Region: Fläche}, {Region: (fehlende Wege, Lücken)} für geflickte Grenzen, [Regionen ohne Fläche])
        """
        areas = {region: unary_union(parts) for region, parts in self.parts.items()}
        patched = {}
        broken = []
        for region, members in self.members.items():
            if region in areas:
                continue
            missing = [way for ways in members.values() for way in ways if way not in self.lines]
            # Sind alle Wege da, ist die Grenze in OSM selbst kaputt – das wird nicht geflickt
            if not missing:
                broken.append(region)
                continue
            try:
                areas[region], gaps = area_from_lines(
                    [self.lines[way] for way in members["outer"] if way in self.lines],
                    [self.lines[way] for way in members["inner"] if way in self.lines])
            except ValueError:
                broken.append(region)
                continue
            patched[region] = (len(missing), gaps)
        return areas, patched, broken


def read_areas(path, wanted):
    """Flächen der verlangten Regionen aus dem Grenz-Auszug, siehe BoundaryHandler.areas"""
    members = BoundaryMembers(wanted)
    members.apply_file(path)
    boundaries = BoundaryHandler(wanted, members.members)
    boundaries.apply_file(path, locations=True, idx="flex_mem")
    return boundaries.areas()


def parse_arguments(arguments):
    parser = argparse.ArgumentParser(description="Regionskarten bauen und ablegen")
    parser.add_argument("--roads", required=True)
    parser.add_argument("--boundaries", required=True)
    parser.add_argument("--output", required=True)
    parser.add_argument("--key", required=True)
    parser.add_argument("--osm-timestamp", required=True)
    parser.add_argument("--regions", default="")
    parser.add_argument("--keep-days", type=int, default=14)
    options = parser.parse_args(arguments)
    if not TIMESTAMP.fullmatch(options.osm_timestamp):
        parser.error("--osm-timestamp: erwartet JJJJ-MM-TTThh:mm:ssZ")
    if options.keep_days < 0:
        parser.error("--keep-days: nicht negativ")
    options.regions = [region for region in options.regions.split(",") if region]
    unknown = [region for region in options.regions if region not in REGIONS]
    if unknown:
        parser.error(f"--regions: unbekannt: {', '.join(unknown)}")
    return options


def main(arguments):
    options = parse_arguments(arguments)
    wanted = options.regions or list(REGIONS)
    private_key = load_private_key(options.key)
    started = time.monotonic()

    print("Lese Grenzen …", flush=True)
    areas, patched, broken = read_areas(options.boundaries, set(wanted))
    # Am Rand des Auszugs fehlen Grenzwege, die ganz außerhalb liegen: lose Enden gerade verbunden
    for region, (missing_ways, gaps) in sorted(patched.items()):
        print(f"  {region}: {missing_ways} Grenzwege fehlen im Auszug, {len(gaps)} Lücken geschlossen", flush=True)
        for meters, start, end in gaps:
            print(f"    {meters / 1000:.2f} km von {start[1]:.5f},{start[0]:.5f} bis {end[1]:.5f},{end[0]:.5f}", flush=True)
    missing = sorted((set(wanted) - set(areas)) | set(broken))
    if missing:
        print(f"Abbruch: Grenze fehlt oder ist kaputt: {', '.join(missing)}", file=sys.stderr)
        return 1

    print("Lese Straßen …", flush=True)
    collector = TileCollector()
    roads = RoadHandler(collector)
    roads.apply_file(options.roads, locations=True, idx="flex_mem")
    print(f"  {roads.ways} Wege ({roads.skipped} übersprungen), {collector.points} Punkte", flush=True)

    print("Komprimiere Kacheln …", flush=True)
    compressed = dict(collector.compressed_tiles())
    # Die Rohdaten werden nicht mehr gebraucht und sind groß
    collector.tiles.clear()

    print("Ordne Kacheln zu …", flush=True)
    assigned = assign_tiles(sorted(compressed), areas)
    empty = sorted(region for region, tiles in assigned.items() if not tiles)
    if empty:
        print(f"Abbruch: Region ohne Kacheln: {', '.join(empty)}", file=sys.stderr)
        return 1

    region_maps = [
        RegionMap(region, REGIONS[region], areas[region].bounds, len(tiles),
                  encode_map([(tile, compressed[tile]) for tile in tiles]))
        for region, tiles in assigned.items()
    ]
    changed, removed = publish(options.output, region_maps, options.osm_timestamp, private_key, options.keep_days)

    total = sum(len(region_map.data) for region_map in region_maps)
    # Linux zählt in KiB
    peak_megabytes = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss // 1024
    print(f"{len(region_maps)} Regionen, {len(compressed)} Kacheln, {total / 1e6:.1f} MB "
          f"in {time.monotonic() - started:.0f} s, Speicher-Spitze {peak_megabytes} MB")
    print(f"Geändert: {', '.join(changed) if changed else 'nichts'}")
    if removed:
        print(f"Gelöscht: {', '.join(removed)}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
