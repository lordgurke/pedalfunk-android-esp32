#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Stellt für Bench-Tests einen OpenTrafficMap-Node nach.

Liest GeoNetworking-Frames (Ethernet, z.B. von its-sim auf lo), verpackt sie als
rohe 802.11-Frames und veröffentlicht sie per MQTT – im selben Format wie die
Node-Firmware unter its/<node-id>/packet.
"""
import argparse
import logging
import socket
import sys
from urllib.parse import urlparse

import paho.mqtt.client as mqtt

from its_mqtt_bridge import ETHERTYPE_GEONETWORKING, FrameError, ethernet_to_dot11

log = logging.getLogger("fake-node")


def parse_arguments(argv):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--broker", required=True, help="mqtt://host[:port]")
    parser.add_argument("--topic", default="its/sim-node/packet")
    parser.add_argument("--interface", default="lo", help="Interface, auf dem its-sim sendet")
    parser.add_argument("--without-fcs", action="store_true", help="Frames ohne FCS veröffentlichen")
    return parser.parse_args(argv)


def main(argv=None):
    logging.basicConfig(level=logging.INFO, format="%(message)s", stream=sys.stdout)
    arguments = parse_arguments(argv)
    broker = urlparse(arguments.broker)
    if broker.scheme != "mqtt" or not broker.hostname:
        raise SystemExit("--broker muss mqtt://host[:port] sein")

    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
    client.reconnect_delay_set(min_delay=1, max_delay=10)
    client.connect_async(broker.hostname, broker.port or 1883, keepalive=30)
    client.loop_start()

    # Nur der Empfangspfad für GeoNetworking: auf lo kommt so jeder Frame genau einmal an
    sniffer = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(ETHERTYPE_GEONETWORKING))
    sniffer.bind((arguments.interface, ETHERTYPE_GEONETWORKING))
    log.info("Veröffentliche Frames von %s unter %s", arguments.interface, arguments.topic)

    published = 0
    while True:
        frame = sniffer.recv(4096)
        try:
            dot11 = ethernet_to_dot11(frame, with_fcs=not arguments.without_fcs)
        except FrameError:
            continue
        client.publish(arguments.topic, dot11, qos=0)
        published += 1
        if published % 100 == 0:
            log.info("%d Frames veröffentlicht", published)


if __name__ == "__main__":
    main()
