#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""Tests für den nachgestellten ESP32, vor allem die eigene Position im Mitschnitt (ohne Hardware, ohne paho)."""
import io
import json
import struct
import tempfile
import unittest
import zlib
from pathlib import Path

from esp_sim import EgoTrack, SimulatedEsp, build_ego_track, parse_arguments
from usb_stream import POSITION_FORMAT, TYPE_POSITION, CaptureWriter, cobs_decode, read_capture

# Zeitleiste wie von tools/scenario: Rad fährt nach Norden, erstes Fahrzeug sendet ab 4 s
TIMELINE = {
    "version": "1",
    "name": "Test",
    "duration": 1.0,
    "ego": {
        "interval": 0.2,
        "samples": [
            [51.9550000, 7.6260000, 5.0, 0.0, 0.0],
            [51.9550090, 7.6260000, 5.1, 1.0, 0.5],
            [51.9550180, 7.6260000, 5.2, 2.0, 1.0],
        ],
    },
    "vehicles": [{"stationId": 1001, "start": 7.5}, {"stationId": 1002, "start": 4.0}],
}


def positions_of(data: bytes):
    """Positionsdatensätze eines Mitschnitts als Feldtupel"""
    found = []
    for _micros, block in read_capture(data):
        for part in block.split(b"\x00"):
            if not part:
                continue
            record = cobs_decode(part)
            if len(record) >= 5 and zlib.crc32(record[:-4]) == struct.unpack("<I", record[-4:])[0] \
                    and record[0] == TYPE_POSITION:
                found.append(struct.unpack_from(POSITION_FORMAT, record[1:-4], 0))
    return found


class Track(unittest.TestCase):
    def test_fixed_position_needs_no_anchor(self):
        track = EgoTrack(fixed=(51.0, 7.0, 0.0, 90.0, 0.0))
        self.assertFalse(track.needs_frame_anchor)
        # Dieselbe Position zu jeder Zeit
        self.assertEqual(track.at(0.0), (51.0, 7.0, 0.0, 90.0, 0.0))
        self.assertEqual(track.at(900.0), (51.0, 7.0, 0.0, 90.0, 0.0))

    def test_timeline_is_sampled_by_interval(self):
        track = EgoTrack(timeline=TIMELINE)
        self.assertTrue(track.needs_frame_anchor)
        # Der frühere Fahrzeugstart bestimmt, wann die erste CAM zu erwarten ist
        self.assertEqual(track.first_send, 4.0)
        self.assertEqual(track.at(0.0)[2], 5.0)
        self.assertEqual(track.at(0.2)[2], 5.1)
        # Dazwischen wird auf die nächste Stützstelle gerundet
        self.assertEqual(track.at(0.31)[2], 5.2)

    def test_timeline_ends_instead_of_repeating(self):
        track = EgoTrack(timeline=TIMELINE)
        self.assertIsNone(track.at(5.0))
        self.assertIsNone(track.at(-1.0))

    def test_traffic_lights_send_from_the_start(self):
        timeline = dict(TIMELINE, trafficLights=[{"stationId": 2001}])
        self.assertEqual(EgoTrack(timeline=timeline).first_send, 0.0)

    def test_timeline_without_ego_is_rejected(self):
        with self.assertRaises(SystemExit):
            EgoTrack(timeline={"version": "1", "vehicles": []})


class Capture(unittest.TestCase):
    """Die Uhr wird gestellt, damit die Tests nicht auf echte Zeit warten (wie bei CaptureWriter)"""

    @staticmethod
    def simulated(ego, now):
        return SimulatedEsp(Path("unbenutzt"), ego, clock=lambda: now[0])

    @staticmethod
    def fields_of(record: bytes):
        return struct.unpack_from(POSITION_FORMAT, cobs_decode(record[:-1])[1:-4], 0)

    def test_fixed_position_lands_in_the_capture(self):
        now = [1000.0]
        esp = self.simulated(EgoTrack(fixed=(51.9558, 7.6265, 0.0, 45.0, 0.0)), now)
        output = io.BytesIO()
        writer = CaptureWriter(output, clock=lambda: now[0])
        for _ in range(5):
            writer.write(esp.position())
            now[0] += 0.2
        records = positions_of(output.getvalue())
        self.assertEqual(len(records), 5)
        latitude, longitude, heading = records[0][1], records[0][2], records[0][5]
        self.assertEqual((latitude, longitude), (519558000, 76265000))
        self.assertEqual(heading, 4500)
        # Flag "Kurs gilt auch im Stand": sonst verwirft its-rx ihn bei Tempo 0
        self.assertEqual(records[0][9], 1)
        # Die Zeit im Datensatz läuft mit der Uhr des Schreibers
        self.assertEqual(records[1][0] - records[0][0], 200_000)

    def test_timeline_waits_for_the_first_frame(self):
        now = [1000.0]
        esp = self.simulated(EgoTrack(timeline=TIMELINE), now)
        # Ohne Rahmen keine Position: der Nullpunkt der Zeitleiste steht noch nicht fest
        self.assertIsNone(esp.position())
        esp.receive(b"\x88\x00" + bytes(30), True)
        # Erster Rahmen heißt Szenariozeit 4,0 s – dort ist diese kurze Spur schon zu Ende
        self.assertIsNone(esp.position())

    def test_timeline_positions_follow_the_anchor(self):
        now = [1000.0]
        # Zeitleiste, deren Fahrzeug bei 0 s sendet: dann deckt die Spur den Anfang ab
        timeline = dict(TIMELINE, vehicles=[{"stationId": 1001, "start": 0.0}])
        esp = self.simulated(EgoTrack(timeline=timeline), now)
        esp.receive(b"\x88\x00" + bytes(30), True)
        first = esp.position()
        now[0] += 0.2
        second = esp.position()
        self.assertIsNotNone(first)
        # Zweite Stützstelle: Tempo 5,1 m/s, Kurs 1 Grad, Drehrate 0,5 °/s
        fields = self.fields_of(second)
        self.assertEqual(fields[4], 510)
        self.assertEqual(fields[5], 100)
        self.assertEqual(fields[8], 50)

    def test_anchor_shifts_with_a_late_first_frame(self):
        now = [1000.0]
        timeline = dict(TIMELINE, vehicles=[{"stationId": 1001, "start": 0.0}])
        esp = self.simulated(EgoTrack(timeline=timeline), now)
        # Der erste Rahmen kommt erst nach 9 s – die Spur beginnt dann trotzdem bei ihrem Anfang
        now[0] += 9.0
        esp.receive(b"\x88\x00" + bytes(30), True)
        self.assertEqual(self.fields_of(esp.position())[4], 500)
        # Die Zeit im Datensatz bleibt die des Mitschnitts, nicht die der Zeitleiste
        self.assertEqual(self.fields_of(esp.position())[0], 9_000_000)

    def test_without_a_track_nothing_is_written(self):
        self.assertIsNone(self.simulated(None, [1000.0]).position())


class Arguments(unittest.TestCase):
    def test_position_and_scenario_need_a_capture(self):
        with self.assertRaises(SystemExit):
            parse_arguments(["--output", "/tmp/fifo", "--interface", "lo", "--position", "51.0,7.0"])

    def test_position_is_parsed_with_and_without_heading(self):
        arguments = parse_arguments(["--capture", "-", "--interface", "lo", "--position", "51.5,7.25,180"])
        track = build_ego_track(arguments)
        self.assertEqual(track.at(0.0), (51.5, 7.25, 0.0, 180.0, 0.0))
        plain = build_ego_track(parse_arguments(["--capture", "-", "--interface", "lo", "--position", "51.5,7.25"]))
        self.assertIsNone(plain.at(0.0)[3])

    def test_broken_position_is_rejected(self):
        with self.assertRaises(SystemExit):
            build_ego_track(parse_arguments(["--capture", "-", "--interface", "lo", "--position", "51.5"]))
        with self.assertRaises(SystemExit):
            build_ego_track(parse_arguments(["--capture", "-", "--interface", "lo", "--position", "Norden,7.0"]))

    def test_scenario_is_read_from_the_file(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "zeitleiste.json"
            path.write_text(json.dumps(TIMELINE))
            track = build_ego_track(parse_arguments(["--capture", "-", "--interface", "lo", "--scenario", str(path)]))
            self.assertEqual(track.first_send, 4.0)

    def test_missing_scenario_is_rejected(self):
        with self.assertRaises(SystemExit):
            build_ego_track(parse_arguments(["--capture", "-", "--interface", "lo", "--scenario", "/gibt/es/nicht.json"]))

    def test_without_arguments_there_is_no_track(self):
        self.assertIsNone(build_ego_track(parse_arguments(["--capture", "-", "--interface", "lo"])))


if __name__ == "__main__":
    unittest.main()
