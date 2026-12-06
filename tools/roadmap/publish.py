# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Ablage der Regionskarten mit signiertem Index (docs/karten-verteilung.md).

Verzeichnis:   <Ablage>/v2/index.json und <Ablage>/v2/<Region>-<Hash>.cbrm

index.json ist ein Umschlag aus einer Datei, damit Index und Signatur nie auseinanderlaufen (Caches):

    {"keyId": "…", "signature": "<base64, Ed25519>", "payload": "<JSON als Zeichenkette>"}

Signiert sind die UTF-8-Bytes von "payload". Erst prüfen, dann "payload" als JSON lesen:

    {"schema": 1, "generated": "…Z", "attribution": "…", "format": "CBRM2", "zoom": 14, "zlib": "…",
     "regions": [{"id", "name", "country", "bbox", "file", "size", "sha256", "serial", "osmTimestamp", "tiles"}]}

Kartendateien tragen ihren Hash im Namen und ändern sich nie. Ob eine Region neu geladen werden muss, entscheidet
"sha256"; "serial" zählt je Region hoch und dient der Anzeige.
"""
import base64
import hashlib
import json
import os
import time
import zlib
from dataclasses import dataclass

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey, Ed25519PublicKey

from regions import country_of
from roadmap import MAGIC, ZOOM

SCHEMA = 1
FORMAT_DIRECTORY = "v2"
INDEX_NAME = "index.json"
ATTRIBUTION = "© OpenStreetMap-Mitwirkende, Open Database License (ODbL)"


@dataclass
class RegionMap:
    """Fertige Karte einer Region"""
    region: str
    name: str
    # (West, Süd, Ost, Nord) der Regionsfläche
    bounds: tuple
    tiles: int
    data: bytes


def load_private_key(path):
    """
    :raises ValueError: wenn die Datei kein Ed25519-Schlüssel ist
    """
    with open(path, "rb") as source:
        key = serialization.load_pem_private_key(source.read(), password=None)
    if not isinstance(key, Ed25519PrivateKey):
        raise ValueError(f"{path}: kein Ed25519-Schlüssel")
    return key


def raw_public_key(public_key):
    return public_key.public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)


def key_id(public_key):
    """Kurzname des Schlüssels im Index, damit ein Schlüsselwechsel erkennbar ist"""
    return hashlib.sha256(raw_public_key(public_key)).hexdigest()[:16]


def sign_index(payload, private_key):
    """Umschlag (dict) um den Index-Inhalt"""
    text = json.dumps(payload, ensure_ascii=False, separators=(",", ":"))
    signature = private_key.sign(text.encode("utf-8"))
    return {
        "keyId": key_id(private_key.public_key()),
        "signature": base64.b64encode(signature).decode("ascii"),
        "payload": text,
    }


def verify_index(envelope, public_key):
    """
    :return: Index-Inhalt
    :raises ValueError: bei falscher Signatur oder unbrauchbarem Umschlag
    """
    try:
        text = envelope["payload"]
        public_key.verify(base64.b64decode(envelope["signature"], validate=True), text.encode("utf-8"))
        return json.loads(text)
    except (InvalidSignature, AttributeError, KeyError, TypeError, ValueError) as error:
        raise ValueError("Index-Signatur ungültig") from error


def load_index(directory):
    """Inhalt des vorhandenen Index, None wenn er fehlt oder nicht lesbar ist"""
    try:
        with open(os.path.join(directory, INDEX_NAME), encoding="utf-8") as source:
            payload = json.loads(json.load(source)["payload"])
        if payload.get("schema") != SCHEMA or not isinstance(payload.get("regions"), list):
            return None
        return payload
    except (OSError, KeyError, TypeError, ValueError):
        return None


def write_atomic(path, data):
    temporary = f"{path}.part"
    with open(temporary, "wb") as output:
        output.write(data)
    os.replace(temporary, path)


def region_entry(region_map, previous, osm_timestamp):
    """Index-Eintrag der Region; bei unverändertem Hash bleibt der bisherige Eintrag stehen"""
    digest = hashlib.sha256(region_map.data).hexdigest()
    if previous and previous.get("sha256") == digest:
        return previous
    return {
        "id": region_map.region,
        "name": region_map.name,
        "country": country_of(region_map.region),
        "bbox": [round(value, 4) for value in region_map.bounds],
        "file": f"{region_map.region}-{digest[:16]}.cbrm",
        "size": len(region_map.data),
        "sha256": digest,
        "serial": (previous or {}).get("serial", 0) + 1,
        "osmTimestamp": osm_timestamp,
        "tiles": region_map.tiles,
    }


def remove_outdated(directory, referenced, keep_seconds, now):
    """Löscht Kartendateien, die der Index nicht mehr nennt, nach der Karenzzeit – und liegengebliebene Teildateien"""
    removed = []
    for name in sorted(os.listdir(directory)):
        path = os.path.join(directory, name)
        outdated = name.endswith(".cbrm") and name not in referenced
        if not (outdated or name.endswith(".part")) or not os.path.isfile(path):
            continue
        if now - os.path.getmtime(path) >= keep_seconds:
            os.remove(path)
            removed.append(name)
    return removed


def publish(output, region_maps, osm_timestamp, private_key, keep_days=14, now=None):
    """
    Legt geänderte Regionen ab und schreibt zuletzt den Index.

    :param output: Wurzel der Ablage; geschrieben wird nach <output>/v2
    :param region_maps: RegionMap je Region – der Index enthält danach genau diese Regionen
    :param osm_timestamp: Stand der OSM-Daten (ISO 8601)
    :return: (geänderte Regions-IDs, gelöschte Dateien)
    """
    now = time.time() if now is None else now
    directory = os.path.join(output, FORMAT_DIRECTORY)
    os.makedirs(directory, exist_ok=True)
    previous_index = load_index(directory)
    previous_entries = {entry.get("id"): entry for entry in (previous_index or {}).get("regions", [])}

    entries = []
    changed = []
    for region_map in sorted(region_maps, key=lambda item: item.region):
        if not region_map.data.startswith(MAGIC):
            raise ValueError(f"{region_map.region}: keine Kartendatei im erwarteten Format")
        previous = previous_entries.get(region_map.region)
        entry = region_entry(region_map, previous, osm_timestamp)
        if entry is not previous:
            changed.append(region_map.region)
        target = os.path.join(directory, entry["file"])
        # Auch eine unveränderte Region neu ablegen, falls ihre Datei verschwunden ist
        if not os.path.isfile(target) or os.path.getsize(target) != entry["size"]:
            write_atomic(target, region_map.data)
        entries.append(entry)

    if previous_index is None or changed or {entry["id"] for entry in entries} != set(previous_entries):
        payload = {
            "schema": SCHEMA,
            "generated": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(now)),
            "attribution": ATTRIBUTION,
            "format": MAGIC.rstrip(b"\x00").decode("ascii"),
            "zoom": ZOOM,
            # Eine andere zlib-Version kann alle Hashes ändern, ohne dass sich die Karte ändert
            "zlib": zlib.ZLIB_RUNTIME_VERSION,
            "regions": entries,
        }
        envelope = sign_index(payload, private_key)
        write_atomic(os.path.join(directory, INDEX_NAME),
                     json.dumps(envelope, ensure_ascii=False, indent=1).encode("utf-8"))

    referenced = {entry["file"] for entry in entries}
    # Die Karenzzeit zählt ab der Ablösung, nicht ab dem Anlegen der Datei
    for entry in previous_entries.values():
        superseded = os.path.join(directory, os.path.basename(str(entry.get("file"))))
        if os.path.basename(superseded) not in referenced and os.path.isfile(superseded):
            os.utime(superseded, (now, now))
    removed = remove_outdated(directory, referenced, keep_days * 86400, now)
    return changed, removed
