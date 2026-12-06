#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
MQTT-Brücke für its-rx: speist echte ITS-G5-Frames eines entfernten Empfängers ein.

Quelle sind rohe 802.11-Frames per MQTT (ein Frame pro Nachricht), wie sie die
OpenTrafficMap-Node-Firmware unter its/<node-id>/packet veröffentlicht. Die Brücke
entfernt 802.11- und LLC/SNAP-Header und schreibt den GeoNetworking-Frame als
Ethernet-Frame auf ein Interface (Gegenstück eines veth-Paars), von dem its-rx
liest – its-rx selbst bleibt unverändert.

Nur zum Testen ohne eigene Funkkarte gedacht. Es wird nichts gefunkt.
"""
import argparse
import logging
import os
import signal
import socket
import struct
import sys
import time
import zlib
from pathlib import Path
from urllib.parse import urlparse

ETHERTYPE_GEONETWORKING = 0x8947
LLC_SNAP_HEADER = bytes([0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00])
BROADCAST = bytes([0xFF] * 6)
# 802.11-MSDU-Obergrenze plus Header – alles darüber ist kein gültiger Frame
MAXIMUM_FRAME_SIZE = 2400
MINIMUM_DOT11_HEADER = 24

FRAME_TYPE_DATA = 2
SUBTYPE_QOS_FLAG = 0x8
SUBTYPE_NO_DATA_FLAG = 0x4
FLAG_TO_DS = 0x01
FLAG_FROM_DS = 0x02
FLAG_PROTECTED = 0x40
FLAG_ORDER = 0x80

log = logging.getLogger("its-mqtt-bridge")


class FrameError(ValueError):
    """Frame ist kein verwertbarer ITS-G5-Datenframe (Grund im Text)"""


def strip_fcs(frame: bytes) -> bytes:
    """Entfernt die FCS, falls der Frame mit einer gültigen endet (je nach Empfänger enthalten oder nicht)."""
    if len(frame) > MINIMUM_DOT11_HEADER + 4:
        body, fcs = frame[:-4], frame[-4:]
        if zlib.crc32(body) == struct.unpack("<I", fcs)[0]:
            return body
    return frame


def dot11_to_ethernet(frame: bytes, ethertypes=(ETHERTYPE_GEONETWORKING,)) -> bytes:
    """
    Wandelt einen rohen 802.11-Datenframe in einen Ethernet-II-Frame.

    :raises FrameError: wenn der Frame kein unverschlüsselter Datenframe mit LLC/SNAP
                        und einem der erlaubten EtherTypes ist
    """
    if len(frame) > MAXIMUM_FRAME_SIZE:
        raise FrameError("too-large")
    frame = strip_fcs(frame)
    if len(frame) < MINIMUM_DOT11_HEADER:
        raise FrameError("too-short")

    frame_control, flags = frame[0], frame[1]
    if frame_control & 0x03 != 0:
        raise FrameError("protocol-version")
    frame_type = (frame_control >> 2) & 0x03
    subtype = (frame_control >> 4) & 0x0F
    if frame_type != FRAME_TYPE_DATA:
        raise FrameError("not-data")
    if subtype & SUBTYPE_NO_DATA_FLAG:
        raise FrameError("no-payload")
    if flags & FLAG_PROTECTED:
        raise FrameError("encrypted")

    to_ds, from_ds = bool(flags & FLAG_TO_DS), bool(flags & FLAG_FROM_DS)
    if to_ds and from_ds:
        raise FrameError("four-address")
    address1, address2, address3 = frame[4:10], frame[10:16], frame[16:22]
    if not to_ds and not from_ds:
        # OCB/IBSS: so senden ITS-G5-Stationen
        destination, source = address1, address2
    elif to_ds:
        destination, source = address3, address2
    else:
        destination, source = address1, address3

    header_length = MINIMUM_DOT11_HEADER
    if subtype & SUBTYPE_QOS_FLAG:
        header_length += 2
        if flags & FLAG_ORDER:
            # HT-Control-Feld
            header_length += 4

    body = frame[header_length:]
    if len(body) < len(LLC_SNAP_HEADER) + 2:
        raise FrameError("no-llc")
    if body[:6] != LLC_SNAP_HEADER:
        raise FrameError("not-snap")
    ethertype = struct.unpack("!H", body[6:8])[0]
    if ethertype not in ethertypes:
        raise FrameError("other-ethertype")

    return destination + source + body[6:8] + body[8:]


def ethernet_to_dot11(frame: bytes, with_fcs: bool = True) -> bytes:
    """Gegenrichtung (für Tests/Simulation): Ethernet-II-Frame als 802.11-QoS-Datenframe im OCB-Stil."""
    if len(frame) < 14:
        raise FrameError("too-short")
    destination, source, ethertype, payload = frame[0:6], frame[6:12], frame[12:14], frame[14:]
    header = (
        bytes([0x88, 0x00])        # QoS Data, keine DS-Flags
        + bytes([0x00, 0x00])      # Duration
        + destination + source
        + BROADCAST                # BSSID: Wildcard (OCB)
        + bytes([0x00, 0x00])      # Sequence Control
        + bytes([0x00, 0x00])      # QoS Control
    )
    dot11 = header + LLC_SNAP_HEADER + ethertype + payload
    if with_fcs:
        dot11 += struct.pack("<I", zlib.crc32(dot11))
    return dot11


class Statistics:
    def __init__(self):
        self.received = 0
        self.forwarded = 0
        self.dropped = {}
        self.send_errors = 0

    def drop(self, reason: str):
        self.dropped[reason] = self.dropped.get(reason, 0) + 1

    def __str__(self):
        dropped = ", ".join(f"{reason}={count}" for reason, count in sorted(self.dropped.items())) or "-"
        return f"empfangen={self.received} weitergeleitet={self.forwarded} sendefehler={self.send_errors} verworfen: {dropped}"


class Bridge:
    def __init__(self, arguments):
        self.arguments = arguments
        self.statistics = Statistics()
        self.raw_socket = None
        self.last_report = time.monotonic()

    def open_interface(self):
        """Raw-Socket auf der Einspeise-Seite des veth-Paars; fehlt das Interface, später erneut versuchen."""
        try:
            raw_socket = socket.socket(socket.AF_PACKET, socket.SOCK_RAW)
            raw_socket.bind((self.arguments.interface, 0))
            self.raw_socket = raw_socket
            log.info("Einspeisung auf %s bereit", self.arguments.interface)
        except OSError as error:
            self.raw_socket = None
            log.warning("Interface %s nicht verfügbar (%s) – versuche es weiter", self.arguments.interface, error)

    def handle_frame(self, payload: bytes):
        self.statistics.received += 1
        try:
            ethernet = dot11_to_ethernet(payload)
        except FrameError as error:
            self.statistics.drop(str(error))
            return

        if self.raw_socket is None:
            self.open_interface()
        if self.raw_socket is None:
            self.statistics.send_errors += 1
            return
        try:
            self.raw_socket.send(ethernet)
            self.statistics.forwarded += 1
        except OSError as error:
            self.statistics.send_errors += 1
            log.warning("Senden auf %s fehlgeschlagen: %s", self.arguments.interface, error)
            self.raw_socket.close()
            self.raw_socket = None

    def report(self):
        now = time.monotonic()
        if now - self.last_report >= self.arguments.stats_interval:
            self.last_report = now
            log.info("%s", self.statistics)

    def run(self):
        # Erst hier importieren: die Frame-Funktionen sollen ohne paho testbar bleiben
        import paho.mqtt.client as mqtt

        broker = urlparse(self.arguments.broker)
        if broker.scheme not in ("mqtt", "mqtts") or not broker.hostname:
            raise SystemExit("--broker muss mqtt://host[:port] oder mqtts://host[:port] sein")
        use_tls = broker.scheme == "mqtts"
        port = broker.port or (8883 if use_tls else 1883)

        client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=self.arguments.client_id)
        if use_tls:
            client.tls_set(ca_certs=self.arguments.ca_file)
        if self.arguments.username:
            # Unter systemd zeigt die Variable immer auf das Credential – es muss aber nicht existieren
            password_file = Path(self.arguments.password_file) if self.arguments.password_file else None
            password = password_file.read_text().strip() if password_file and password_file.is_file() else None
            client.username_pw_set(self.arguments.username, password)
        client.reconnect_delay_set(min_delay=1, max_delay=30)

        def on_connect(client, userdata, flags, reason_code, properties):
            if reason_code.is_failure:
                log.error("Verbindung zum Broker abgelehnt: %s", reason_code)
                return
            log.info("Mit %s:%d verbunden, abonniere %s", broker.hostname, port, self.arguments.topic)
            client.subscribe(self.arguments.topic, qos=0)

        def on_subscribe(client, userdata, mid, reason_codes, properties):
            for reason_code in reason_codes:
                if reason_code.is_failure:
                    log.error("Abo von %s abgelehnt: %s", self.arguments.topic, reason_code)

        def on_disconnect(client, userdata, flags, reason_code, properties):
            log.warning("Verbindung zum Broker getrennt: %s", reason_code)

        def on_message(client, userdata, message):
            self.handle_frame(message.payload)

        def on_connect_fail(client, userdata):
            log.warning("Broker %s:%d nicht erreichbar – versuche es weiter", broker.hostname, port)

        client.on_connect = on_connect
        client.on_connect_fail = on_connect_fail
        client.on_subscribe = on_subscribe
        client.on_disconnect = on_disconnect
        client.on_message = on_message

        self.open_interface()
        client.connect_async(broker.hostname, port, keepalive=30)
        client.loop_start()

        stopping = []
        signal.signal(signal.SIGTERM, lambda *_: stopping.append(True))
        signal.signal(signal.SIGINT, lambda *_: stopping.append(True))
        while not stopping:
            time.sleep(1)
            self.report()
        client.loop_stop()
        client.disconnect()
        log.info("Beendet. %s", self.statistics)


def parse_arguments(argv):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    # Umgebungsvariablen als Vorgabe (compose/.env, systemd EnvironmentFile)
    environment = os.environ
    parser.add_argument("--broker", default=environment.get("ITS_MQTT_BROKER"),
                        help="mqtt://host[:port] oder mqtts://host[:port] (ITS_MQTT_BROKER)")
    parser.add_argument("--topic", default=environment.get("ITS_MQTT_TOPIC"),
                        help="Topic mit rohen 802.11-Frames, z.B. its/<node-id>/packet (ITS_MQTT_TOPIC)")
    parser.add_argument("--interface", default=environment.get("ITS_MQTT_INTERFACE", "its0-feed"),
                        help="Einspeise-Seite des veth-Paars (ITS_MQTT_INTERFACE, Default: its0-feed)")
    parser.add_argument("--client-id", default="", help="MQTT-Client-ID (Default: zufällig)")
    parser.add_argument("--username", default=environment.get("ITS_MQTT_USERNAME") or None,
                        help="MQTT-Benutzer, optional (ITS_MQTT_USERNAME)")
    parser.add_argument("--password-file", default=environment.get("ITS_MQTT_PASSWORD_FILE") or None,
                        help="Datei mit dem MQTT-Passwort, optional (ITS_MQTT_PASSWORD_FILE)")
    parser.add_argument("--ca-file", help="CA-Bundle für mqtts (Default: System-CAs)")
    parser.add_argument("--stats-interval", type=float, default=30.0, help="Statistik alle N Sekunden ins Log")
    arguments = parser.parse_args(argv)
    if not arguments.broker or not arguments.topic:
        parser.error("--broker und --topic (bzw. ITS_MQTT_BROKER und ITS_MQTT_TOPIC) sind erforderlich")
    return arguments


def main(argv=None):
    logging.basicConfig(level=logging.INFO, format="%(message)s", stream=sys.stdout)
    Bridge(parse_arguments(argv)).run()


if __name__ == "__main__":
    main()
