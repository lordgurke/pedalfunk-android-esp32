#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Stellt beim Replay (docs/rf-test.md) gegenüber, was gesendet wurde und was its0 und its-rx daraus gemacht haben.

Die Erwartung kommt aus dem pcap (über tshark): je BTP-Port die eindeutigen Nachrichten und die Wiederholungen
(gleiche GN-Quelle und Sequenznummer, die verwirft die Duplikaterkennung des GN-Routers), dazu Rahmen ohne BTP
wie GN-Beacons, die der Router selbst verarbeitet. Single-Hop-Rahmen (CAM) haben keine Sequenznummer und zählen
immer als eindeutig.
"""
import argparse
import json
import subprocess
import sys
from collections import Counter

PORT_NAMES = {'2001': 'CAM', '2002': 'DENM', '2003': 'MAPEM', '2004': 'SPATEM', '2006': 'IVIM', '2009': 'CPM'}
DECODED_KEYS = {'2001': 'cam', '2002': 'denm', '2003': 'mapem', '2004': 'spatem'}


def expected_from_pcap(path):
    command = ['tshark', '-r', path, '-T', 'fields', '-E', 'separator=|',
               '-e', 'geonw.src_pos.addr', '-e', 'geonw.seq_num', '-e', 'btpb.dstport']
    result = subprocess.run(command, capture_output=True, text=True)
    if result.returncode != 0:
        sys.exit(f'tshark: {result.stderr.strip()}')
    seen = set()
    unique = Counter()
    repeated = Counter()
    for line in result.stdout.splitlines():
        source, sequence, port = (line.split('|') + [''] * 3)[:3]
        port = port or 'ohne BTP'
        key = (source, sequence, port)
        if sequence and key in seen:
            repeated[port] += 1
        else:
            unique[port] += 1
        seen.add(key)
    return unique, repeated


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('pcap')
    parser.add_argument('metadata', help='<iq-datei>.json des Generators')
    parser.add_argument('stats_before', help='JSON-Zeile von its_rx_stats.py vor dem Senden')
    parser.add_argument('stats_after', help='JSON-Zeile von its_rx_stats.py nach dem Senden')
    parser.add_argument('rx_before', type=int, help='rx_packets von its0 vor dem Senden')
    parser.add_argument('rx_after', type=int, help='rx_packets von its0 nach dem Senden')
    arguments = parser.parse_args()

    with open(arguments.metadata, encoding='utf-8') as file:
        metadata = json.load(file)
    before = json.loads(arguments.stats_before)
    after = json.loads(arguments.stats_after)

    def delta(key):
        return after.get(key, 0) - before.get(key, 0)

    def port_delta(port):
        return after.get('ports', {}).get(port, 0) - before.get('ports', {}).get(port, 0)

    unique, repeated = expected_from_pcap(arguments.pcap)
    print(f'gesendet:               {metadata["frames"]} Rahmen ({metadata["rate"]}, aus {arguments.pcap})')
    print(f'angekommen an its0:     {arguments.rx_after - arguments.rx_before}')
    print(f'gezählt von its-rx:     {delta("frames")}')
    print()
    print(f'{"BTP-Port":<16} {"eindeutig":>9} {"Wiederh.":>9} {"an Port":>8} {"dekodiert":>9}')
    for port in sorted(set(unique) | set(repeated)):
        name = f'{port} {PORT_NAMES.get(port, "")}'.strip()
        arrived = '' if port == 'ohne BTP' else port_delta(port)
        decoded = delta(DECODED_KEYS[port]) if port in DECODED_KEYS else ''
        print(f'{name:<16} {unique[port]:>9} {repeated[port]:>9} {arrived:>8} {decoded:>9}')
    print()
    print(f'nicht dekodierbar:      {delta("undecodable")}')
    print(f'vom Router verworfen:   {delta("routerDrops")}')


if __name__ == '__main__':
    main()
