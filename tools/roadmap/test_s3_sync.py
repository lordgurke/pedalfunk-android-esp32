#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""Tests für den Abgleich der Karten-Ablage mit S3 (braucht cryptography, kein boto3 und kein Netz)."""
import json
import os
import tempfile
import unittest

from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

from publish import publish
from s3_sync import (INDEX_CACHE_CONTROL, INDEX_NAME, MAP_CACHE_CONTROL, S3Storage, SyncError, restore,
                     storage_from_environment, sync)
from test_publish import region_map

DAY = 86400


class FakeStorage:
    """Bucket im Speicher; merkt sich die Reihenfolge der Änderungen"""

    def __init__(self):
        self.objects = {}
        self.headers = {}
        self.operations = []

    def list(self):
        return {name: len(data) for name, data in self.objects.items()}

    def read(self, name):
        return self.objects.get(name)

    def upload(self, path, name, content_type, cache_control):
        with open(path, "rb") as source:
            self.objects[name] = source.read()
        self.headers[name] = (content_type, cache_control)
        self.operations.append(("upload", name))

    def delete(self, names):
        for name in names:
            del self.objects[name]
            self.operations.append(("delete", name))


class Syncing(unittest.TestCase):
    def setUp(self):
        self.key = Ed25519PrivateKey.generate()
        self.temporary = tempfile.TemporaryDirectory()
        self.output = self.temporary.name
        self.directory = os.path.join(self.output, "v2")
        self.storage = FakeStorage()
        self.now = 1_800_000_000

    def tearDown(self):
        self.temporary.cleanup()

    def build(self, maps, days_later=0):
        publish(self.output, maps, "2026-10-03T20:21:00Z", self.key, 14, self.now + days_later * DAY)

    def run_sync(self):
        return sync(self.directory, self.storage, self.key.public_key(), log=lambda text: None)

    def map_files(self):
        return sorted(name for name in os.listdir(self.directory) if name.endswith(".cbrm"))

    def test_first_sync_uploads_maps_before_index(self):
        self.build([region_map(), region_map("DE-HE", "Hessen", 8.5)])
        uploaded, removed, index_changed = self.run_sync()
        self.assertEqual(uploaded, self.map_files())
        self.assertEqual((removed, index_changed), ([], True))
        # Der Index kommt zuletzt: Er darf nie eine Datei nennen, die noch nicht da ist
        self.assertEqual(self.storage.operations[-1], ("upload", INDEX_NAME))
        self.assertEqual(sorted(self.storage.objects), sorted(self.map_files() + [INDEX_NAME]))
        self.assertEqual(self.storage.headers[INDEX_NAME], ("application/json", INDEX_CACHE_CONTROL))
        self.assertEqual(self.storage.headers[uploaded[0]], ("application/octet-stream", MAP_CACHE_CONTROL))

    def test_second_sync_without_changes_does_nothing(self):
        self.build([region_map()])
        self.run_sync()
        self.storage.operations.clear()
        self.assertEqual(self.run_sync(), ([], [], False))
        self.assertEqual(self.storage.operations, [])

    def test_changed_region_keeps_old_file_during_grace_period(self):
        self.build([region_map()])
        self.run_sync()
        old_file = self.map_files()[0]

        self.build([region_map(longitude=7.5)], days_later=1)
        uploaded, removed, index_changed = self.run_sync()
        self.assertEqual(len(uploaded), 1)
        self.assertNotEqual(uploaded[0], old_file)
        self.assertEqual((removed, index_changed), ([], True))
        # Laufende Downloads der alten Datei sollen fertig werden
        self.assertIn(old_file, self.storage.objects)

        # Nach der Karenzzeit räumt der Kartenbau die Datei lokal weg, der Abgleich zieht nach
        self.build([region_map(longitude=7.5)], days_later=20)
        self.storage.operations.clear()
        uploaded, removed, index_changed = self.run_sync()
        self.assertEqual((uploaded, removed, index_changed), ([], [old_file], False))
        self.assertNotIn(old_file, self.storage.objects)

    def test_cleanup_comes_after_index(self):
        self.build([region_map()])
        self.run_sync()
        self.build([region_map(longitude=7.5)], days_later=1)
        self.build([region_map(longitude=7.5)], days_later=20)
        self.storage.operations.clear()
        self.run_sync()
        kinds = [kind for kind, name in self.storage.operations]
        self.assertEqual(kinds, ["upload", "upload", "delete"])
        self.assertEqual(self.storage.operations[1], ("upload", INDEX_NAME))

    def test_reuploads_object_with_wrong_size(self):
        self.build([region_map()])
        self.run_sync()
        name = self.map_files()[0]
        # Abgebrochener Upload
        self.storage.objects[name] = b"kaputt"
        uploaded, _, index_changed = self.run_sync()
        self.assertEqual((uploaded, index_changed), ([name], False))
        with open(os.path.join(self.directory, name), "rb") as source:
            self.assertEqual(self.storage.objects[name], source.read())

    def test_leaves_foreign_objects_alone(self):
        self.build([region_map()])
        self.storage.objects["README.txt"] = b"von Hand"
        self.storage.objects["DE-NW-zzzz.cbrm"] = b"passt nicht ins Schema"
        _, removed, _ = self.run_sync()
        self.assertEqual(removed, [])
        self.assertIn("README.txt", self.storage.objects)
        self.assertIn("DE-NW-zzzz.cbrm", self.storage.objects)

    def test_refuses_missing_index(self):
        os.makedirs(self.directory)
        with self.assertRaises(SyncError):
            self.run_sync()
        self.assertEqual(self.storage.operations, [])

    def test_refuses_index_signed_with_other_key(self):
        self.build([region_map()])
        with self.assertRaises(SyncError):
            sync(self.directory, self.storage, Ed25519PrivateKey.generate().public_key(), log=lambda text: None)
        self.assertEqual(self.storage.operations, [])

    def test_refuses_missing_or_damaged_map_file(self):
        self.build([region_map()])
        path = os.path.join(self.directory, self.map_files()[0])
        with open(path, "rb") as source:
            original = source.read()

        # Gleiche Größe, anderer Inhalt: fällt nur über den Hash auf
        with open(path, "wb") as output:
            output.write(original[:-1] + bytes([original[-1] ^ 0xFF]))
        with self.assertRaises(SyncError):
            self.run_sync()

        os.remove(path)
        with self.assertRaises(SyncError):
            self.run_sync()
        # Nichts davon darf den Bucket berührt haben
        self.assertEqual(self.storage.operations, [])

    def test_restore_fetches_index_when_volume_is_empty(self):
        self.build([region_map()])
        self.run_sync()
        index_path = os.path.join(self.directory, INDEX_NAME)
        with open(index_path, "rb") as source:
            index_data = source.read()

        # Liegt lokal ein Index, bleibt er
        self.assertFalse(restore(self.directory, self.storage, self.key.public_key(), log=lambda text: None))

        for name in os.listdir(self.directory):
            os.remove(os.path.join(self.directory, name))
        os.rmdir(self.directory)
        self.assertTrue(restore(self.directory, self.storage, self.key.public_key(), log=lambda text: None))
        with open(index_path, "rb") as source:
            self.assertEqual(source.read(), index_data)

        # Der nächste Kartenbau zählt die Seriennummer weiter statt bei 1 anzufangen
        self.build([region_map(longitude=7.5)], days_later=1)
        with open(index_path, encoding="utf-8") as source:
            payload = json.loads(json.load(source)["payload"])
        self.assertEqual(payload["regions"][0]["serial"], 2)

    def test_restore_ignores_empty_bucket_and_foreign_index(self):
        self.assertFalse(restore(self.directory, self.storage, self.key.public_key(), log=lambda text: None))

        self.build([region_map()])
        self.run_sync()
        os.remove(os.path.join(self.directory, INDEX_NAME))
        other_key = Ed25519PrivateKey.generate().public_key()
        self.assertFalse(restore(self.directory, self.storage, other_key, log=lambda text: None))
        self.assertFalse(os.path.exists(os.path.join(self.directory, INDEX_NAME)))


class Configuration(unittest.TestCase):
    VALID = {
        "MAPS_S3_ENDPOINT": "https://s3.example.net", "MAPS_S3_BUCKET": "pedalfunk-maps",
        "MAPS_S3_ACCESS_KEY_ID": "GK123", "MAPS_S3_SECRET_ACCESS_KEY": "geheim",
    }

    def assert_rejected(self, **changes):
        environment = {**self.VALID, **changes}
        with self.assertRaises(SyncError):
            storage_from_environment(environment)

    def test_rejects_missing_and_invalid_settings(self):
        for name in self.VALID:
            self.assert_rejected(**{name: ""})
        # Ohne TLS gingen die Zugangsdaten im Klartext über die Leitung
        self.assert_rejected(MAPS_S3_ENDPOINT="http://s3.example.net")
        self.assert_rejected(MAPS_S3_ENDPOINT="s3.example.net")
        self.assert_rejected(MAPS_S3_BUCKET="Mit Leerzeichen")
        self.assert_rejected(MAPS_S3_PREFIX="/absolut")
        self.assert_rejected(MAPS_S3_PREFIX="../hoch")

    def test_storage_keeps_to_its_prefix(self):
        self.assertEqual(S3Storage(None, "bucket").prefix, "v2/")
        self.assertEqual(S3Storage(None, "bucket", "karten/test").prefix, "karten/test/v2/")


if __name__ == "__main__":
    unittest.main()
