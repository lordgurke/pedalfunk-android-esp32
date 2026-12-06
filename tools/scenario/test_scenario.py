# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

import datetime
import json
import math
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "roadmap"))
import roadmap  # noqa: E402

import compile_scenario  # noqa: E402
import gpx  # noqa: E402
import scenario  # noqa: E402
import vehicle  # noqa: E402
from geometry import LocalFrame, angle_difference, bearing, distance, resample, smooth  # noqa: E402
from roadgraph import RoadGraph, RouteError  # noqa: E402

ORIGIN = (51.0, 7.0)
FRAME = LocalFrame(*ORIGIN)


def geo(east, north):
    return FRAME.to_geo((east, north))


def write_gpx(path, points, start="2026-10-01T10:00:00Z"):
    """points: [(Sekunden, Ost, Nord), ...]"""
    begin = datetime.datetime.fromisoformat(start.replace("Z", "+00:00"))
    lines = ['<?xml version="1.0"?><gpx version="1.1" xmlns="http://www.topografix.com/GPX/1/1"><trk><trkseg>']
    for seconds, east, north in points:
        latitude, longitude = geo(east, north)
        moment = (begin + datetime.timedelta(seconds=seconds)).isoformat().replace("+00:00", "Z")
        lines.append(f'<trkpt lat="{latitude:.7f}" lon="{longitude:.7f}"><ele>100</ele><time>{moment}</time></trkpt>')
    lines.append("</trkseg></trk></gpx>")
    with open(path, "w", encoding="utf-8") as output:
        output.write("".join(lines))


def write_map(path, ways):
    """ways: [(Klasse, Tags, [(Ost, Nord), ...]), ...]"""
    collector = roadmap.TileCollector(tolerance=0.0)
    for kind, tags, points in ways:
        coordinates = [(geo(east, north)[1], geo(east, north)[0]) for east, north in points]
        collector.add_way(kind, coordinates, roadmap.road_flags(tags), roadmap.speed_limit(tags))
    collector.write(path)


def northbound_ride(speed=5.0, start=-200.0, end=200.0):
    """Rad fährt auf der Nord-Süd-Straße (Ost = 0) nach Norden"""
    duration = (end - start) / speed
    return [(seconds, 0.0, start + speed * seconds) for seconds in range(int(duration) + 1)]


def circle(radius, center=(0.0, 0.0), steps=24):
    """Kreis gegen den Uhrzeigersinn (Fahrtrichtung im Kreisverkehr), geschlossen"""
    return [(center[0] + radius * math.cos(2 * math.pi * step / steps), center[1] + radius * math.sin(2 * math.pi * step / steps))
            for step in range(steps + 1)]


class GpxTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.path = os.path.join(self.directory.name, "fahrt.gpx")

    def test_speed_and_heading_come_from_the_track(self):
        write_gpx(self.path, [(seconds, 0.0, 5.0 * seconds) for seconds in range(0, 41, 2)])
        points = gpx.load_gpx(self.path)
        self.assertEqual(len(points), 21)
        track = gpx.to_local_track(points, LocalFrame(points[0][1], points[0][2]))
        samples = gpx.ego_samples(track, 0.2)
        self.assertEqual(len(samples), 201)
        position, speed, heading = samples[100]
        self.assertAlmostEqual(position[1], 100.0, delta=0.3)
        self.assertAlmostEqual(speed, 5.0, delta=0.1)
        self.assertAlmostEqual(angle_difference(heading, 0.0), 0.0, delta=1.0)

    def test_recording_pause_becomes_a_standstill(self):
        # 20 m fahren, 40 s Pause (Gerät zeichnet nichts auf), dann weiter
        write_gpx(self.path, [(0, 0, 0), (2, 0, 10), (4, 0, 20), (44, 0, 25), (46, 0, 35), (48, 0, 45)])
        points = gpx.load_gpx(self.path)
        track = gpx.to_local_track(points, LocalFrame(points[0][1], points[0][2]))
        samples = gpx.ego_samples(track, 0.2)
        standing = samples[int(20 / 0.2)]
        self.assertAlmostEqual(standing[0][1], 20.0, delta=0.3)
        self.assertEqual(standing[1], 0.0)
        # Kurs bleibt im Stand erhalten
        self.assertAlmostEqual(angle_difference(standing[2], 0.0), 0.0, delta=1.0)
        self.assertGreater(samples[int(45 / 0.2)][1], 3.0)

    def test_section_by_coordinates_and_seconds(self):
        write_gpx(self.path, northbound_ride())
        points = gpx.load_gpx(self.path)
        section = gpx.cut_section(points, start_near=geo(0, -50), end_near=geo(0, 50))
        self.assertEqual(section[0][0], 0.0)
        self.assertAlmostEqual(section[-1][0], 20.0, delta=0.01)
        self.assertEqual(len(gpx.cut_section(points, start=10, end=20)), 11)
        with self.assertRaises(gpx.GpxError):
            gpx.cut_section(points, start=79.5, end=79.9)

    def test_rejects_broken_files(self):
        for content in (b"kein xml", b"<gpx></gpx>", b'<gpx><trk><trkseg><trkpt lat="91" lon="7"><time>2026-10-01T10:00:00Z</time></trkpt>'
                        b'<trkpt lat="51" lon="7"><time>2026-10-01T10:00:02Z</time></trkpt></trkseg></trk></gpx>',
                        b'<!DOCTYPE gpx [<!ENTITY a "aaaa">]><gpx></gpx>'):
            with open(self.path, "wb") as output:
                output.write(content)
            with self.assertRaises(gpx.GpxError, msg=content[:30]):
                gpx.load_gpx(self.path)

    def test_yaw_rate_sign_follows_etsi(self):
        # Rechtskurve: Kurs wächst, Drehrate negativ
        self.assertEqual(gpx.yaw_rates([0.0, 2.0, 4.0], 0.2), [0.0, -10.0, -10.0])
        self.assertEqual(gpx.yaw_rates([2.0, 358.0], 0.2), [0.0, 20.0])


class RoadGraphTest(unittest.TestCase):
    def test_routes_through_junction_without_shared_point(self):
        # Die Hauptstraße hat an der Einmündung keinen eigenen Punkt (für die Anzeige vereinfacht)
        lines = [(1, 0, [(0.0, -100.0), (0.0, 100.0)]), (2, 0, [(-80.0, 0.0), (0.0, 0.0)])]
        points, oneway = RoadGraph(lines, 2, [(-60.0, 1.0), (1.0, 70.0)]).route()
        self.assertEqual(points[0], (-60.0, 0.0))
        self.assertIn((0.0, 0.0), points)
        self.assertEqual(points[-1], (0.0, 70.0))
        self.assertFalse(any(oneway))

    def test_side_road_ending_slightly_beside_the_main_road_still_connects(self):
        # Wie in der vereinfachten Karte: Das Ende der Seitenstraße liegt 2 m neben der Linie der Hauptstraße
        lines = [(1, 0, [(0.0, -100.0), (0.0, 100.0)]), (2, 0, [(-80.0, 0.0), (-2.0, 0.0)])]
        points, _oneway = RoadGraph(lines, 2, [(-60.0, 0.0), (0.0, 70.0)]).route()
        self.assertEqual(points[-1], (0.0, 70.0))
        self.assertLess(sum(distance(a, b) for a, b in zip(points, points[1:])), 135.0)
        # 6 m daneben ist keine Einmündung mehr
        apart = [(1, 0, [(0.0, -100.0), (0.0, 100.0)]), (2, 0, [(-80.0, 0.0), (-6.0, 0.0)])]
        with self.assertRaises(RouteError):
            RoadGraph(apart, 2, [(-60.0, 0.0), (0.0, 70.0)]).route()

    def test_crossing_roads_connect_only_on_the_same_level(self):
        bridge_flags = roadmap.road_flags({"highway": "residential", "bridge": "yes"})
        waypoints = [(-60.0, 0.0), (0.0, 70.0)]
        level = [(1, 0, [(0.0, -100.0), (0.0, 100.0)]), (2, 0, [(-80.0, 0.0), (80.0, 0.0)])]
        self.assertEqual(len(RoadGraph(level, 2, waypoints).route()[0]), 3)
        bridge = [(1, 0, [(0.0, -100.0), (0.0, 100.0)]), (2, bridge_flags, [(-80.0, 0.0), (80.0, 0.0)])]
        with self.assertRaises(RouteError):
            RoadGraph(bridge, 2, waypoints).route()

    def test_respects_one_way_streets(self):
        oneway_north = roadmap.FLAG_ONEWAY_FORWARD
        lines = [(1, oneway_north, [(0.0, -100.0), (0.0, 100.0)])]
        _points, oneway = RoadGraph(lines, 2, [(0.0, -50.0), (0.0, 50.0)]).route()
        self.assertTrue(all(oneway))
        with self.assertRaises(RouteError):
            RoadGraph(lines, 2, [(0.0, 50.0), (0.0, -50.0)]).route()

    def test_roundabout_is_driven_in_its_direction(self):
        ring = circle(15.0)
        lines = [(1, roadmap.FLAG_ONEWAY_FORWARD, ring),
                 (1, 0, [(15.0, 0.0), (100.0, 0.0)]),      # Arm Ost
                 (1, 0, [(-15.0, 0.0), (-100.0, 0.0)])]    # Arm West
        # Von Osten nach Westen: gegen den Uhrzeigersinn über Norden, nicht über Süden
        points, _oneway = RoadGraph(lines, 2, [(80.0, 0.0), (-80.0, 0.0)]).route()
        self.assertTrue(any(point[1] > 10.0 for point in points))
        self.assertFalse(any(point[1] < -5.0 for point in points))

    def test_cars_do_not_use_cycleways_and_stops_must_be_near_a_road(self):
        lines = [(1, 0, [(0.0, -100.0), (0.0, 100.0)]), (3, 0, [(0.0, 0.0), (90.0, 0.0)])]
        with self.assertRaises(RouteError):
            RoadGraph(lines, 2, [(0.0, -50.0), (80.0, 0.0)]).route()
        self.assertEqual(RoadGraph(lines, 3, [(0.0, -50.0), (80.0, 0.0)]).route()[0][-1], (80.0, 0.0))


class VehicleTest(unittest.TestCase):
    def setUp(self):
        # Rad fährt mit 5 m/s nach Norden und ist bei t = 40 s im Ursprung
        self.ego_track = [(float(seconds), (0.0, -200.0 + 5.0 * seconds)) for seconds in range(81)]
        # Auto kommt von Westen und kreuzt im Ursprung
        self.path = vehicle.build_path([(-150.0, 0.0), (100.0, 0.0)])

    def test_meet_trigger_brings_both_to_the_crossing_together(self):
        start, samples, report = vehicle.plan(self.path, 10.0, self.ego_track, {"meet": 0}, False)
        self.assertAlmostEqual(report["ego_at_crossing"], 40.0, delta=0.2)
        self.assertAlmostEqual(report["vehicle_at_crossing"], 40.0, delta=0.3)
        self.assertAlmostEqual(start, 25.0, delta=0.3)
        self.assertFalse(report["stopped"])
        # Unterwegs konstant schnell, Kurs Ost
        middle = samples[len(samples) // 2]
        self.assertAlmostEqual(middle[2], 10.0, delta=0.01)
        self.assertAlmostEqual(angle_difference(middle[1], 90.0), 0.0, delta=0.5)

    def test_yielding_car_stops_before_the_bike_and_goes_on_afterwards(self):
        # Das Auto wäre 4 s vor dem Rad an der Kreuzungsstelle
        _start, samples, report = vehicle.plan(self.path, 10.0, self.ego_track, {"meet": -4}, True)
        self.assertTrue(report["stopped"])
        # Erst nachdem das Rad durch ist
        self.assertGreater(report["vehicle_at_crossing"], report["ego_at_crossing"] + 1.5)
        stopped = [sample for sample in samples if sample[2] == 0.0]
        # Hält 4 m vor der Kreuzungsstelle, nicht darauf
        self.assertAlmostEqual(stopped[0][0][0], -4.0, delta=0.3)
        # Beim Bremsen meldet es das Bremspedal und eine negative Beschleunigung in üblicher Größe
        braking = [sample for sample in samples if sample[5]]
        self.assertTrue(braking)
        self.assertTrue(all(-4.5 <= sample[3] < 0.0 for sample in braking))
        self.assertAlmostEqual(samples[-1][2], 10.0, delta=0.5)

    def test_yielding_car_arriving_with_the_bike_only_slows_down(self):
        # Gleichzeitig mit dem Rad: Bis das Auto fast steht, ist das Rad durch – es rollt weiter
        _start, samples, report = vehicle.plan(self.path, 10.0, self.ego_track, {"meet": 0}, True)
        self.assertFalse(report["stopped"])
        self.assertLess(report["slowest_before_crossing"], 2.0)
        self.assertGreater(report["vehicle_at_crossing"], report["ego_at_crossing"] + 1.5)
        self.assertTrue(any(sample[5] for sample in samples))

    def test_car_starting_from_standstill_still_meets_the_bike(self):
        start, samples, report = vehicle.plan(self.path, 10.0, self.ego_track, {"meet": 0}, False,
                                              from_standstill=True, acceleration=2.5)
        # Fährt aus dem Stand an: 4 s bis 10 m/s (20 m), dann 130 m mit 10 m/s – also 17 s vor dem Treffen los
        self.assertAlmostEqual(start, 40.0 - 17.0, delta=0.3)
        self.assertEqual(samples[0][2], 0.0)
        self.assertAlmostEqual(samples[10][2], 2.5, delta=0.3)
        self.assertTrue(samples[10][6])     # Gaspedal
        self.assertAlmostEqual(report["vehicle_at_crossing"], 40.0, delta=0.3)
        self.assertFalse(report["stopped"])
        # Das Anfahren zählt nicht als "bremst vorher"
        self.assertAlmostEqual(report["slowest_before_crossing"], 10.0, delta=3.0)
        # 4,6 m lang: eine knappe halbe Sekunde nach der Front ist auch das Heck durch
        self.assertAlmostEqual(report["cleared_crossing"], 40.5, delta=0.3)

    def test_distance_and_time_triggers(self):
        start, _samples, _report = vehicle.plan(self.path, 10.0, self.ego_track, {"ego_distance": 180.0}, False)
        # Luftlinie Rad–Startpunkt (-150|0) unterschreitet 180 m, wenn das Rad bei etwa Nord = -99,5 ist
        self.assertAlmostEqual(start, 21.0, delta=1.0)
        self.assertEqual(vehicle.plan(self.path, 10.0, self.ego_track, {"time": 12}, False)[0], 12.0)
        with self.assertRaises(vehicle.VehicleError):
            vehicle.plan(self.path, 10.0, self.ego_track, {"ego_distance": 10.0}, False)

    def test_meet_needs_crossing_paths_and_reports_impossible_start(self):
        parallel = vehicle.build_path([(30.0, -150.0), (30.0, 100.0)])
        with self.assertRaises(vehicle.VehicleError):
            vehicle.plan(parallel, 10.0, self.ego_track, {"meet": 0}, False)
        # Das Auto bräuchte 150 s bis zur Kreuzung, das Rad ist nach 40 s dort
        _start, _samples, report = vehicle.plan(self.path, 1.0, self.ego_track, {"meet": 0}, False)
        self.assertIn("start_clamped", report)

    def test_slows_down_in_curves_and_reports_yaw_rate(self):
        # Rechtskurve: erst nach Osten, dann nach Süden
        path = vehicle.build_path([(-100.0, 0.0), (0.0, 0.0), (0.0, -100.0)])
        _start, samples, _report = vehicle.plan(path, 14.0, [(0.0, (500.0, 500.0)), (1.0, (500.0, 501.0))], {"time": 0}, False)
        slowest = min(samples, key=lambda sample: sample[2])
        self.assertLess(slowest[2], 8.0)
        self.assertLess(distance(slowest[0], (0.0, 0.0)), 6.0)
        # Rechtskurve = negative Drehrate (ETSI), und nie schneller als es die Querbeschleunigung erlaubt
        turning = [sample for sample in samples if abs(sample[4]) > 5.0]
        self.assertTrue(turning)
        self.assertTrue(all(sample[4] < 0.0 for sample in turning))
        for sample in turning:
            self.assertLessEqual(sample[2] * math.radians(abs(sample[4])), vehicle.LATERAL_ACCELERATION * 1.6)

    def test_drives_on_the_right_of_two_way_roads_only(self):
        two_way = vehicle.build_path([(0.0, -50.0), (0.0, 50.0)], [False, False])
        self.assertAlmostEqual(two_way[len(two_way) // 2][0], vehicle.LANE_OFFSET_METERS, delta=0.01)
        one_way = vehicle.build_path([(0.0, -50.0), (0.0, 50.0)], [True, True])
        self.assertAlmostEqual(one_way[len(one_way) // 2][0], 0.0, delta=0.01)


class ScenarioTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.map = os.path.join(self.directory.name, "karte.cbrm")
        write_gpx(os.path.join(self.directory.name, "fahrt.gpx"), northbound_ride())

    def write_scenario(self, text):
        path = os.path.join(self.directory.name, "szenario.yml")
        with open(path, "w", encoding="utf-8") as output:
            output.write(text)
        return path

    def test_roundabout_with_yielding_car(self):
        """
        Kreisverkehr 60 m östlich der Radstrecke; der Radweg kreuzt dessen westlichen Arm. Das Auto kommt
        aus dem Kreisverkehr auf diesen Arm und lässt das Rad am Überweg durch.
        """
        center = (60.0, 0.0)
        write_map(self.map, [
            (1, {"highway": "tertiary", "junction": "roundabout"}, circle(15.0, center)),
            (1, {"highway": "tertiary"}, [(45.0, 0.0), (-120.0, 0.0)]),      # Arm West, kreuzt die Radstrecke bei Ost = 0
            (1, {"highway": "tertiary"}, [(75.0, 0.0), (200.0, 0.0)]),       # Arm Ost
            (3, {"highway": "cycleway"}, [(0.0, -200.0), (0.0, 200.0)]),
        ])
        east, ring, west = geo(180.0, 0.0), geo(60.0, 15.0), geo(-100.0, 0.0)
        path = self.write_scenario(f"""
name: Kreisverkehr mit Radüberweg
track: fahrt.gpx
vehicles:
  - type: car
    route: [[{east[0]}, {east[1]}], [{ring[0]}, {ring[1]}], [{west[0]}, {west[1]}]]
    speed: 40
    trigger: {{meet: -4}}
    yield_to_ego: true
""")
        timeline, reports, _lights = scenario.compile_scenario(path, self.map)
        self.assertEqual(timeline["version"], 1)
        self.assertEqual(len(timeline["ego"]["samples"]), 401)
        report = reports[0]
        self.assertTrue(report["stopped"])
        self.assertGreater(report["vehicle_at_crossing"], report["ego_at_crossing"])

        car = timeline["vehicles"][0]
        self.assertEqual(car["stationType"], 5)
        local = [FRAME.to_local(sample[0], sample[1]) for sample in car["samples"]]
        # Durch den Kreisverkehr über Norden (gegen den Uhrzeigersinn) und dabei langsam
        in_ring = [(point, sample) for point, sample in zip(local, car["samples"]) if distance(point, center) < 17.0]
        self.assertTrue(in_ring)
        self.assertTrue(all(point[1] > -3.0 for point, _sample in in_ring))
        self.assertLess(max(sample[3] for _point, sample in in_ring), 7.0)
        # Linkskurve im Kreisverkehr = positive Drehrate
        self.assertGreater(max(sample[5] for _point, sample in in_ring), 10.0)
        # Blinkt rechts vor der Ausfahrt (hier: Ring bis zum Arm West), vorher nicht
        self.assertTrue(reports[0]["indicates"])
        blinking = [index for index, sample in enumerate(car["samples"]) if sample[8] == 2]
        self.assertTrue(blinking)
        self.assertEqual(car["samples"][0][8], 0)
        first, last = local[blinking[0]], local[blinking[-1]]
        self.assertLess(distance(first, center), 17.0)           # beginnt noch im Ring
        self.assertGreater(first[1], 5.0)                        # … auf dessen Nordseite, kurz vor dem Arm West
        self.assertLess(last[0], 45.0 + 2.0)                     # endet kurz hinter der Ausfahrt
        self.assertGreater(last[0], 45.0 - 18.0)
        # Hält östlich der Radstrecke, also vor dem Überweg
        halted = [point for point, sample in zip(local, car["samples"]) if sample[3] == 0.0]
        self.assertTrue(all(2.0 < point[0] < 8.0 for point in halted))
        # Solange das Rad den Überweg nicht passiert hat, bleibt das Auto östlich davon
        ego_interval = timeline["ego"]["interval"]
        for index, point in enumerate(local):
            time = car["start"] + index * car["interval"]
            if time < report["ego_at_crossing"]:
                self.assertGreater(point[0], 2.0)
        self.assertGreater(len(car["samples"]) * car["interval"], 10.0)
        self.assertAlmostEqual(ego_interval, 0.2)

    def test_ride_from_map_route_instead_of_gpx(self):
        """Ohne Aufzeichnung: Das Rad folgt dem Radweg der Karte, ein Auto kommt aus einer Ausfahrt"""
        write_map(self.map, [
            (1, {"highway": "tertiary"}, [(0.0, -200.0), (0.0, 200.0)]),
            (3, {"highway": "cycleway", "oneway": "yes"}, [(6.0, -200.0), (6.0, 0.0), (60.0, 60.0)]),
        ])
        start, end = geo(6.0, -150.0), geo(50.0, 49.0)
        car_from, car_to = geo(40.0, -60.0), geo(-10.0, -60.0)
        path = self.write_scenario(f"""
name: Ausfahrt über den Radweg
track:
  route: [[{start[0]}, {start[1]}], [{end[0]}, {end[1]}]]
  speed: 18
vehicles:
  - route: [[{car_from[0]}, {car_from[1]}], [{car_to[0]}, {car_to[1]}]]
    speed: 25
    follow_roads: false
""")
        timeline, reports, _lights = scenario.compile_scenario(path, self.map)
        frame = LocalFrame(*start)
        ego = [(frame.to_local(sample[0], sample[1]), sample[2], sample[3]) for sample in timeline["ego"]["samples"]]
        # Auf dem Radweg (Einbahn: auf der Linie), 5 m/s, erst nach Norden, hinter dem Knick nach Nordosten
        self.assertAlmostEqual(ego[0][0][0], 0.0, delta=0.2)
        self.assertAlmostEqual(ego[25][1], 5.0, delta=0.05)
        self.assertAlmostEqual(angle_difference(ego[25][2], 0.0), 0.0, delta=1.0)
        self.assertAlmostEqual(angle_difference(ego[-5][2], 42.0), 0.0, delta=3.0)
        self.assertAlmostEqual(timeline["duration"], (150.0 + math.hypot(44.0, 49.0)) / 5.0, delta=3.0)
        # Das Auto trifft das Rad an der Ausfahrt (90 m nach dem Start des Rads)
        self.assertAlmostEqual(reports[0]["ego_at_crossing"], 18.0, delta=0.5)
        self.assertAlmostEqual(reports[0]["vehicle_at_crossing"], reports[0]["ego_at_crossing"], delta=0.3)

        with self.assertRaises(scenario.ScenarioError):
            scenario.compile_scenario(path)   # ohne Karte
        for broken in ("track: {route: [[51.0, 7.0]]}", "track: {route: [[51.0, 7.0], [51.0, 7.001]], speed: 300}",
                       "track: {route: [[51.0, 7.0], [51.0, 7.001]]}\nsection: {start: 5}"):
            with self.assertRaises(scenario.ScenarioError, msg=broken):
                scenario.compile_scenario(self.write_scenario("name: X\n" + broken), self.map)

    def test_ego_brakes_hard_waits_and_continues_later(self):
        # 5 m/s nach Norden, 40 s lang
        ego = [((0.0, 5.0 * 0.2 * index), 5.0, 0.0) for index in range(201)]
        warped, report = scenario.apply_ego_reaction(ego, brake_time=10.0, release_time=14.0, deceleration=5.0)
        self.assertEqual(report["brake"], 10.0)
        self.assertAlmostEqual(report["stopped"], 10.8, delta=0.25)
        self.assertAlmostEqual(report["resumed"], 14.0, delta=0.25)
        # Bis zur Bremsung unverändert
        self.assertEqual(warped[:50], ego[:50])
        # Steht nach rund 2,5 m Bremsweg und bleibt dort
        standing = [sample for sample in warped if sample[1] == 0.0]
        self.assertGreater(len(standing), 12)
        self.assertAlmostEqual(standing[0][0][1], 50.0 + 2.0, delta=1.0)
        self.assertEqual(len({sample[0] for sample in standing}), 1)
        # Fährt mit 1,2 m/s² wieder an, nie rückwärts, und setzt die Fahrt auf demselben Weg fort
        norths = [sample[0][1] for sample in warped]
        self.assertEqual(norths, sorted(norths))
        self.assertAlmostEqual(warped[-1][0][1], ego[-1][0][1], delta=1.1)
        self.assertEqual(warped[-1][1], 5.0)
        # Verlorene Zeit: Bremsen, Warten und Anfahren zusammen etwa 6 s
        self.assertAlmostEqual(report["delay"], 6.0, delta=1.0)
        self.assertAlmostEqual((len(warped) - len(ego)) * 0.2, report["delay"], delta=0.5)

    def test_parked_car_pulls_out_and_the_bike_reacts(self):
        west, east = geo(-25.0, 0.0), geo(20.0, 0.0)
        later_west, later_east = geo(-100.0, 100.0), geo(100.0, 100.0)
        path = self.write_scenario(f"""
name: Ausfahrt
track: fahrt.gpx
vehicles:
  - name: Auto aus der Ausfahrt
    route: [[{west[0]}, {west[1]}], [{east[0]}, {east[1]}]]
    speed: 25
    follow_roads: false
    from_standstill: true
    acceleration: 2.5
    ego_reaction: {{after: 1.0, deceleration: 5}}
  - name: Späteres Auto
    route: [[{later_west[0]}, {later_west[1]}], [{later_east[0]}, {later_east[1]}]]
    speed: 36
    follow_roads: false
""")
        timeline, reports, _lights = scenario.compile_scenario(path)
        first, second = timeline["vehicles"]
        # Steht von Beginn an sichtbar am Startpunkt und fährt erst kurz vor dem Rad los
        self.assertEqual(first["start"], 0.0)
        self.assertEqual(first["samples"][0][3], 0.0)
        self.assertEqual(first["samples"][0][:2], first["samples"][50][:2])
        self.assertGreater(reports[0]["moves_at"], 30.0)
        self.assertLess(reports[0]["moves_at"], 40.0)

        reaction = reports[0]["ego_reaction"]
        self.assertAlmostEqual(reaction["brake"], reports[0]["moves_at"] + 1.0, delta=0.11)
        self.assertGreater(reaction["delay"], 2.0)
        # Das Rad steht, während das Auto vor ihm durchfährt: es kommt nie näher als einige Meter
        ego = timeline["ego"]["samples"]
        self.assertTrue(any(sample[2] == 0.0 for sample in ego))
        closest = min(
            distance(FRAME.to_local(sample[0], sample[1]), FRAME.to_local(*ego[min(int(index * 0.1 / 0.2), len(ego) - 1)][:2]))
            for index, sample in enumerate(first["samples"]) if sample[3] > 0.0)
        self.assertGreater(closest, 3.0)
        # Die Fahrt dauert um die verlorene Zeit länger, und das spätere Auto trifft das verspätete Rad
        self.assertAlmostEqual(timeline["duration"], 80.0 + reaction["delay"], delta=0.5)
        self.assertAlmostEqual(reports[1]["ego_at_crossing"], 60.0 + reaction["delay"], delta=0.6)
        self.assertAlmostEqual(reports[1]["vehicle_at_crossing"], reports[1]["ego_at_crossing"], delta=0.3)

        for broken in ("    yield_to_ego: true\n    ego_reaction: {after: 1}", "    ego_reaction: {after: -1}",
                       "    ego_reaction: {pause: 3}", "    from_standstill: vielleicht", "    acceleration: 50"):
            text = (f"name: X\ntrack: fahrt.gpx\nvehicles:\n  - route: [[{west[0]}, {west[1]}], [{east[0]}, {east[1]}]]\n"
                    f"    follow_roads: false\n{broken}\n")
            with self.assertRaises(scenario.ScenarioError, msg=broken):
                scenario.compile_scenario(self.write_scenario(text))

    def test_indicators_can_be_switched_off(self):
        center = (60.0, 0.0)
        write_map(self.map, [
            (1, {"highway": "tertiary", "junction": "roundabout"}, circle(15.0, center)),
            (1, {"highway": "tertiary"}, [(45.0, 0.0), (-120.0, 0.0)]),
            (1, {"highway": "tertiary"}, [(75.0, 0.0), (200.0, 0.0)]),
        ])
        east, ring, west = geo(180.0, 0.0), geo(60.0, 15.0), geo(-100.0, 0.0)
        path = self.write_scenario(f"""
name: Ohne Blinker
track: fahrt.gpx
vehicles:
  - route: [[{east[0]}, {east[1]}], [{ring[0]}, {ring[1]}], [{west[0]}, {west[1]}]]
    speed: 40
    indicators: false
""")
        timeline, reports, _lights = scenario.compile_scenario(path, self.map)
        self.assertFalse(reports[0]["indicates"])
        self.assertTrue(all(sample[8] == 0 for sample in timeline["vehicles"][0]["samples"]))
        with self.assertRaises(scenario.ScenarioError):
            scenario.compile_scenario(self.write_scenario(
                "name: X\ntrack: fahrt.gpx\nvehicles:\n  - route: [[51.0, 7.0], [51.0, 7.001]]\n    follow_roads: false\n    indicators: vielleicht\n"))

    def test_straight_route_without_map(self):
        west, east = geo(-150.0, 0.0), geo(100.0, 0.0)
        path = self.write_scenario(f"""
name: Querverkehr
track: fahrt.gpx
section: {{start: 10, end: 70}}
vehicles:
  - type: truck
    route: [[{west[0]}, {west[1]}], [{east[0]}, {east[1]}]]
    speed: 36
    follow_roads: false
""")
        timeline, reports, _lights = scenario.compile_scenario(path)
        self.assertEqual(timeline["duration"], 60.0)
        self.assertEqual(timeline["vehicles"][0]["stationType"], 8)
        # Rad ist 30 s nach Abschnittsbeginn an der Kreuzung, der Lkw gleichzeitig
        self.assertAlmostEqual(reports[0]["vehicle_at_crossing"], 30.0, delta=0.4)

    def test_traffic_light_shows_wanted_state_when_the_bike_arrives(self):
        stop_line = geo(0.0, 100.0)
        path = self.write_scenario(f"""
name: Rote Ampel
track: fahrt.gpx
traffic_lights:
  - name: Kreuzung Nord
    position: [{stop_line[0]}, {stop_line[1]}]
    cycle: {{green: 20, amber: 3, red: 30, red_amber: 1}}
    at_arrival: {{state: red, remaining: 8}}
    maneuvers: [straight, right]
""")
        timeline, _reports, lights = scenario.compile_scenario(path)
        light = timeline["trafficLights"][0]
        # Das Rad (5 m/s ab Nord = -200) ist nach 60 s an der Haltlinie
        self.assertAlmostEqual(lights[0]["arrival"], 60.0, delta=0.5)
        self.assertEqual((lights[0]["state"], lights[0]["remaining"]), ("red", 8.0))
        self.assertEqual(light["cycle"], [["green", 20.0], ["amber", 3.0], ["red", 30.0], ["red-amber", 1.0]])
        self.assertEqual(light["countdown"], "exact")
        self.assertEqual(light["maneuvers"], ["straight", "right"])
        # Ohne Angabe gilt der Kurs des Rads an der Haltlinie
        self.assertAlmostEqual(angle_difference(light["heading"], 0.0), 0.0, delta=1.0)
        self.assertEqual((light["stationId"], light["intersectionId"]), (910001, 1))
        # 8 s nach der Ankunft springt sie auf Rot-Gelb, eine Sekunde später auf Grün
        self.assertEqual(scenario.light_state(light["cycle"], light["offset"], lights[0]["arrival"] + 8.5)[0], "red-amber")
        self.assertEqual(scenario.light_state(light["cycle"], light["offset"], lights[0]["arrival"] + 9.5)[0], "green")

    def test_traffic_light_with_fixed_offset_and_validation(self):
        stop_line, far_away = geo(0.0, 100.0), geo(500.0, 100.0)
        base = "name: X\ntrack: fahrt.gpx\ntraffic_lights:\n  - position: [{0}, {1}]\n    cycle: {{green: 10, red: 10}}\n"
        timeline, _reports, lights = scenario.compile_scenario(self.write_scenario(
            base.format(*stop_line) + "    offset: 5\n    heading: 350\n    countdown: minimum\n"))
        light = timeline["trafficLights"][0]
        self.assertEqual((light["offset"], light["heading"], light["countdown"]), (5.0, 350.0, "minimum"))
        # Bei t = 60 s: Stelle 65 im 20-s-Umlauf = Sekunde 5 von Grün
        self.assertEqual((lights[0]["state"], lights[0]["remaining"]), ("green", 5.0))

        for broken in (base.format(*far_away),
                       base.format(*stop_line) + "    offset: 5\n    at_arrival: {state: red}\n",
                       base.format(*stop_line) + "    at_arrival: {state: amber, remaining: 1}\n",
                       base.format(*stop_line) + "    at_arrival: {state: red, remaining: 99}\n",
                       base.format(*stop_line) + "    countdown: gefühlt\n",
                       base.format(*stop_line) + "    maneuvers: [rückwärts]\n",
                       "name: X\ntrack: fahrt.gpx\ntraffic_lights:\n  - position: [51.0, 7.0]\n    cycle: {green: 10}\n"):
            with self.assertRaises(scenario.ScenarioError, msg=broken[-60:]):
                scenario.compile_scenario(self.write_scenario(broken))

    def test_command_line_writes_timeline_and_reports_errors(self):
        west, east = geo(-150.0, 0.0), geo(100.0, 0.0)
        path = self.write_scenario(f"""
name: Querverkehr
track: fahrt.gpx
vehicles:
  - route: [[{west[0]}, {west[1]}], [{east[0]}, {east[1]}]]
    follow_roads: false
""")
        output = os.path.join(self.directory.name, "zeitleiste.json")
        self.assertEqual(compile_scenario.main([path, output]), 0)
        with open(output, encoding="utf-8") as source:
            self.assertEqual(json.load(source)["name"], "Querverkehr")
        self.assertEqual(compile_scenario.main([os.path.join(self.directory.name, "fehlt.yml"), output]), 1)

    def test_rejects_invalid_scenarios(self):
        point = geo(0.0, 0.0)
        valid_vehicle = f"- route: [[{point[0]}, {point[1]}], [{point[0]}, {point[1] + 0.001}]]\n    follow_roads: false"
        for text in (
                "- nur eine Liste",
                "name: X\ntrack: ../../etc/passwd.gpx",
                "name: X\ntrack: /tmp/fahrt.gpx",
                "name: X\ntrack: fahrt.txt",
                "track: fahrt.gpx",
                f"name: X\ntrack: fahrt.gpx\nvehicles:\n  {valid_vehicle}\n    type: panzer",
                f"name: X\ntrack: fahrt.gpx\nvehicles:\n  {valid_vehicle}\n    speed: 900",
                f"name: X\ntrack: fahrt.gpx\nvehicles:\n  {valid_vehicle}\n    trigger: {{meet: 0, time: 3}}",
                f"name: X\ntrack: fahrt.gpx\nvehicles:\n  {valid_vehicle}\n    yield_to_ego: vielleicht",
                "name: X\ntrack: fahrt.gpx\nvehicles:\n  - route: [[51.0, 7.0]]",
                "name: X\ntrack: fahrt.gpx\nvehicles:\n  - route: [[151.0, 7.0], [51.0, 7.0]]",
                "name: X\ntrack: fahrt.gpx\nvehicles:\n  - route: [[51.0, 7.0], [51.0, 7.001]]",   # follow_roads ohne Karte
                "name: [oops"):
            with self.assertRaises(scenario.ScenarioError, msg=text):
                scenario.compile_scenario(self.write_scenario(text))


if __name__ == "__main__":
    unittest.main()
