#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""Tests für den Lade-Dienst gegen einen lokalen HTTP-Server (nur Standardbibliothek)."""
import hashlib
import http.server
import json
import os
import tempfile
import threading
import unittest

import its_map_loader as loader


def region(region_id, content):
    digest = hashlib.sha256(content).hexdigest()
    return {"file": f"{region_id}-{digest[:16]}.cbrm", "size": len(content), "sha256": digest}


class MapServer(http.server.BaseHTTPRequestHandler):
    """Liefert Dateien aus einem Wörterbuch aus, mit Range-Anfragen wie die Bucket-Website"""
    files = {}
    ranges = []
    supports_range = True

    def do_GET(self):
        name = self.path.rsplit("/", 1)[-1]
        if self.path == "/v2/redirect":
            self.send_response(302)
            self.send_header("Location", f"http://127.0.0.1:{self.server.server_port}/v2/anderswo")
            self.end_headers()
            return
        if not self.path.startswith("/v2/") or name not in self.files:
            self.send_error(404)
            return
        body = self.files[name]
        requested = self.headers.get("Range")
        type(self).ranges.append(requested)
        start = int(requested[len("bytes="):-1]) if requested and self.supports_range else 0
        if start:
            self.send_response(206)
            self.send_header("Content-Range", f"bytes {start}-{len(body) - 1}/{len(body)}")
        else:
            self.send_response(200)
        self.send_header("Content-Length", str(len(body) - start))
        self.end_headers()
        self.wfile.write(body[start:])

    def log_message(self, *arguments):
        pass


class LoaderTest(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.directory = self.temporary.name
        os.mkdir(os.path.join(self.directory, "order"))
        self.order_path = os.path.join(self.directory, "order", "order.json")
        MapServer.files = {}
        MapServer.ranges = []
        MapServer.supports_range = True
        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), MapServer)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.url = f"http://127.0.0.1:{self.server.server_port}"
        os.environ["ITS_MAPS_ALLOW_HTTP"] = "1"
        self.log = []

        self.nrw_content = os.urandom(300_000)
        self.nrw = region("DE-NW", self.nrw_content)
        self.li_content = os.urandom(5_000)
        self.li = region("LI", self.li_content)
        MapServer.files = {self.nrw["file"]: self.nrw_content, self.li["file"]: self.li_content}

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()
        os.environ.pop("ITS_MAPS_ALLOW_HTTP", None)
        self.temporary.cleanup()

    def order(self, *regions):
        with open(self.order_path, "w", encoding="utf-8") as output:
            json.dump({"regions": list(regions)}, output)

    def run_loader(self, **options):
        return loader.run(self.directory, self.order_path, self.url, log=self.log.append, **options)

    def maps(self):
        return sorted(name for name in os.listdir(self.directory) if name != "order")

    def content(self, name):
        with open(os.path.join(self.directory, name), "rb") as source:
            return source.read()

    def test_no_order_does_nothing(self):
        open(os.path.join(self.directory, "roads.cbrm"), "wb").close()
        self.assertEqual(self.run_loader(), 0)
        self.assertEqual(self.maps(), ["roads.cbrm"])

    def test_downloads_ordered_regions(self):
        self.order(self.nrw, self.li)
        self.assertEqual(self.run_loader(), 0)
        self.assertEqual(self.maps(), sorted([self.nrw["file"], self.li["file"]]))
        self.assertEqual(self.content(self.nrw["file"]), self.nrw_content)
        # its-rx läuft unter einem anderen Benutzer und muss die Karten lesen können
        self.assertEqual(os.stat(os.path.join(self.directory, self.li["file"])).st_mode & 0o777, 0o644)

        # Zweiter Lauf: nichts mehr zu holen
        MapServer.ranges.clear()
        self.assertEqual(self.run_loader(), 0)
        self.assertEqual(MapServer.ranges, [])

    def test_removes_regions_that_are_no_longer_ordered(self):
        self.order(self.nrw, self.li)
        self.run_loader()
        # Fremde Dateien und eine von Hand abgelegte Karte bleiben
        for name in ("roads.cbrm", "notiz.txt", "DE-BY-0000000000000000.cbrm.part"):
            open(os.path.join(self.directory, name), "wb").close()

        self.order(self.li)
        self.assertEqual(self.run_loader(), 0)
        self.assertEqual(self.maps(), sorted([self.li["file"], "roads.cbrm", "notiz.txt"]))

        # Leere Bestellung: keine Region mehr
        self.order()
        self.assertEqual(self.run_loader(), 0)
        self.assertEqual(self.maps(), ["notiz.txt", "roads.cbrm"])

    def test_new_version_replaces_the_old_one(self):
        self.order(self.nrw)
        self.run_loader()
        newer_content = os.urandom(310_000)
        newer = region("DE-NW", newer_content)
        MapServer.files[newer["file"]] = newer_content
        self.order(newer)
        self.assertEqual(self.run_loader(), 0)
        self.assertEqual(self.maps(), [newer["file"]])

    def test_resumes_interrupted_download(self):
        self.order(self.nrw)
        with open(os.path.join(self.directory, self.nrw["file"] + ".part"), "wb") as output:
            output.write(self.nrw_content[:100_000])
        self.assertEqual(self.run_loader(), 0)
        self.assertEqual(MapServer.ranges, ["bytes=100000-"])
        self.assertEqual(self.content(self.nrw["file"]), self.nrw_content)

    def test_starts_over_when_server_ignores_range(self):
        MapServer.supports_range = False
        self.order(self.nrw)
        with open(os.path.join(self.directory, self.nrw["file"] + ".part"), "wb") as output:
            output.write(self.nrw_content[:100_000])
        self.assertEqual(self.run_loader(), 0)
        self.assertEqual(self.content(self.nrw["file"]), self.nrw_content)

    def test_rejects_content_that_does_not_match_the_order(self):
        # Der Server liefert unter dem Namen etwas anderes (gleiche Länge)
        MapServer.files[self.nrw["file"]] = os.urandom(len(self.nrw_content))
        self.order(self.nrw, self.li)
        self.assertEqual(self.run_loader(), 1)
        # Die andere Region kommt trotzdem, und es bleibt kein Rest der falschen liegen
        self.assertEqual(self.maps(), [self.li["file"]])

        # Mehr als bestellt
        MapServer.files[self.nrw["file"]] = self.nrw_content + b"mehr"
        self.assertEqual(self.run_loader(), 1)
        self.assertEqual(self.maps(), [self.li["file"]])

    def test_unreachable_server_and_missing_file_leave_things_as_they_are(self):
        self.order(self.nrw)
        self.run_loader()
        missing = region("DE-HE", os.urandom(1000))
        self.order(self.nrw, missing)
        self.assertEqual(self.run_loader(), 1)
        self.assertEqual(self.maps(), [self.nrw["file"]])

        self.server.shutdown()
        self.server.server_close()
        self.assertEqual(self.run_loader(), 1)
        self.assertEqual(self.maps(), [self.nrw["file"]])
        # Für tearDown
        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), MapServer)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def test_rejects_invalid_orders_without_touching_anything(self):
        self.order(self.li)
        self.run_loader()
        valid_hash = "ab" * 32
        invalid_orders = [
            "kein JSON",
            json.dumps([]),
            json.dumps({"regions": "alle"}),
            json.dumps({"regions": [{"file": "../../etc/passwd", "size": 10, "sha256": valid_hash}]}),
            json.dumps({"regions": [{"file": "DE-NW-abababababababab.cbrm/../x", "size": 10, "sha256": valid_hash}]}),
            # Dateiname passt nicht zur Prüfsumme
            json.dumps({"regions": [{"file": "DE-NW-0000000000000000.cbrm", "size": 10, "sha256": valid_hash}]}),
            json.dumps({"regions": [{"file": "DE-NW-abababababababab.cbrm", "size": 0, "sha256": valid_hash}]}),
            json.dumps({"regions": [{"file": "DE-NW-abababababababab.cbrm", "size": "10", "sha256": valid_hash}]}),
            json.dumps({"regions": [{"file": "DE-NW-abababababababab.cbrm", "size": True, "sha256": valid_hash}]}),
            json.dumps({"regions": [{"file": "DE-NW-abababababababab.cbrm", "size": 10 ** 12, "sha256": valid_hash}]}),
            # Dieselbe Region zweimal
            json.dumps({"regions": [{"file": "DE-NW-abababababababab.cbrm", "size": 10, "sha256": valid_hash}] * 2}),
            json.dumps({"regions": [self.li] * 65}),
        ]
        for text in invalid_orders:
            with open(self.order_path, "w", encoding="utf-8") as output:
                output.write(text)
            self.assertEqual(self.run_loader(), 2, text[:60])
            # Auch das Löschen unterbleibt: Ein kaputter Auftrag darf nichts wegräumen
            self.assertEqual(self.maps(), [self.li["file"]])

    def test_respects_total_size_limit_and_https(self):
        self.order(self.nrw, self.li)
        self.assertEqual(self.run_loader(max_bytes=100_000), 2)
        self.assertEqual(self.maps(), [])

        os.environ.pop("ITS_MAPS_ALLOW_HTTP")
        self.assertEqual(self.run_loader(), 2)
        self.assertEqual(self.maps(), [])

    def test_does_not_follow_redirects(self):
        import urllib.request
        opener = urllib.request.build_opener(loader.NoRedirects)
        with self.assertRaises(OSError):
            opener.open(f"{self.url}/v2/redirect", timeout=5)


if __name__ == "__main__":
    unittest.main()
