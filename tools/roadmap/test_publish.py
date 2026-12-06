#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""Tests für Ablage, Index und Signatur der Regionskarten (braucht cryptography, läuft im Karten-Container)."""
import hashlib
import json
import os
import tempfile
import unittest

from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

from publish import RegionMap, key_id, load_index, publish, sign_index, verify_index
from roadmap import TileCollector, encode_map

DAY = 86400


def region_map(region="DE-NW", name="Nordrhein-Westfalen", longitude=7.0):
    collector = TileCollector()
    collector.add_way(2, [(longitude, 51.0), (longitude + 0.01, 51.01)])
    tiles = collector.compressed_tiles()
    return RegionMap(region, name, (5.86, 50.32, 9.46, 52.53), len(tiles), encode_map(tiles))


class Signature(unittest.TestCase):
    def setUp(self):
        self.key = Ed25519PrivateKey.generate()

    def test_round_trip(self):
        envelope = sign_index({"schema": 1, "regions": [], "name": "Zürich"}, self.key)
        self.assertEqual(envelope["keyId"], key_id(self.key.public_key()))
        self.assertEqual(verify_index(envelope, self.key.public_key())["name"], "Zürich")

    def test_tampered_payload(self):
        envelope = sign_index({"schema": 1, "regions": []}, self.key)
        envelope["payload"] = envelope["payload"].replace('"schema":1', '"schema":2')
        with self.assertRaises(ValueError):
            verify_index(envelope, self.key.public_key())

    def test_wrong_key_and_broken_envelope(self):
        envelope = sign_index({"schema": 1, "regions": []}, self.key)
        with self.assertRaises(ValueError):
            verify_index(envelope, Ed25519PrivateKey.generate().public_key())
        for broken in ({}, {"payload": "{}"}, {"payload": "{}", "signature": "kein base64!"}, {"payload": 5, "signature": ""}):
            with self.assertRaises(ValueError):
                verify_index(broken, self.key.public_key())


class Publishing(unittest.TestCase):
    def setUp(self):
        self.key = Ed25519PrivateKey.generate()
        self.temporary = tempfile.TemporaryDirectory()
        self.output = self.temporary.name
        self.directory = os.path.join(self.output, "v2")
        self.now = 1_800_000_000

    def tearDown(self):
        self.temporary.cleanup()

    def run_publish(self, maps, timestamp="2026-10-03T20:21:00Z", days_later=0, keep_days=14):
        return publish(self.output, maps, timestamp, self.key, keep_days, self.now + days_later * DAY)

    def index(self):
        with open(os.path.join(self.directory, "index.json"), encoding="utf-8") as source:
            return verify_index(json.load(source), self.key.public_key())

    def test_first_run(self):
        first = region_map()
        changed, removed = self.run_publish([first])
        self.assertEqual((changed, removed), (["DE-NW"], []))
        index = self.index()
        self.assertEqual((index["schema"], index["format"], index["zoom"]), (1, "CBRM2", 14))
        self.assertIn("OpenStreetMap", index["attribution"])
        (entry,) = index["regions"]
        digest = hashlib.sha256(first.data).hexdigest()
        self.assertEqual(entry, {
            "id": "DE-NW", "name": "Nordrhein-Westfalen", "country": "DE", "bbox": [5.86, 50.32, 9.46, 52.53],
            "file": f"DE-NW-{digest[:16]}.cbrm", "size": len(first.data), "sha256": digest, "serial": 1,
            "osmTimestamp": "2026-10-03T20:21:00Z", "tiles": first.tiles,
        })
        with open(os.path.join(self.directory, entry["file"]), "rb") as source:
            self.assertEqual(source.read(), first.data)

    def test_unchanged_run_leaves_index_alone(self):
        self.run_publish([region_map()])
        path = os.path.join(self.directory, "index.json")
        with open(path, "rb") as source:
            before = source.read()
        changed, _ = self.run_publish([region_map()], timestamp="2026-11-03T20:21:00Z", days_later=30)
        self.assertEqual(changed, [])
        with open(path, "rb") as source:
            self.assertEqual(source.read(), before)
        self.assertEqual(self.index()["regions"][0]["osmTimestamp"], "2026-10-03T20:21:00Z")

    def test_changed_region_gets_next_serial(self):
        self.run_publish([region_map(), region_map("LI", "Liechtenstein", 9.5)])
        old_file = self.index()["regions"][0]["file"]
        changed, removed = self.run_publish([region_map(longitude=7.2), region_map("LI", "Liechtenstein", 9.5)],
                                            timestamp="2026-11-03T20:21:00Z", days_later=1)
        self.assertEqual((changed, removed), (["DE-NW"], []))
        entries = {entry["id"]: entry for entry in self.index()["regions"]}
        self.assertEqual((entries["DE-NW"]["serial"], entries["DE-NW"]["osmTimestamp"]), (2, "2026-11-03T20:21:00Z"))
        self.assertEqual((entries["LI"]["serial"], entries["LI"]["osmTimestamp"]), (1, "2026-10-03T20:21:00Z"))
        self.assertNotEqual(entries["DE-NW"]["file"], old_file)
        # Die abgelöste Datei bleibt für laufende Downloads liegen
        self.assertTrue(os.path.isfile(os.path.join(self.directory, old_file)))

    def test_outdated_files_removed_after_grace_period(self):
        self.run_publish([region_map()])
        old_file = self.index()["regions"][0]["file"]
        stale_part = "DE-NW-0000000000000000.cbrm.part"
        with open(os.path.join(self.directory, stale_part), "wb") as output:
            output.write(b"halb")
        os.utime(os.path.join(self.directory, stale_part), (self.now, self.now))
        # Abgelöst nach 60 Tagen: die Karenzzeit beginnt erst jetzt
        changed, removed = self.run_publish([region_map(longitude=7.2)], days_later=60)
        self.assertEqual((changed, removed), (["DE-NW"], [stale_part]))
        self.assertEqual(self.run_publish([region_map(longitude=7.2)], days_later=73), ([], []))
        self.assertEqual(self.run_publish([region_map(longitude=7.2)], days_later=74), ([], [old_file]))
        self.assertEqual(sorted(os.listdir(self.directory)), sorted(["index.json", self.index()["regions"][0]["file"]]))

    def test_missing_file_is_restored(self):
        self.run_publish([region_map()])
        path = os.path.join(self.directory, self.index()["regions"][0]["file"])
        os.remove(path)
        changed, _ = self.run_publish([region_map()])
        self.assertEqual(changed, [])
        self.assertTrue(os.path.isfile(path))

    def test_dropped_region_leaves_index(self):
        self.run_publish([region_map(), region_map("LI", "Liechtenstein", 9.5)])
        changed, _ = self.run_publish([region_map()])
        self.assertEqual(changed, [])
        self.assertEqual([entry["id"] for entry in self.index()["regions"]], ["DE-NW"])

    def test_rejects_what_is_not_a_map(self):
        with self.assertRaises(ValueError):
            self.run_publish([RegionMap("DE-NW", "Nordrhein-Westfalen", (0, 0, 1, 1), 1, b"kaputt")])
        self.assertIsNone(load_index(self.directory))

    def test_unreadable_index_counts_as_missing(self):
        os.makedirs(self.directory)
        with open(os.path.join(self.directory, "index.json"), "w", encoding="utf-8") as output:
            output.write("{ kaputt")
        changed, _ = self.run_publish([region_map()])
        self.assertEqual(changed, ["DE-NW"])
        self.assertEqual(self.index()["regions"][0]["serial"], 1)


if __name__ == "__main__":
    unittest.main()
