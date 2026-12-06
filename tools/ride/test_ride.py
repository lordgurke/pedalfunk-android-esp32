# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

import gzip
import json
import os
import tempfile
import unittest

import ride

NANOS = 1_000_000_000


def line(kind, seconds, *fields):
    return ",".join([kind, str(int(1000 * NANOS + seconds * NANOS)), *(str(field) for field in fields)])


def recording(extra=(), fixes=30):
    """Fahrt nach Norden mit 5 m/s, Smartphone flach (Schwerkraft entlang z), ab Sekunde 10 eine Linkskurve"""
    lines = [ride.HEADER, f"H,1700000000000,{1000 * NANOS},Test Phone,0.1.0"]
    for second in range(fixes):
        lines.append(line("V", second, 0, 0, 9.81))
        turning = 10 <= second < 15
        for tenth in range(10):
            lines.append(line("R", second + tenth / 10, 0, 0, 0.3 if turning else 0.0))
            lines.append(line("A", second + tenth / 10, 0, 0, 9.81))
        latitude = 51.0 + second * 5.0 / 111195.0
        lines.append(line("G", second, "%.7f" % latitude, "7.0000000", "5.00", "0.0", "4.0", "0.3", "5.0", "150.0"))
        lines.append(line("F", second, "0.0", 1 if second >= 2 else 0, "17.2" if turning else "0.0", "left" if turning else "none"))
    lines.extend(extra)
    return lines


class RideTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)

    def write(self, lines, name="ride.csv.gz"):
        path = os.path.join(self.directory.name, name)
        with gzip.open(path, "wt", encoding="utf-8") as stream:
            stream.write("\n".join(lines) + "\n")
        return path

    def answers(self, rows, header="matched,kind,layer,layerAmbiguous,roundabout,distance,cycleTrack,separateCycleway"):
        path = os.path.join(self.directory.name, "map.csv")
        with open(path, "w", encoding="utf-8") as stream:
            stream.write(header + "\n")
            stream.write("\n".join(rows) + "\n")
        return path

    def test_reads_recording(self):
        recorded = ride.read_ride(self.write(recording([line("M", 5.2, ride.MARK_CYCLE_TRACK), line("T", 10.5, "left")])))
        self.assertEqual(len(recorded.fixes), 30)
        self.assertEqual(recorded.device, "Test Phone")
        self.assertAlmostEqual(recorded.fixes[3].time, 3.0)
        self.assertEqual(recorded.fixes[12].app_turn, "left")
        self.assertFalse(recorded.fixes[0].heading_trusted)
        self.assertEqual(recorded.counts, {"R": 300, "A": 300, "V": 30})
        self.assertEqual(recorded.markers, [(5.2, ride.MARK_CYCLE_TRACK)])
        self.assertEqual(recorded.turns, [(10.5, "left")])
        # Drehrate aus Gyroskop und Schwerkraft: 0,3 rad/s um die Hochachse
        during = [rate for time, rate in recorded.yaw_rates if 10 <= time < 15]
        self.assertAlmostEqual(during[0], 17.19, places=1)
        self.assertEqual(recorded.skipped, 0)
        self.assertFalse(recorded.truncated)

    def test_tolerates_garbage_and_truncation(self):
        lines = recording(fixes=5) + ["G,abc,1,2", "X,1,2", "G,2000000000000,95.0,7.0,5,0,4,,,", "Z" * 500, line("M", 2, "note")]
        recorded = ride.read_ride(self.write(lines))
        self.assertEqual(len(recorded.fixes), 5)
        self.assertEqual(recorded.skipped, 4)
        self.assertEqual(recorded.markers, [(2.0, "note")])

        # Abgeschnittene gzip-Datei: Der lesbare Anfang zählt
        path = self.write(recording(fixes=20), "cut.csv.gz")
        with open(path, "rb") as stream:
            data = stream.read()
        with open(path, "wb") as stream:
            stream.write(data[: len(data) * 2 // 3])
        cut = ride.read_ride(path)
        self.assertTrue(cut.truncated)
        self.assertGreater(len(cut.fixes), 3)

        with self.assertRaises(ride.RideError):
            ride.read_ride(self.write(["irgendwas", "G,1,2,3"], "other.csv.gz"))

    def test_positions_and_answers(self):
        recorded = ride.read_ride(self.write(recording(fixes=3)))
        # Kurs: erst der GNSS-Kurs, dann der fusionierte
        self.assertEqual(ride.positions(recorded)[0], "51.0000000,7.0000000,0.0")
        recorded.fixes[1].bearing = None
        recorded.fixes[1].heading_trusted = False
        self.assertEqual(ride.positions(recorded)[1][-1], ",")
        answers = ride.read_map_answers(self.answers(["1,1,0,0,0,4.9,1,0", ",,,,,,,", "0,0,0,0,0,0.0,0,0"]), 3)
        self.assertTrue(answers[0]["cycleTrack"])
        self.assertIsNone(answers[1])
        self.assertFalse(answers[2]["matched"])
        with self.assertRaises(ride.RideError):
            ride.read_map_answers(self.answers(["1,1,0,0,0,4.9,1,0"]), 3)

    def test_report_compares_markers_with_map(self):
        marks = [line("M", 4.5, ride.MARK_CYCLE_TRACK), line("M", 19.5, ride.MARK_CARRIAGEWAY),
                 line("M", 25.0, ride.MARK_BRIDGE), line("M", 27.0, ride.MARK_NOTE)]
        recorded = ride.read_ride(self.write(recording(marks)))
        rows = []
        for second in range(30):
            # Karte: Radweg von Sekunde 5 bis 19, mit einer Lücke bei 10 bis 12; Brücke bei 24 bis 26
            on_track = 5 <= second < 20 and not 10 <= second <= 12
            rows.append("1,1,%d,0,0,4.0,%d,0" % (1 if 24 <= second <= 26 else 0, on_track))
        answers = ride.read_map_answers(self.answers(rows), 30)
        result = ride.evaluate(recorded, answers)
        self.assertEqual(result["fixes"], 30)
        self.assertAlmostEqual(result["distance"], 145.0, delta=1.0)
        track, road = result["sections"]
        self.assertEqual((track["mark"], track["judged"], track["agreeing"]), (ride.MARK_CYCLE_TRACK, 15, 12))
        self.assertEqual(len(track["disagreements"]), 1)
        self.assertEqual(track["disagreements"][0][:2], (10.0, 12.0))
        self.assertEqual((road["mark"], road["judged"], road["agreeing"]), (ride.MARK_CARRIAGEWAY, 10, 10))
        bridge, note = result["points"]
        self.assertTrue(bridge["confirmed"])
        self.assertEqual(bridge["layers"], [0, 1])
        self.assertNotIn("confirmed", note)

        text = ride.report_text(recorded, result)
        self.assertIn("markiert: Radweg – Karte stimmt an 12 von 15 Standorten zu (80 %)", text)
        self.assertIn("Widerspruch 0:10 bis 0:12", text)
        self.assertIn("markiert: Brücke", text)
        self.assertIn("Karte bestätigt", text)

        table = ride.table(recorded, answers)
        self.assertEqual(len(table), 31)
        self.assertTrue(table[11].endswith(",0,0,cycle-track"))
        self.assertIn(",left,", table[11])

    def test_cycle_lane_counts_as_carriageway(self):
        marks = [line("M", 4.5, ride.MARK_CYCLE_LANE), line("M", 19.5, ride.MARK_CYCLE_TRACK)]
        recorded = ride.read_ride(self.write(recording(marks)))
        # Karte: Radweg erst ab Sekunde 18, also zwei Sekunden vor der Marke
        answers = ride.read_map_answers(self.answers(["1,1,0,0,0,4.0,%d,0" % (second >= 18) for second in range(30)]), 30)
        result = ride.evaluate(recorded, answers)
        lane, track = result["sections"]
        self.assertEqual((lane["mark"], lane["judged"], lane["agreeing"]), (ride.MARK_CYCLE_LANE, 15, 13))
        self.assertEqual(lane["disagreements"][0][:2], (18.0, 19.0))
        self.assertEqual((track["mark"], track["judged"], track["agreeing"]), (ride.MARK_CYCLE_TRACK, 10, 10))
        self.assertIn("markiert: Radstreifen – Karte stimmt an 13 von 15 Standorten zu (87 %)", ride.report_text(recorded, result))
        self.assertTrue(ride.table(recorded, answers)[11].endswith(",0,0,cycle-lane"))

    def test_crossing_way_confirms_bridge_and_underpass(self):
        marks = [line("M", 8.0, ride.MARK_UNDERPASS), line("M", 20.0, ride.MARK_BRIDGE), line("M", 28.0, ride.MARK_UNDERPASS)]
        recorded = ride.read_ride(self.write(recording(marks)))
        # Der eigene Weg bleibt ebenerdig; bei Sekunde 9 quert ein Weg darüber, bei 21 einer darunter
        rows = ["1,3,0,0,0,1.0,1,1,%d,%d" % (second == 9, second == 21) for second in range(30)]
        header = "matched,kind,layer,layerAmbiguous,roundabout,distance,cycleTrack,separateCycleway,layerAbove,layerBelow"
        answers = ride.read_map_answers(self.answers(rows, header), 30)
        under, bridge, unknown = ride.evaluate(recorded, answers)["points"]
        self.assertEqual((under["confirmed"], under["crossing"]), (False, True))
        self.assertEqual((bridge["confirmed"], bridge["crossing"]), (False, True))
        # Ein Weg darunter macht aus der Stelle keine Unterführung
        self.assertEqual((unknown["confirmed"], unknown["crossing"]), (False, False))
        text = ride.report_text(recorded, ride.evaluate(recorded, answers))
        self.assertIn("markiert: Unterführung", text)
        self.assertIn("Karte bestätigt über einen querenden Weg darüber", text)
        self.assertIn("Karte bestätigt über einen querenden Weg darunter", text)
        self.assertIn("Karte kennt dort keine solche Ebene", text)
        self.assertTrue(ride.table(recorded, answers)[10].endswith(",1,0,"))

    def test_layer_span_runs_to_the_next_surface_mark(self):
        marks = [line("M", 4.5, ride.MARK_CARRIAGEWAY), line("M", 10.0, ride.MARK_BRIDGE), line("M", 10.5, ride.MARK_BRIDGE),
                 line("M", 20.0, ride.MARK_CARRIAGEWAY), line("M", 25.0, ride.MARK_UNDERPASS)]
        recorded = ride.read_ride(self.write(recording(marks)))
        # Karte: Brücke von Sekunde 8 bis 17 – zwei Sekunden vor der Marke bis drei vor der End-Marke
        answers = ride.read_map_answers(self.answers(["1,1,%d,0,0,2.0,0,0" % (8 <= second <= 17) for second in range(30)]), 30)
        first, repeated, without_end = ride.evaluate(recorded, answers)["points"]
        self.assertEqual(first["span"], {"end": 20.0, "fixes": 11, "showing": 8, "startOffset": -2.0, "endOffset": -3.0})
        # Die doppelt gedrückte Taste beendet den Abschnitt nicht
        self.assertEqual(repeated["span"]["end"], 20.0)
        self.assertNotIn("span", without_end)
        text = ride.report_text(recorded, ride.evaluate(recorded, answers))
        self.assertIn("    bis 0:20 (10 s): Karte zeigt die Ebene an 8 von 11 Standorten, "
                      "Beginn 2 s vor der Marke, Ende 3 s vor der End-Marke", text)

    def test_timeline_uses_measured_yaw_rate(self):
        recorded = ride.read_ride(self.write(recording()))
        timeline = ride.timeline(recorded, "Test")
        json.dumps(timeline)
        self.assertEqual(timeline["version"], 1)
        samples = timeline["ego"]["samples"]
        self.assertEqual(len(samples), 146)
        self.assertEqual(len(samples[0]), 5)
        # 5 m/s nach Norden, zwischen den Standorten interpoliert
        self.assertAlmostEqual(samples[5][0], 51.0 + 5.0 / 111195.0, places=6)
        self.assertEqual(samples[5][2:4], [5.0, 0.0])
        self.assertAlmostEqual(samples[55][4], 17.2, places=1)
        self.assertEqual(samples[30][4], 0.0)
        with self.assertRaises(ride.RideError):
            ride.timeline(ride.read_ride(self.write(recording(fixes=1), "short.csv.gz")), "X")


if __name__ == "__main__":
    unittest.main()
