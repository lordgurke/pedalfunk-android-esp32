#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Baut aus einem OpenStreetMap-Auszug die Straßenkarte für die App (Format siehe roadmap.py).

    build_roadmap.py <strassen.osm.pbf> <ausgabe.cbrm>

Die Eingabe sollte schon auf Straßen gefiltert sein (osmium tags-filter), sonst dauert es unnötig lange.
Kartendaten: © OpenStreetMap-Mitwirkende, ODbL.
"""
import sys
import time

import osmium

from roadmap import TileCollector, highway_class, is_traffic_signal, layer, road_flags, speed_limit


class RoadHandler(osmium.SimpleHandler):
    """
    Liest Wege und Ampeln. Die Ebene einer Ampel steht nicht am Knoten, sondern am Weg, an dem sie
    hängt – deshalb werden die Knoten zuerst gesammelt und beim Durchlauf der Wege zugeordnet. In einer
    PBF-Datei kommen Knoten vor Wegen, ein zweiter Durchlauf ist also nicht nötig.
    """

    def __init__(self, collector):
        super().__init__()
        self.collector = collector
        self.ways = 0
        self.skipped = 0
        # Knoten-ID -> [Länge, Breite, Ebene]
        self.signals = {}

    def node(self, node):
        if not is_traffic_signal({tag.k: tag.v for tag in node.tags}) or not node.location.valid():
            return
        self.signals[node.id] = [node.location.lon, node.location.lat, 0]

    def way(self, way):
        tags = {tag.k: tag.v for tag in way.tags}
        kind = highway_class(tags)
        if kind is None:
            return
        # Eine Ampel erbt die Ebene ihres Wegs; hängt sie an mehreren, gilt die erste von null verschiedene
        way_layer = layer(tags)
        if way_layer:
            for node in way.nodes:
                signal = self.signals.get(node.ref)
                if signal is not None and signal[2] == 0:
                    signal[2] = way_layer
        try:
            coordinates = [(node.lon, node.lat) for node in way.nodes if node.location.valid()]
        except osmium.InvalidLocationError:
            self.skipped += 1
            return
        if len(coordinates) < 2:
            self.skipped += 1
            return
        self.collector.add_way(kind, coordinates, road_flags(tags), speed_limit(tags))
        self.ways += 1
        if self.ways % 250_000 == 0:
            print(f"  {self.ways} Wege …", flush=True)


def main(arguments):
    if len(arguments) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    source, target = arguments
    started = time.monotonic()
    collector = TileCollector()
    handler = RoadHandler(collector)
    # flex_mem: Knotenpositionen im Speicher, für Länderauszüge ausreichend
    handler.apply_file(source, locations=True, idx="flex_mem")
    for longitude, latitude, layer in handler.signals.values():
        collector.add_signal(longitude, latitude, layer)
    tiles, size = collector.write(target)
    print(f"{handler.ways} Wege ({handler.skipped} übersprungen), {collector.points} Punkte, "
          f"{len(handler.signals)} Ampeln, {tiles} Kacheln, {size / 1e6:.1f} MB "
          f"in {time.monotonic() - started:.0f} s")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
