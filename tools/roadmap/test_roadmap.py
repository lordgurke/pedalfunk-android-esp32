# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

import struct
#!/usr/bin/env python3
"""Tests für Kachelung, Vereinfachung und Dateiformat der Straßenkarte (ohne OSM-Bibliothek)."""
import os
import tempfile
import unittest

from roadmap import (EXTENT, FLAG_BICYCLE_BOTH_WAYS, FLAG_ONEWAY_FORWARD, FLAG_ONEWAY_REVERSE, HEADER,
                     MAP_HAS_SIGNALS, SPEED_UNKNOWN,
                     SPEED_UNLIMITED, SPEED_WALK, TileCollector, clip_segment, decode_tile, encode_line, highway_class,
                     is_traffic_signal, oneway_flags, parse_speed, project, read_tile, simplify, speed_limit, split_into_tiles)


class Classification(unittest.TestCase):
    def test_classes(self):
        self.assertEqual(highway_class({"highway": "motorway"}), 0)
        self.assertEqual(highway_class({"highway": "tertiary_link"}), 1)
        self.assertEqual(highway_class({"highway": "residential"}), 2)
        self.assertEqual(highway_class({"highway": "cycleway"}), 3)

    def test_skips_what_does_not_belong_on_the_map(self):
        self.assertIsNone(highway_class({"highway": "footway"}))
        self.assertIsNone(highway_class({"highway": "steps"}))
        self.assertIsNone(highway_class({"building": "yes"}))
        self.assertIsNone(highway_class({"highway": "service", "service": "parking_aisle"}))
        self.assertIsNone(highway_class({"highway": "pedestrian", "area": "yes"}))
        self.assertEqual(highway_class({"highway": "service"}), 2)


class Attributes(unittest.TestCase):
    def test_explicit_speed(self):
        self.assertEqual(parse_speed("50"), 50)
        self.assertEqual(parse_speed(" 30 km/h"), 30)
        self.assertEqual(parse_speed("20 mph"), 32)
        self.assertEqual(parse_speed("none"), SPEED_UNLIMITED)
        self.assertEqual(parse_speed("walk"), SPEED_WALK)
        self.assertEqual(parse_speed("DE:urban"), 50)
        self.assertEqual(parse_speed("DE:zone30"), 30)

    def test_unusable_speed(self):
        for value in (None, "", "signals", "variable", "50;30", "-5", "0", "999", "DE:irgendwas"):
            self.assertIsNone(parse_speed(value), value)

    def test_speed_limit_falls_back_to_zone_and_source(self):
        self.assertEqual(speed_limit({"highway": "residential", "maxspeed": "30"}), 30)
        self.assertEqual(speed_limit({"highway": "residential", "zone:maxspeed": "DE:30"}), 30)
        self.assertEqual(speed_limit({"highway": "secondary", "source:maxspeed": "DE:urban"}), 50)
        # Ausdrückliche Angabe hat Vorrang; ist sie nicht deutbar, zählt die nächste
        self.assertEqual(speed_limit({"highway": "primary", "maxspeed": "signals", "maxspeed:type": "DE:rural"}), 100)
        self.assertEqual(speed_limit({"highway": "living_street"}), SPEED_WALK)

    def test_speed_limit_is_never_guessed(self):
        self.assertEqual(speed_limit({"highway": "residential"}), SPEED_UNKNOWN)
        self.assertEqual(speed_limit({"highway": "primary"}), SPEED_UNKNOWN)

    def test_oneway(self):
        self.assertEqual(oneway_flags({"highway": "residential"}), 0)
        self.assertEqual(oneway_flags({"highway": "residential", "oneway": "yes"}), FLAG_ONEWAY_FORWARD)
        self.assertEqual(oneway_flags({"highway": "residential", "oneway": "-1"}), FLAG_ONEWAY_REVERSE)
        self.assertEqual(oneway_flags({"highway": "residential", "oneway": "no"}), 0)
        self.assertEqual(oneway_flags({"highway": "tertiary", "junction": "roundabout"}), FLAG_ONEWAY_FORWARD)
        self.assertEqual(oneway_flags({"highway": "motorway"}), FLAG_ONEWAY_FORWARD)

    def test_oneway_open_for_bicycles(self):
        both = FLAG_ONEWAY_FORWARD | FLAG_BICYCLE_BOTH_WAYS
        self.assertEqual(oneway_flags({"highway": "residential", "oneway": "yes", "oneway:bicycle": "no"}), both)
        self.assertEqual(oneway_flags({"highway": "residential", "oneway": "yes", "cycleway": "opposite_lane"}), both)
        # Ohne Einbahnstraße gibt es nichts freizugeben
        self.assertEqual(oneway_flags({"highway": "residential", "oneway:bicycle": "no"}), 0)

    def test_layer(self):
        from roadmap import FLAG_ONEWAY_FORWARD, layer, layer_of, road_flags
        self.assertEqual(layer({"highway": "residential"}), 0)
        self.assertEqual(layer({"highway": "residential", "bridge": "yes"}), 1)
        self.assertEqual(layer({"highway": "residential", "bridge": "viaduct"}), 1)
        self.assertEqual(layer({"highway": "residential", "bridge": "no"}), 0)
        self.assertEqual(layer({"highway": "residential", "tunnel": "yes"}), -1)
        # Das layer-Tag hat Vorrang, Unsinn darin nicht
        self.assertEqual(layer({"highway": "residential", "bridge": "yes", "layer": "2"}), 2)
        self.assertEqual(layer({"highway": "residential", "tunnel": "yes", "layer": "-2"}), -2)
        self.assertEqual(layer({"highway": "residential", "bridge": "yes", "layer": "oben"}), 1)
        self.assertEqual(layer({"highway": "residential", "layer": "99"}), 7)
        self.assertEqual(layer({"highway": "residential", "layer": "-99"}), -8)

        # Im Kennzeichen-Byte neben den Einbahn-Bits
        flags = road_flags({"highway": "residential", "oneway": "yes", "tunnel": "yes"})
        self.assertEqual(flags & 0x07, FLAG_ONEWAY_FORWARD)
        self.assertEqual(layer_of(flags), -1)
        self.assertEqual(layer_of(road_flags({"highway": "residential", "bridge": "yes"})), 1)
        self.assertEqual(road_flags({"highway": "residential"}), 0)

    def test_cycle_flags(self):
        from roadmap import (FLAG_CYCLE_TRACK_LEFT, FLAG_CYCLE_TRACK_RIGHT, FLAG_CYCLEWAY, FLAG_ONEWAY_FORWARD,
                             cycle_flags, road_flags)
        both = FLAG_CYCLE_TRACK_LEFT | FLAG_CYCLE_TRACK_RIGHT
        self.assertEqual(cycle_flags({"highway": "tertiary", "cycleway:both": "track"}), both)
        self.assertEqual(cycle_flags({"highway": "tertiary", "cycleway": "track"}), both)
        # Ohne Seitenangabe an einer Einbahnstraße: nur rechts
        self.assertEqual(cycle_flags({"highway": "tertiary", "cycleway": "track", "oneway": "yes"}), FLAG_CYCLE_TRACK_RIGHT)
        self.assertEqual(cycle_flags({"highway": "tertiary", "cycleway:right": "track", "cycleway:left": "no"}), FLAG_CYCLE_TRACK_RIGHT)
        self.assertEqual(cycle_flags({"highway": "tertiary", "cycleway:left": "track"}), FLAG_CYCLE_TRACK_LEFT)
        # Radfahrstreifen, getrennt erfasste Radwege und nichts: kein Kennzeichen an der Straße
        for tags in ({"cycleway": "lane"}, {"cycleway:both": "separate"}, {"cycleway:both": "no"}, {}):
            self.assertEqual(cycle_flags({"highway": "tertiary", **tags}), 0)
        # Eigene Radwege – ein Feldweg ist keiner
        self.assertEqual(cycle_flags({"highway": "cycleway"}), FLAG_CYCLEWAY)
        self.assertEqual(cycle_flags({"highway": "path", "bicycle": "designated", "foot": "designated"}), FLAG_CYCLEWAY)
        self.assertEqual(cycle_flags({"highway": "track"}), 0)
        self.assertEqual(cycle_flags({"highway": "path", "bicycle": "yes"}), 0)

        # Durch die Datei: Die Kennzeichen reisen in den oberen Bits des Klassen-Bytes, die Klasse bleibt lesbar
        flags = road_flags({"highway": "tertiary", "cycleway": "track", "oneway": "yes", "bridge": "yes"})
        data = struct.pack("<H", 1) + encode_line(1, [(10, 10), (20, 30)], flags, 50)
        self.assertEqual(data[2], 1 | 0x10)
        self.assertEqual(decode_tile(data), [(1, flags, 50, [(10, 10), (20, 30)])])
        self.assertEqual(flags & 0xFF & FLAG_ONEWAY_FORWARD, FLAG_ONEWAY_FORWARD)

    def test_roundabout_flag(self):
        from roadmap import FLAG_ONEWAY_FORWARD, FLAG_ROUNDABOUT, road_flags
        # Kreisverkehre sind zugleich Einbahnstraßen in Linienrichtung
        self.assertEqual(road_flags({"highway": "tertiary", "junction": "roundabout"}), FLAG_ONEWAY_FORWARD | FLAG_ROUNDABOUT)
        self.assertEqual(road_flags({"highway": "tertiary", "junction": "circular"}) & FLAG_ROUNDABOUT, FLAG_ROUNDABOUT)
        self.assertEqual(road_flags({"highway": "tertiary", "oneway": "yes"}) & FLAG_ROUNDABOUT, 0)


class Geometry(unittest.TestCase):
    def test_projection_matches_known_tile(self):
        # Brandenburger Tor liegt in Kachel 14/8800/5373
        x, y = project(13.3777, 52.5163)
        self.assertEqual((int(x // EXTENT), int(y // EXTENT)), (8800, 5373))

    def test_simplify_drops_points_on_a_straight_line(self):
        self.assertEqual(simplify([(0, 0), (5, 0.1), (10, 0)], 1.0), [(0, 0), (10, 0)])
        self.assertEqual(simplify([(0, 0), (5, 5), (10, 0)], 1.0), [(0, 0), (5, 5), (10, 0)])
        self.assertEqual(simplify([(0, 0), (1, 1)], 1.0), [(0, 0), (1, 1)])

    def test_clip_segment(self):
        self.assertEqual(clip_segment(-10, 5, 30, 5, 0, 0, 20, 20), (0, 5, 20, 5))
        self.assertIsNone(clip_segment(-10, 30, 30, 30, 0, 0, 20, 20))
        self.assertEqual(clip_segment(5, 5, 6, 6, 0, 0, 20, 20), (5, 5, 6, 6))

    def test_way_inside_one_tile_stays_one_line(self):
        tiles = split_into_tiles([(100, 100), (200, 150), (300, 100)])
        self.assertEqual(tiles, {(0, 0): [[(100, 100), (200, 150), (300, 100)]]})

    def test_way_is_split_at_tile_border(self):
        tiles = split_into_tiles([(EXTENT - 100, 50), (EXTENT + 100, 50)])
        self.assertEqual(tiles[(0, 0)], [[(EXTENT - 100, 50), (EXTENT, 50)]])
        self.assertEqual(tiles[(1, 0)], [[(0, 50), (100, 50)]])

    def test_long_segment_crosses_several_tiles(self):
        tiles = split_into_tiles([(100, 100), (3 * EXTENT + 100, 100)])
        self.assertEqual(sorted(tiles), [(0, 0), (1, 0), (2, 0), (3, 0)])
        self.assertEqual(tiles[(1, 0)], [[(0, 100), (EXTENT, 100)]])

    def test_way_leaving_and_reentering_a_tile_gives_two_lines(self):
        tiles = split_into_tiles([(EXTENT - 50, 100), (EXTENT + 50, 100), (EXTENT + 50, 300), (EXTENT - 50, 300)])
        self.assertEqual(len(tiles[(0, 0)]), 2)
        self.assertEqual(len(tiles[(1, 0)]), 1)


class FileFormat(unittest.TestCase):
    def test_line_round_trip(self):
        line = [(0, 0), (4096, 4096), (100, 4000)]
        self.assertEqual(decode_tile(b"\x01\x00" + encode_line(3, line)), [(3, 0, SPEED_UNKNOWN, line)])
        encoded = encode_line(1, line, FLAG_ONEWAY_FORWARD | FLAG_BICYCLE_BOTH_WAYS, 30)
        self.assertEqual(decode_tile(b"\x01\x00" + encoded), [(1, 5, 30, line)])

    def test_rejects_degenerate_line(self):
        with self.assertRaises(ValueError):
            encode_line(0, [(1, 1)])

    def test_file_round_trip(self):
        collector = TileCollector()
        # Zwei Straßen am Brandenburger Tor, eine dritte in der Nachbarkachel östlich davon
        collector.add_way(1, [(13.3760, 52.5163), (13.3777, 52.5163), (13.3790, 52.5165)], FLAG_ONEWAY_FORWARD, 50)
        collector.add_way(3, [(13.3777, 52.5150), (13.3777, 52.5175)])
        collector.add_way(2, [(13.3900, 52.5163), (13.3950, 52.5163)])
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "test.cbrm")
            tiles, size = collector.write(path)
            self.assertEqual(os.path.getsize(path), size)
            self.assertEqual(tiles, 2)
            lines = read_tile(path, 8800, 5373)
            self.assertEqual([entry[:3] for entry in lines], [(1, FLAG_ONEWAY_FORWARD, 50), (3, 0, SPEED_UNKNOWN)])
            for *_, line in lines:
                for x, y in line:
                    self.assertTrue(0 <= x <= EXTENT and 0 <= y <= EXTENT)
            self.assertEqual([entry[0] for entry in read_tile(path, 8801, 5373)], [2])
            self.assertIsNone(read_tile(path, 1, 1))


if __name__ == "__main__":
    unittest.main()


class Signals(unittest.TestCase):
    """Ampeln je Kachel – der Block steht hinter den Linienzügen (roadmap.py, Format)"""

    def test_signals_survive_a_round_trip(self):
        collector = TileCollector()
        collector.add_way(1, [(7.0, 51.0), (7.001, 51.001)])
        collector.add_signal(7.0005, 51.0005, layer=1)
        collector.add_signal(7.0006, 51.0006, layer=0)
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "karte.cbrm")
            collector.write(path)
            with open(path, "rb") as source:
                _, _, flags, _ = HEADER.unpack(source.read(HEADER.size))
            self.assertTrue(flags & MAP_HAS_SIGNALS)
            x, y = project(7.0005, 51.0005)
            lines, signals = read_tile(path, int(x // EXTENT), int(y // EXTENT), with_signals=True)
        self.assertEqual(len(lines), 1)
        self.assertEqual(len(signals), 2)
        self.assertEqual(sorted(layer for _, _, layer in signals), [0, 1])

    def test_tiles_without_lines_still_carry_their_signals(self):
        # Eine Ampel kann in einer Kachel liegen, durch die keine Linie läuft
        collector = TileCollector()
        collector.add_signal(7.0005, 51.0005, layer=-1)
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "karte.cbrm")
            collector.write(path)
            x, y = project(7.0005, 51.0005)
            lines, signals = read_tile(path, int(x // EXTENT), int(y // EXTENT), with_signals=True)
        self.assertEqual(lines, [])
        self.assertEqual(len(signals), 1)
        self.assertEqual(signals[0][2], -1)

    def test_old_readers_see_the_lines_unchanged(self):
        # Der Ampelblock hängt hinten an: Wer nur die Linienzüge liest, merkt nichts davon
        collector = TileCollector()
        collector.add_way(1, [(7.0, 51.0), (7.001, 51.001)])
        collector.add_signal(7.0005, 51.0005, layer=1)
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "karte.cbrm")
            collector.write(path)
            x, y = project(7.0005, 51.0005)
            lines = read_tile(path, int(x // EXTENT), int(y // EXTENT))
        self.assertEqual(len(lines), 1)

    def test_signal_tags(self):
        self.assertTrue(is_traffic_signal({"highway": "traffic_signals"}))
        self.assertTrue(is_traffic_signal({"highway": "crossing", "crossing": "traffic_signals"}))
        self.assertTrue(is_traffic_signal({"highway": "crossing", "crossing:signals": "yes"}))
        self.assertFalse(is_traffic_signal({"highway": "crossing", "crossing": "zebra"}))
        self.assertFalse(is_traffic_signal({"highway": "stop"}))
        self.assertFalse(is_traffic_signal({}))
