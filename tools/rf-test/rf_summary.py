#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Wertet den Monitor-Mitschnitt eines Labortests aus (docs/rf-test.md): Testrahmen mit gültiger und mit falscher FCS,
Pegel je Kette und Datenrate. Liest den Mitschnitt über tshark.

Rahmen mit falscher FCS werden über die Länge erkannt, weil ihre Absenderadresse selbst verfälscht sein kann.
"""
import argparse
import json
import statistics
import subprocess
import sys

FIELDS = ('frame.len', 'radiotap.length', 'radiotap.flags.badfcs', 'wlan.ta', 'radiotap.dbm_antsignal',
          'radiotap.datarate')


def is_true(value):
    # tshark gibt Wahrheitswerte je nach Version als "1" oder "True" aus
    return value.strip().lower() in ('1', 'true')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('pcap')
    parser.add_argument('metadata', help='<iq-datei>.json des Generators')
    parser.add_argument('--expected', type=float, default=0, help='Zahl der gesendeten Rahmen (Schätzung)')
    arguments = parser.parse_args()

    with open(arguments.metadata, encoding='utf-8') as file:
        metadata = json.load(file)
    command = ['tshark', '-r', arguments.pcap, '-T', 'fields', '-E', 'separator=|']
    for field in FIELDS:
        command += ['-e', field]
    result = subprocess.run(command, capture_output=True, text=True)
    if result.returncode != 0:
        sys.exit(f'tshark: {result.stderr.strip()}')

    good = bad = foreign = 0
    signals = []
    rates = {}
    for line in result.stdout.splitlines():
        frame_length, radiotap_length, bad_fcs, transmitter, antenna_signal, rate = (line.split('|') + [''] * 6)[:6]
        try:
            dot11_length = int(frame_length) - int(radiotap_length)
        except ValueError:
            continue
        if dot11_length != metadata['frame_length']:
            foreign += 1
        elif is_true(bad_fcs):
            bad += 1
        elif transmitter == metadata['source_mac']:
            good += 1
            rates[rate] = rates.get(rate, 0) + 1
            values = [int(value) for value in antenna_signal.split(',') if value]
            if values:
                signals.append(values)
        else:
            foreign += 1

    share = f' ({good / arguments.expected * 100:.0f} % von ~{arguments.expected:.0f} gesendeten)' if arguments.expected else ''
    print(f'Testrahmen mit gültiger FCS: {good}{share}')
    print(f'Testrahmen mit FCS-Fehler:   {bad}')
    print(f'andere Rahmen:               {foreign}')
    if signals:
        medians = [int(statistics.median(column)) for column in zip(*signals)]
        print(f'Pegel (Median, dBm):         gesamt {medians[0]}, je Kette {medians[1:]}')
    if rates:
        print(f'Datenrate (Mbit/s):          {", ".join(f"{rate}: {count}" for rate, count in sorted(rates.items()))}')


if __name__ == '__main__':
    main()
