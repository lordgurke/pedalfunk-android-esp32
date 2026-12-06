#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Schneidet rohe 802.11-Rahmen eines entfernten Empfängers per MQTT als pcap mit (Linktyp 105), z.B. vom
OpenTrafficMap-Node. Die Rahmen lassen sich danach mit `rf-test.sh replay` per HackRF in die eigene Karte senden.

Nur lesend: genau ein Topic ohne Wildcards, es wird nichts veröffentlicht. Läuft im Image der MQTT-Brücke
(cits-bicycle/mqtt-bridge, enthält paho) und liest dieselben Variablen wie die Brücke:
ITS_MQTT_BROKER, ITS_MQTT_TOPIC, ITS_MQTT_USERNAME, dazu die Passwortdatei.
"""
import argparse
import os
import struct
import sys
import threading
import time
from pathlib import Path
from urllib.parse import urlparse

LINK_TYPE_IEEE802_11 = 105


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('output', help='pcap-Datei')
    parser.add_argument('--seconds', type=float, default=120, help='Dauer des Mitschnitts')
    parser.add_argument('--password-file', default='/run/mqtt-password')
    arguments = parser.parse_args()

    # Erst hier importieren: --help soll auch ohne paho funktionieren
    import paho.mqtt.client as mqtt

    broker = urlparse(os.environ.get('ITS_MQTT_BROKER', ''))
    topic = os.environ.get('ITS_MQTT_TOPIC', '')
    if broker.scheme not in ('mqtt', 'mqtts') or not broker.hostname or not topic:
        sys.exit('ITS_MQTT_BROKER (mqtt[s]://host[:port]) und ITS_MQTT_TOPIC müssen gesetzt sein')
    if '#' in topic or '+' in topic:
        sys.exit('Wildcards im Topic sind nicht erlaubt')
    use_tls = broker.scheme == 'mqtts'
    port = broker.port or (8883 if use_tls else 1883)

    subscribed = threading.Event()
    lengths = []
    output = open(arguments.output, 'wb')
    output.write(struct.pack('<IHHiIII', 0xa1b2c3d4, 2, 4, 0, 0, 65535, LINK_TYPE_IEEE802_11))

    def on_connect(client, userdata, flags, reason_code, properties):
        if reason_code.is_failure:
            print(f'Verbindung zum Broker abgelehnt: {reason_code}', file=sys.stderr)
            return
        client.subscribe(topic, qos=0)

    def on_subscribe(client, userdata, mid, reason_codes, properties):
        if any(reason_code.is_failure for reason_code in reason_codes):
            print(f'Abo von {topic} abgelehnt', file=sys.stderr)
            return
        subscribed.set()

    def on_message(client, userdata, message):
        now = time.time()
        frame = message.payload
        output.write(struct.pack('<IIII', int(now), int(now % 1 * 1e6), len(frame), len(frame)) + frame)
        lengths.append(len(frame))

    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
    if use_tls:
        client.tls_set()
    username = os.environ.get('ITS_MQTT_USERNAME')
    if username:
        client.username_pw_set(username, Path(arguments.password_file).read_text().strip())
    client.on_connect = on_connect
    client.on_subscribe = on_subscribe
    client.on_message = on_message
    client.connect(broker.hostname, port, keepalive=30)
    client.loop_start()
    if not subscribed.wait(20):
        client.loop_stop()
        sys.exit('kein Abo nach 20 s')
    print(f'Abo von {topic} läuft, {arguments.seconds:.0f} s', flush=True)
    time.sleep(arguments.seconds)
    client.loop_stop()
    client.disconnect()
    output.close()
    print(f'{len(lengths)} Rahmen mitgeschnitten, {min(lengths, default=0)}–{max(lengths, default=0)} Byte')


if __name__ == '__main__':
    main()
