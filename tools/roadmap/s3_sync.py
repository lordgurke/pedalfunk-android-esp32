#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Gleicht die Ablage der Regionskarten mit einem S3-Bucket ab (docs/karten-verteilung.md, deploy/maps-publisher).

Die lokale Ablage ist die Quelle: Der Bucket bekommt genau deren Stand. Reihenfolge wie beim Kartenbau –
erst die Kartendateien, zuletzt der Index, danach das Aufräumen. So nennt der ausgelieferte Index nie
eine Datei, die noch nicht oder nicht mehr da ist.

    s3_sync.py check     Zugangsdaten und Bucket prüfen, nichts ändern
    s3_sync.py restore   fehlt der lokale Index (Volume verloren), den aus dem Bucket holen
    s3_sync.py sync      Ablage hochladen

Einstellungen aus der Umgebung:

    MAPS_S3_ENDPOINT            https://s3.example.net (Path-Style: <Endpunkt>/<Bucket>)
    MAPS_S3_BUCKET              Name des Buckets
    MAPS_S3_ACCESS_KEY_ID       Zugangsschlüssel mit Lese- und Schreibrecht auf den Bucket
    MAPS_S3_SECRET_ACCESS_KEY
    MAPS_S3_REGION              Default: garage
    MAPS_S3_PREFIX              optionaler Pfad im Bucket vor "v2/", ohne Schrägstriche am Rand
    MAPS_S3_ALLOW_HTTP          1: Endpunkt ohne TLS zulassen – nur, wenn der Weg im internen Docker-Netz bleibt
"""
import argparse
import hashlib
import json
import os
import re
import sys

from publish import FORMAT_DIRECTORY, INDEX_NAME, load_private_key, verify_index

# Nur solche Objekte räumt der Abgleich weg; alles andere im Bucket bleibt unangetastet
MAP_FILE_PATTERN = re.compile(r"[A-Z]{2}(-[A-Z0-9]{1,3})?-[0-9a-f]{16}\.cbrm")
MAP_CONTENT_TYPE = "application/octet-stream"
# Der Hash steht im Namen: Der Inhalt ändert sich nie
MAP_CACHE_CONTROL = "public, max-age=31536000, immutable"
INDEX_CONTENT_TYPE = "application/json"
INDEX_CACHE_CONTROL = "no-cache"


class SyncError(Exception):
    """Die Ablage ist nicht in einem Zustand, der veröffentlicht werden darf, oder der Bucket ist nicht erreichbar"""


class S3Storage:
    """Der Teil von S3, den der Abgleich braucht – auf den Pfad der Ablage im Bucket beschränkt"""

    def __init__(self, client, bucket, prefix=""):
        self.client = client
        self.bucket = bucket
        self.prefix = f"{prefix}/{FORMAT_DIRECTORY}/" if prefix else f"{FORMAT_DIRECTORY}/"

    def list(self):
        """:return: {Dateiname: Größe} unterhalb der Ablage"""
        found = {}
        for page in self.client.get_paginator("list_objects_v2").paginate(Bucket=self.bucket, Prefix=self.prefix):
            for item in page.get("Contents", []):
                found[item["Key"][len(self.prefix):]] = item["Size"]
        return found

    def read(self, name):
        """:return: Inhalt oder None, wenn es das Objekt nicht gibt"""
        try:
            return self.client.get_object(Bucket=self.bucket, Key=self.prefix + name)["Body"].read()
        except self.client.exceptions.NoSuchKey:
            return None

    def upload(self, path, name, content_type, cache_control):
        self.client.upload_file(path, self.bucket, self.prefix + name,
                                ExtraArgs={"ContentType": content_type, "CacheControl": cache_control})

    def delete(self, names):
        for name in names:
            self.client.delete_object(Bucket=self.bucket, Key=self.prefix + name)


def read_envelope(directory, public_key):
    """
    :return: (Bytes der Index-Datei, Index-Inhalt)
    :raises SyncError: wenn der Index fehlt oder nicht mit dem eigenen Schlüssel signiert ist
    """
    path = os.path.join(directory, INDEX_NAME)
    try:
        with open(path, "rb") as source:
            data = source.read()
        return data, verify_index(json.loads(data), public_key)
    except OSError as error:
        raise SyncError(f"Index fehlt: {path}") from error
    except ValueError as error:
        raise SyncError(f"Index ist nicht mit dem eigenen Schlüssel signiert oder unlesbar: {path}") from error


def check_files(directory, payload):
    """
    Jede Datei, die der Index nennt, muss mit Größe und Hash vorliegen – sonst würde ein Index veröffentlicht,
    dem die App nicht folgen kann.

    :return: Namen der genannten Kartendateien
    """
    referenced = []
    for entry in payload.get("regions", []):
        name = str(entry.get("file"))
        if not MAP_FILE_PATTERN.fullmatch(name):
            raise SyncError(f"Index nennt einen unerwarteten Dateinamen: {name}")
        path = os.path.join(directory, name)
        digest = hashlib.sha256()
        try:
            with open(path, "rb") as source:
                for block in iter(lambda: source.read(1 << 20), b""):
                    digest.update(block)
        except OSError as error:
            raise SyncError(f"Kartendatei fehlt: {name}") from error
        if os.path.getsize(path) != entry.get("size") or digest.hexdigest() != entry.get("sha256"):
            raise SyncError(f"Kartendatei passt nicht zum Index: {name}")
        referenced.append(name)
    if not referenced:
        raise SyncError("Index nennt keine Region")
    return referenced


def sync(directory, storage, public_key, log=print):
    """
    :param directory: lokale Ablage, also <Wurzel>/v2
    :return: (hochgeladene Dateien, gelöschte Dateien, Index hochgeladen?)
    """
    index_data, payload = read_envelope(directory, public_key)
    check_files(directory, payload)
    # Auch abgelöste Dateien in der Karenzzeit gehören in den Bucket: laufende Downloads sollen fertig werden
    local = {name: os.path.getsize(os.path.join(directory, name))
             for name in sorted(os.listdir(directory)) if MAP_FILE_PATTERN.fullmatch(name)}
    remote = storage.list()

    uploaded = []
    for name, size in local.items():
        if remote.get(name) != size:
            log(f"  lade {name} ({size / 1e6:.1f} MB)")
            storage.upload(os.path.join(directory, name), name, MAP_CONTENT_TYPE, MAP_CACHE_CONTROL)
            uploaded.append(name)

    index_changed = storage.read(INDEX_NAME) != index_data
    if index_changed:
        log(f"  lade {INDEX_NAME}")
        storage.upload(os.path.join(directory, INDEX_NAME), INDEX_NAME, INDEX_CONTENT_TYPE, INDEX_CACHE_CONTROL)

    outdated = sorted(name for name in remote if MAP_FILE_PATTERN.fullmatch(name) and name not in local)
    if outdated:
        log(f"  lösche {len(outdated)} abgelöste Datei(en)")
        storage.delete(outdated)
    unknown = sorted(name for name in remote if name != INDEX_NAME and not MAP_FILE_PATTERN.fullmatch(name))
    if unknown:
        log(f"  unbekannte Objekte im Bucket bleiben liegen: {', '.join(unknown[:5])}{' …' if len(unknown) > 5 else ''}")
    return uploaded, outdated, index_changed


def restore(directory, storage, public_key, log=print):
    """
    Holt den Index aus dem Bucket, wenn lokal keiner liegt (Volume verloren oder erster Lauf auf neuem Host).
    Damit zählt der nächste Kartenbau die Seriennummern weiter und erkennt unveränderte Regionen.

    :return: True, wenn ein Index geholt wurde
    """
    path = os.path.join(directory, INDEX_NAME)
    if os.path.exists(path):
        return False
    data = storage.read(INDEX_NAME)
    if data is None:
        log("  kein Index im Bucket – erster Lauf")
        return False
    try:
        verify_index(json.loads(data), public_key)
    except ValueError:
        # Fremder oder ersetzter Schlüssel: nicht übernehmen, der Kartenbau fängt neu an
        log("  Index im Bucket ist nicht mit dem eigenen Schlüssel signiert – nicht übernommen")
        return False
    os.makedirs(directory, exist_ok=True)
    temporary = f"{path}.part"
    with open(temporary, "wb") as output:
        output.write(data)
    os.replace(temporary, path)
    log("  Index aus dem Bucket übernommen")
    return True


def storage_from_environment(environment=os.environ):
    """
    :raises SyncError: bei fehlenden oder ungültigen Einstellungen
    """
    def setting(name, default=None):
        value = environment.get(name, "").strip()
        if not value and default is None:
            raise SyncError(f"{name} fehlt")
        return value or default

    endpoint = setting("MAPS_S3_ENDPOINT")
    insecure_allowed = environment.get("MAPS_S3_ALLOW_HTTP", "") == "1"
    if not (endpoint.startswith("https://") or (insecure_allowed and endpoint.startswith("http://"))):
        raise SyncError("MAPS_S3_ENDPOINT muss mit https:// beginnen")
    bucket = setting("MAPS_S3_BUCKET")
    if not re.fullmatch(r"[a-z0-9][a-z0-9.-]{1,61}[a-z0-9]", bucket):
        raise SyncError("MAPS_S3_BUCKET: kein gültiger Bucket-Name")
    prefix = setting("MAPS_S3_PREFIX", "")
    # Kein Abschnitt darf mit einem Punkt beginnen ("..")
    if prefix and not re.fullmatch(r"[A-Za-z0-9_-][A-Za-z0-9_.-]*(/[A-Za-z0-9_-][A-Za-z0-9_.-]*)*", prefix):
        raise SyncError("MAPS_S3_PREFIX: nur Buchstaben, Ziffern, '_', '.', '-' und '/' dazwischen")

    region = setting("MAPS_S3_REGION", "garage")
    access_key_id = setting("MAPS_S3_ACCESS_KEY_ID")
    secret_access_key = setting("MAPS_S3_SECRET_ACCESS_KEY")

    # Erst hier: Die Tests kommen ohne boto3 aus
    import boto3
    from botocore.config import Config

    options = {"s3": {"addressing_style": "path"}, "signature_version": "s3v4",
               "retries": {"max_attempts": 5, "mode": "standard"}}
    try:
        # Neuere Versionen hängen sonst jeder Anfrage eine Prüfsumme an, die nicht jeder S3-Nachbau annimmt
        config = Config(request_checksum_calculation="when_required", response_checksum_validation="when_required", **options)
    except TypeError:
        config = Config(**options)
    client = boto3.client(
        "s3", endpoint_url=endpoint, region_name=region,
        aws_access_key_id=access_key_id, aws_secret_access_key=secret_access_key, config=config,
    )
    return S3Storage(client, bucket, prefix)


def main(arguments):
    parser = argparse.ArgumentParser(description="Ablage der Regionskarten mit einem S3-Bucket abgleichen")
    parser.add_argument("action", choices=("check", "restore", "sync"))
    parser.add_argument("--output", required=True, help="Wurzel der Ablage (darunter v2/)")
    parser.add_argument("--key", required=True, help="privater Schlüssel des Kartenbaus (PEM)")
    options = parser.parse_args(arguments)
    directory = os.path.join(options.output, FORMAT_DIRECTORY)

    try:
        public_key = load_private_key(options.key).public_key()
        storage = storage_from_environment()
        if options.action == "check":
            print(f"Bucket erreichbar, {len(storage.list())} Objekt(e) unter {storage.prefix}", flush=True)
        elif options.action == "restore":
            restore(directory, storage, public_key)
        else:
            uploaded, removed, index_changed = sync(directory, storage, public_key)
            print(f"Abgleich fertig: {len(uploaded)} hochgeladen, {len(removed)} gelöscht, "
                  f"Index {'neu' if index_changed else 'unverändert'}", flush=True)
    except SyncError as error:
        print(f"Abbruch: {error}", file=sys.stderr)
        return 2
    except (OSError, ValueError) as error:
        print(f"Abbruch: {error}", file=sys.stderr)
        return 2
    except Exception as error:  # botocore-Fehler: Netz, Zugangsdaten, Rechte
        if type(error).__module__.startswith(("botocore", "boto3", "s3transfer")):
            print(f"Abbruch: S3-Fehler: {error}", file=sys.stderr)
            return 1
        raise
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
