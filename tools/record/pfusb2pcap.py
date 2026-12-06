#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Wandelt einen USB-Mitschnitt des ESP32 (.pfusb, docs/esp32.md) in ein pcap für Wireshark.

    tools/record/pfusb2pcap.py <mitschnitt.pfusb> <ziel.pcap> [--no-radiotap]

Vorgabe ist Linktyp 127 (Radiotap): Dann zeigt Wireshark die Signalstärke je Rahmen
(wlan_radio.signal_dbm) und die Frequenz, man kann also nach Pegel filtern und ihn als Spalte
oder IO-Graph auswerten. Mit --no-radiotap entsteht Linktyp 105 (rohes 802.11), wie es
mqtt_capture.py schreibt.

Zeiten: Die Blöcke tragen die monotone Uhr des Schreibers. Rahmen werden über die ESP-Zeit darauf
bezogen (Versatz aus den Statusdatensätzen, Median) – das sortiert auch den Rückstau beim Anstecken
richtig ein. Auf echte Uhrzeit kommt die Spur über die Positionsdatensätze (Typ 0x11), die beides
tragen; ohne die beginnt das pcap bei 1970 und nur die Abstände stimmen.

Die Positionen landen nicht im pcap – pcap kann sie nicht tragen. Für die Spur und die Abstände je
Sender dient its-record-report (tools/record/report.sh, docs/mitschnitt.md).
"""
import argparse
import struct
import sys
import zlib
from pathlib import Path

# Das USB-Protokoll steht an einer Stelle (docs/esp32.md)
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "esp-sim"))
from usb_stream import (POSITION_FORMAT, STATUS_FORMAT, TYPE_FRAME, TYPE_POSITION, TYPE_STATUS,
                        cobs_decode, read_capture)

LINK_TYPE_IEEE802_11 = 105
LINK_TYPE_RADIOTAP = 127
# Radiotap mit Kanal (Bit 3) und Signal in dBm (Bit 5); 8 Byte Kopf + 4 Byte Kanal + 1 Byte Pegel
RADIOTAP_PRESENT = (1 << 3) | (1 << 5)
RADIOTAP_LENGTH = 13
# 5-GHz-Band, OFDM
CHANNEL_FLAGS = 0x0140


def radiotap(frequency_mhz: int, rssi_dbm: int) -> bytes:
    return struct.pack("<BBHIHHb", 0, 0, RADIOTAP_LENGTH, RADIOTAP_PRESENT,
                       frequency_mhz, CHANNEL_FLAGS, rssi_dbm)


def records_with_block_time(data: bytes):
    """Datensätze des Mitschnitts als (Blockzeit in s, Typ, Nutzlast)"""
    pending = b""
    for micros, block in read_capture(data):
        pending += block
        # Nur bis zum letzten Trennzeichen zerlegen; der Rest geht in den nächsten Block
        if b"\x00" not in pending:
            continue
        complete, _, pending = pending.rpartition(b"\x00")
        for part in complete.split(b"\x00"):
            if not part:
                continue
            try:
                record = cobs_decode(part)
            except ValueError:
                continue
            if len(record) < 5 or zlib.crc32(record[:-4]) != struct.unpack("<I", record[-4:])[0]:
                continue
            yield micros / 1e6, record[0], record[1:-4]


def median(values):
    return sorted(values)[len(values) // 2]


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("source", help="Mitschnitt (.pfusb)")
    parser.add_argument("target", help="zu schreibendes pcap")
    parser.add_argument("--no-radiotap", action="store_true",
                        help="Linktyp 105 statt 127, also ohne Signalstärke")
    arguments = parser.parse_args()

    records = list(records_with_block_time(Path(arguments.source).read_bytes()))
    frames, esp_offsets, clock_offsets, channel_mhz, status_count = [], [], [], 5900, 0
    for block_time, record_type, payload in records:
        if record_type == TYPE_FRAME and len(payload) >= 10:
            esp_micros, rssi, _flags = struct.unpack_from("<QbB", payload, 0)
            frames.append((esp_micros / 1e6, block_time, rssi, payload[10:]))
        elif record_type == TYPE_STATUS and len(payload) >= struct.calcsize(STATUS_FORMAT):
            fields = struct.unpack_from(STATUS_FORMAT, payload, 0)
            channel_mhz = fields[4]
            esp_offsets.append(block_time - fields[9] / 1e6)
            status_count += 1
        elif record_type == TYPE_POSITION and len(payload) >= struct.calcsize(POSITION_FORMAT):
            fields = struct.unpack_from(POSITION_FORMAT, payload, 0)
            writer_micros, clock_ms = fields[0], fields[7]
            if clock_ms:
                clock_offsets.append(clock_ms / 1e3 - writer_micros / 1e6)

    esp_offset = median(esp_offsets) if esp_offsets else None
    clock_offset = median(clock_offsets) if clock_offsets else 0.0

    stamped = []
    for esp_seconds, block_time, rssi, frame in frames:
        writer_time = esp_seconds + esp_offset if esp_offset is not None else block_time
        stamped.append((writer_time + clock_offset, rssi, frame))
    stamped.sort(key=lambda item: item[0])

    link_type = LINK_TYPE_IEEE802_11 if arguments.no_radiotap else LINK_TYPE_RADIOTAP
    with open(arguments.target, "wb") as out:
        out.write(struct.pack("<IHHiIII", 0xa1b2c3d4, 2, 4, 0, 0, 262144, link_type))
        for time_seconds, rssi, frame in stamped:
            payload = frame if arguments.no_radiotap else radiotap(channel_mhz, rssi) + frame
            seconds = int(time_seconds)
            micros = int(round((time_seconds - seconds) * 1e6))
            out.write(struct.pack("<IIII", seconds, micros, len(payload), len(payload)) + payload)

    print(f"{len(stamped)} Rahmen -> {arguments.target} (Linktyp {link_type}, Kanal {channel_mhz} MHz)")
    print(f"Zeitbezug: ESP-Uhr über {status_count} Status"
          + (f", Uhrzeit über {len(clock_offsets)} Positionen" if clock_offsets
             else ", keine Uhrzeit (keine Positionen) – pcap beginnt bei 1970"))


if __name__ == "__main__":
    main()
