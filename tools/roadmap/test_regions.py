#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""Tests für die Zuordnung der Kacheln zu Regionen (braucht shapely, läuft im Karten-Container)."""
import unittest

from shapely import box

from regions import (REGIONS, area_from_lines, assign_tiles, close_rings, country_of, distance_meters, region_of_boundary,
                     tile_bounds, tile_range)
from roadmap import EXTENT, ZOOM, project


class Catalogue(unittest.TestCase):
    def test_region_count(self):
        by_country = {}
        for region in REGIONS:
            by_country[country_of(region)] = by_country.get(country_of(region), 0) + 1
        self.assertEqual(by_country, {"DE": 16, "AT": 9, "CH": 26, "LI": 1})

    def test_boundary_tags(self):
        state = {"boundary": "administrative", "admin_level": "4", "ISO3166-2": "DE-NW"}
        self.assertEqual(region_of_boundary(state), "DE-NW")
        self.assertEqual(region_of_boundary({"boundary": "administrative", "admin_level": "2", "ISO3166-1": "LI"}), "LI")

    def test_foreign_and_other_boundaries(self):
        self.assertIsNone(region_of_boundary({"boundary": "administrative", "admin_level": "4", "ISO3166-2": "FR-GES"}))
        self.assertIsNone(region_of_boundary({"boundary": "administrative", "admin_level": "2", "ISO3166-1": "DE"}))
        self.assertIsNone(region_of_boundary({"boundary": "political", "admin_level": "4", "ISO3166-2": "DE-NW"}))
        # Gemeinden in Liechtenstein tragen LI-01 …, Regierungsbezirke keinen Landes-Code
        self.assertIsNone(region_of_boundary({"boundary": "administrative", "admin_level": "6", "ISO3166-2": "LI-01"}))
        self.assertIsNone(region_of_boundary({"boundary": "administrative", "admin_level": "5"}))


class Tiles(unittest.TestCase):
    def test_bounds_match_projection(self):
        tile = (8508, 5470)
        west, south, east, north = tile_bounds(*tile)
        x, y = project(west, north)
        self.assertAlmostEqual(x / EXTENT, tile[0], places=6)
        self.assertAlmostEqual(y / EXTENT, tile[1], places=6)
        x, y = project(east, south)
        self.assertAlmostEqual(x / EXTENT, tile[0] + 1, places=6)
        self.assertAlmostEqual(y / EXTENT, tile[1] + 1, places=6)

    def test_range_covers_bounds(self):
        west, south, east, north = tile_bounds(8508, 5470)
        margin = 1e-6
        self.assertEqual(tile_range((west + margin, south + margin, east - margin, north - margin)),
                         (8508, 5470, 8508, 5470))
        self.assertEqual(tile_range((west - margin, south - margin, east + margin, north + margin)),
                         (8507, 5469, 8509, 5471))


class Assignment(unittest.TestCase):
    def setUp(self):
        self.tiles = [(x, y) for x in range(8500, 8506) for y in range(5460, 5463)]
        # Grenze mitten durch die Kachelspalte 8502
        west = tile_bounds(8500, 5462)
        middle = tile_bounds(8502, 5460)
        east = tile_bounds(8505, 5460)
        border = (middle[0] + middle[2]) / 2
        self.areas = {
            "DE-NW": box(west[0], west[1], border, middle[3]),
            "DE-HE": box(border, west[1], east[2], middle[3]),
        }

    def test_border_tiles_belong_to_both(self):
        assigned = assign_tiles(self.tiles, self.areas)
        shared = set(assigned["DE-NW"]) & set(assigned["DE-HE"])
        self.assertEqual(shared, {(8502, 5460), (8502, 5461), (8502, 5462)})
        self.assertIn((8500, 5461), assigned["DE-NW"])
        self.assertNotIn((8500, 5461), assigned["DE-HE"])
        self.assertIn((8505, 5461), assigned["DE-HE"])
        self.assertNotIn((8505, 5461), assigned["DE-NW"])

    def test_every_tile_assigned_and_order_kept(self):
        assigned = assign_tiles(self.tiles, self.areas)
        self.assertEqual(set(assigned["DE-NW"]) | set(assigned["DE-HE"]), set(self.tiles))
        for tiles in assigned.values():
            self.assertEqual(tiles, sorted(tiles))

    def test_area_without_tiles(self):
        far_away = tile_bounds(9000, 5000)
        assigned = assign_tiles(self.tiles, {"AT-9": box(far_away[0], far_away[1], far_away[2], far_away[3])})
        self.assertEqual(assigned, {"AT-9": []})

    def test_zoom_is_the_map_zoom(self):
        self.assertEqual(ZOOM, 14)


class ClippedBoundaries(unittest.TestCase):
    # Quadrat von 0,1° Kantenlänge, im Uhrzeigersinn ab Südwest
    SOUTH_WEST, NORTH_WEST, NORTH_EAST, SOUTH_EAST = (6.0, 46.0), (6.0, 46.1), (6.1, 46.1), (6.1, 46.0)

    def test_distance(self):
        self.assertAlmostEqual(distance_meters((6.0, 46.0), (6.0, 46.1)), 11119.5, delta=1.0)
        self.assertAlmostEqual(distance_meters((6.0, 46.0), (6.1, 46.0)), 7724.3, delta=1.0)

    def test_complete_boundary_has_no_gaps(self):
        lines = [[self.SOUTH_WEST, self.NORTH_WEST, self.NORTH_EAST], [self.SOUTH_WEST, self.SOUTH_EAST, self.NORTH_EAST]]
        area, gaps = area_from_lines(lines, [])
        self.assertEqual(gaps, [])
        self.assertAlmostEqual(area.area, 0.01)

    def test_missing_side_is_closed_straight(self):
        lines = [[self.SOUTH_WEST, self.NORTH_WEST], [self.NORTH_WEST, self.NORTH_EAST], [self.SOUTH_EAST, self.NORTH_EAST]]
        area, gaps = area_from_lines(lines, [])
        self.assertAlmostEqual(area.area, 0.01)
        ((meters, start, end),) = gaps
        self.assertAlmostEqual(meters, 7724.3, delta=1.0)
        self.assertEqual({start, end}, {self.SOUTH_WEST, self.SOUTH_EAST})

    def test_two_gaps_join_the_nearest_ends(self):
        # Zwei Stücke, zwischen denen an zwei Ecken je ein kurzes Stück Grenze fehlt
        west = [(6.0, 46.01), self.NORTH_WEST, (6.09, 46.1)]
        east = [(6.1, 46.09), self.SOUTH_EAST, (6.01, 46.0)]
        rings, gaps = close_rings([east, west])
        self.assertEqual(len(rings), 1)
        self.assertEqual(len(gaps), 2)
        for meters, _, _ in gaps:
            self.assertLess(meters, 1500)
        area, _ = area_from_lines([east, west], [])
        self.assertTrue(area.is_valid)
        self.assertAlmostEqual(area.area, 0.01 - 2 * 0.00005)

    def test_enclave_stays_a_hole(self):
        outer = [[self.SOUTH_WEST, self.NORTH_WEST, self.NORTH_EAST, self.SOUTH_EAST]]
        inner = [[(6.04, 46.04), (6.04, 46.06), (6.06, 46.06), (6.06, 46.04), (6.04, 46.04)]]
        area, gaps = area_from_lines(outer, inner)
        self.assertEqual(len(gaps), 1)
        self.assertAlmostEqual(area.area, 0.01 - 0.0004)

    def test_separate_complete_rings_stay_separate(self):
        island = [(7.0, 47.0), (7.0, 47.01), (7.01, 47.01), (7.0, 47.0)]
        lines = [[self.SOUTH_WEST, self.NORTH_WEST, self.NORTH_EAST, self.SOUTH_EAST, self.SOUTH_WEST], island]
        area, gaps = area_from_lines(lines, [])
        self.assertEqual(gaps, [])
        self.assertEqual(len(area.geoms), 2)

    def test_nothing_usable(self):
        for lines in ([], [[self.SOUTH_WEST]], [[self.SOUTH_WEST, self.NORTH_WEST]]):
            with self.assertRaises(ValueError):
                area_from_lines(lines, [])
        # Sich selbst kreuzende Grenze
        with self.assertRaises(ValueError):
            area_from_lines([[self.SOUTH_WEST, self.NORTH_EAST, self.NORTH_WEST, self.SOUTH_EAST]], [])


if __name__ == "__main__":
    unittest.main()
