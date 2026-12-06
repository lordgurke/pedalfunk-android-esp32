#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Lade-Dienst für Regionskarten auf dem Pi (docs/karten-verteilung.md).

its-rx schreibt die Bestellung der App in eine Auftragsdatei. Dieser Dienst holt die bestellten Karten vom
Kartenserver ins Kartenverzeichnis und löscht Regionen, die nicht mehr bestellt sind. its-rx liest das
Verzeichnis von selbst neu ein.

Getrennt von its-rx: Der Daemon, der Funkdaten verarbeitet, hat keinen Netzzugriff – dieser Dienst hat nichts
als Netzzugriff und das Kartenverzeichnis. Braucht nur die Python-Standardbibliothek.

Läuft einmal durch. Ohne Auftragsdatei passiert nichts. Rückgabe: 0 alles Bestellte liegt vor, 1 etwas fehlt
noch (kein Netz, Server nicht erreichbar – der Timer versucht es wieder), 2 Auftrag oder Einstellungen unbrauchbar.

Einstellungen aus der Umgebung:

    ITS_MAPS_DIRECTORY   Kartenverzeichnis (Default: /var/lib/its-maps)
    ITS_MAPS_ORDER       Auftragsdatei (Default: <Kartenverzeichnis>/order/order.json)
    ITS_MAPS_URL         Kartenserver, darunter v2/ (Default: https://mapdownload.pedalfunk.app)
    ITS_MAPS_MAX_BYTES   Obergrenze für alle bestellten Karten zusammen (Default: 2 GiB)
"""
import hashlib
import json
import os
import re
import shutil
import sys
import urllib.error
import urllib.request

FORMAT_DIRECTORY = "v2"
PART_SUFFIX = ".part"
# <Region>-<erste 16 Stellen des SHA-256>.cbrm – nur solche Dateien lädt und löscht der Dienst
MAP_FILE_PATTERN = re.compile(r"([A-Z]{2}(?:-[A-Z0-9]{1,3})?)-([0-9a-f]{16})\.cbrm")
SHA256_PATTERN = re.compile(r"[0-9a-f]{64}")
MAX_REGIONS = 64
MAX_REGION_SIZE = 512 * 1024 * 1024
MAX_ORDER_FILE_SIZE = 64 * 1024
DEFAULT_MAX_BYTES = 2 * 1024 * 1024 * 1024
# So viel bleibt nach einem Download mindestens frei
FREE_SPACE_RESERVE = 100 * 1024 * 1024
BLOCK_SIZE = 256 * 1024
TIMEOUT_SECONDS = 30


class OrderError(Exception):
    """Die Auftragsdatei ist unbrauchbar – nichts anfassen"""


class NoRedirects(urllib.request.HTTPRedirectHandler):
    """Der Kartenserver leitet nicht um; eine Umleitung führte womöglich aus HTTPS oder zu einem anderen Host"""

    def redirect_request(self, request, file_pointer, code, message, headers, new_url):
        return None


def read_order(path):
    """
    Liest und prüft die Auftragsdatei. Sie kommt von its-rx, das sie von der App hat – trotzdem wird jedes
    Feld geprüft, bevor daraus ein Dateiname oder eine Adresse wird.

    :return: Liste aus {"file", "size", "sha256"} oder None, wenn es keine Auftragsdatei gibt
    :raises OrderError: bei unlesbarem oder ungültigem Inhalt
    """
    try:
        if os.path.getsize(path) > MAX_ORDER_FILE_SIZE:
            raise OrderError("Auftragsdatei zu groß")
        with open(path, encoding="utf-8") as source:
            order = json.load(source)
    except FileNotFoundError:
        return None
    except (OSError, ValueError) as error:
        raise OrderError(f"Auftragsdatei unlesbar: {error}") from error

    regions = order.get("regions") if isinstance(order, dict) else None
    if not isinstance(regions, list) or len(regions) > MAX_REGIONS:
        raise OrderError("Auftragsdatei ohne gültige Liste der Regionen")
    wanted = []
    seen_regions = set()
    for entry in regions:
        if not isinstance(entry, dict):
            raise OrderError("ungültiger Eintrag")
        name, size, digest = entry.get("file"), entry.get("size"), entry.get("sha256")
        match = MAP_FILE_PATTERN.fullmatch(name) if isinstance(name, str) else None
        if (not match or not isinstance(digest, str) or not SHA256_PATTERN.fullmatch(digest)
                or match.group(2) != digest[:16] or isinstance(size, bool) or not isinstance(size, int)
                or not 0 < size <= MAX_REGION_SIZE or match.group(1) in seen_regions):
            raise OrderError(f"ungültiger Eintrag: {name!r}")
        seen_regions.add(match.group(1))
        wanted.append({"file": name, "size": size, "sha256": digest})
    return wanted


def sha256_of(path):
    digest = hashlib.sha256()
    with open(path, "rb") as source:
        for block in iter(lambda: source.read(BLOCK_SIZE), b""):
            digest.update(block)
    return digest.hexdigest()


def is_complete(path, entry):
    """Liegt die Datei mit genau der bestellten Größe und Prüfsumme vor?"""
    try:
        return os.path.getsize(path) == entry["size"] and sha256_of(path) == entry["sha256"]
    except OSError:
        return False


def remove_unwanted(directory, wanted_names, log=print):
    """
    Löscht Regionskarten, die nicht (mehr) bestellt sind, und angefangene Downloads dazu.
    Dateien, die nicht wie eine Regionskarte heißen, bleiben unangetastet.
    """
    removed = []
    for name in sorted(os.listdir(directory)):
        base = name[:-len(PART_SUFFIX)] if name.endswith(PART_SUFFIX) else name
        if MAP_FILE_PATTERN.fullmatch(base) and base not in wanted_names:
            os.remove(os.path.join(directory, name))
            removed.append(name)
            log(f"gelöscht: {name}")
    return removed


def download(base_url, entry, directory, opener, log=print):
    """
    Lädt eine Karte, setzt dabei einen angefangenen Download fort und übernimmt sie erst nach der Prüfung.

    :raises OSError: bei Netz- oder Schreibfehlern (auch urllib.error.URLError); die Teildatei bleibt liegen
    :raises ValueError: wenn der Inhalt nicht zur Bestellung passt; die Teildatei ist dann gelöscht
    """
    target = os.path.join(directory, entry["file"])
    partial = target + PART_SUFFIX
    existing = os.path.getsize(partial) if os.path.isfile(partial) else 0
    if existing > entry["size"]:
        os.remove(partial)
        existing = 0

    if existing < entry["size"]:
        if shutil.disk_usage(directory).free < entry["size"] - existing + FREE_SPACE_RESERVE:
            raise OSError("zu wenig freier Speicher")
        request = urllib.request.Request(f"{base_url}/{FORMAT_DIRECTORY}/{entry['file']}", headers={"Accept-Encoding": "identity"})
        if existing > 0:
            request.add_header("Range", f"bytes={existing}-")
        with opener.open(request, timeout=TIMEOUT_SECONDS) as response:
            resumed = (existing > 0 and response.status == 206
                       and (response.headers.get("Content-Range") or "").startswith(f"bytes {existing}-"))
            if not resumed and response.status != 200:
                raise OSError(f"Kartenserver antwortet mit {response.status}")
            if not resumed:
                existing = 0
            log(f"lade {entry['file']} ({entry['size'] / 1e6:.1f} MB{', fortgesetzt' if resumed else ''})")
            written = existing
            with open(partial, "ab" if resumed else "wb") as output:
                for block in iter(lambda: response.read(BLOCK_SIZE), b""):
                    written += len(block)
                    if written > entry["size"]:
                        break
                    output.write(block)
            if written > entry["size"]:
                os.remove(partial)
                raise ValueError(f"{entry['file']}: Server liefert mehr als bestellt")

    if not is_complete(partial, entry):
        os.remove(partial)
        raise ValueError(f"{entry['file']}: Inhalt passt nicht zur Bestellung")
    # Erst jetzt unter dem endgültigen Namen: its-rx liest nur *.cbrm und sieht so nie eine halbe Datei
    os.chmod(partial, 0o644)
    os.replace(partial, target)


def run(directory, order_path, base_url, max_bytes=DEFAULT_MAX_BYTES, log=print, opener=None):
    """
    :return: 0 alles Bestellte liegt vor (oder es gibt keinen Auftrag), 1 etwas fehlt noch, 2 Auftrag unbrauchbar
    """
    if not base_url.startswith("https://") and os.environ.get("ITS_MAPS_ALLOW_HTTP") != "1":
        log("ITS_MAPS_URL muss mit https:// beginnen")
        return 2
    try:
        wanted = read_order(order_path)
    except OrderError as error:
        log(f"Auftrag verworfen: {error}")
        return 2
    if wanted is None:
        log("kein Auftrag – nichts zu tun")
        return 0
    if sum(entry["size"] for entry in wanted) > max_bytes:
        log("Auftrag verworfen: bestellte Karten sind zusammen größer als erlaubt")
        return 2

    remove_unwanted(directory, {entry["file"] for entry in wanted}, log)
    opener = opener or urllib.request.build_opener(NoRedirects)
    missing = 0
    for entry in wanted:
        target = os.path.join(directory, entry["file"])
        if os.path.isfile(target) and os.path.getsize(target) == entry["size"]:
            continue
        try:
            download(base_url.rstrip("/"), entry, directory, opener, log)
            log(f"vorhanden: {entry['file']}")
        except (OSError, ValueError) as error:
            # urllib.error.URLError ist ein OSError: kein Netz, Server nicht erreichbar, 404 …
            log(f"fehlt noch: {entry['file']} ({error})")
            missing += 1
    log(f"{len(wanted) - missing} von {len(wanted)} bestellten Karten vorhanden")
    return 1 if missing else 0


def main():
    directory = os.environ.get("ITS_MAPS_DIRECTORY", "/var/lib/its-maps")
    order_path = os.environ.get("ITS_MAPS_ORDER", os.path.join(directory, "order", "order.json"))
    base_url = os.environ.get("ITS_MAPS_URL", "https://mapdownload.pedalfunk.app")
    try:
        max_bytes = int(os.environ.get("ITS_MAPS_MAX_BYTES", DEFAULT_MAX_BYTES))
    except ValueError:
        print("ITS_MAPS_MAX_BYTES: ganze Zahl", file=sys.stderr)
        return 2
    if not os.path.isdir(directory) or not os.access(directory, os.W_OK):
        print(f"Kartenverzeichnis fehlt oder ist nicht beschreibbar: {directory}", file=sys.stderr)
        return 2
    return run(directory, order_path, base_url, max_bytes, log=lambda text: print(text, flush=True))


if __name__ == "__main__":
    sys.exit(main())
