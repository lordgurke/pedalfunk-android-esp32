#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""Tests für pfusb2pcap: Zeitbezug, Radiotap und Linktypen."""
import contextlib
import io
import os
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "esp-sim"))
import pfusb2pcap as converter
from usb_stream import (CAPTURE_MAGIC, encode_frame, encode_position, encode_status)

# Ein 802.11-QoS-Datenrahmen an Broadcast mit LLC/SNAP und EtherType 0x8947
FRAME = bytes.fromhex(
    "88000000" + "ffffffffffff" + "02a1b2c3d4e5" + "ffffffffffff" + "0000" + "0000"
) + bytes.fromhex("aaaa03000000" "8947") + bytes(range(40))


def capture(blocks) -> bytes:
    """blocks: Folge von (Blockzeit in s, Bytes)"""
    content = bytearray(CAPTURE_MAGIC)
    for seconds, data in blocks:
        content += struct.pack("<QI", round(seconds * 1e6), len(data)) + data
    return bytes(content)


def read_pcap(path):
    data = Path(path).read_bytes()
    magic, _major, _minor, _zone, _sig, _snap, link_type = struct.unpack_from("<IHHiIII", data, 0)
    assert magic == 0xa1b2c3d4
    frames, offset = [], 24
    while offset < len(data):
        seconds, micros, captured, original = struct.unpack_from("<IIII", data, offset)
        offset += 16
        frames.append((seconds + micros / 1e6, data[offset:offset + captured]))
        assert captured == original
        offset += captured
    return link_type, frames


class Pfusb2PcapTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.mkdtemp()
        self.target = os.path.join(self.directory, "out.pcap")

    def tearDown(self):
        for name in os.listdir(self.directory):
            os.unlink(os.path.join(self.directory, name))
        os.rmdir(self.directory)

    def convert(self, content, *arguments):
        source = os.path.join(self.directory, "in.pfusb")
        Path(source).write_bytes(content)
        argv = sys.argv
        sys.argv = ["pfusb2pcap.py", source, self.target, *arguments]
        try:
            # Der Bericht des Werkzeugs gehört nicht in die Testausgabe
            with contextlib.redirect_stdout(io.StringIO()):
                converter.main()
        finally:
            sys.argv = argv
        return read_pcap(self.target)

    def test_radiotap_carries_signal_and_frequency(self):
        content = capture([
            (0.0, encode_status(firmware=(0, 2, 0), channel_mhz=5900, esp_time_micros=1_000_000)),
            (1.0, encode_frame(FRAME, 2_000_000, -71, False)),
        ])
        link_type, frames = self.convert(content)
        self.assertEqual(converter.LINK_TYPE_RADIOTAP, link_type)
        self.assertEqual(1, len(frames))
        header = frames[0][1][:converter.RADIOTAP_LENGTH]
        version, pad, length, present, frequency, flags, signal = struct.unpack("<BBHIHHb", header)
        self.assertEqual((0, 0, converter.RADIOTAP_LENGTH), (version, pad, length))
        self.assertEqual(converter.RADIOTAP_PRESENT, present)
        self.assertEqual(5900, frequency)
        self.assertEqual(converter.CHANNEL_FLAGS, flags)
        self.assertEqual(-71, signal)
        # Dahinter steht der Rahmen unverändert
        self.assertEqual(FRAME, frames[0][1][converter.RADIOTAP_LENGTH:])

    def test_without_radiotap_the_frame_stands_alone(self):
        content = capture([(0.5, encode_frame(FRAME, 100, -60, False))])
        link_type, frames = self.convert(content, "--no-radiotap")
        self.assertEqual(converter.LINK_TYPE_IEEE802_11, link_type)
        self.assertEqual([FRAME], [frame for _time, frame in frames])

    def test_positions_give_wall_clock_time(self):
        # Die Uhr des Schreibers zählt ab 1000 s, die Uhrzeit liegt bei 1792858070 s
        clock_ms = 1_792_858_070_000
        content = capture([
            (1000.0, encode_status(esp_time_micros=500_000_000)),
            (1000.0, encode_position(1_000_000_000, 51.27, 7.19, clock_time_ms=clock_ms)),
            (1002.0, encode_frame(FRAME, 502_000_000, -80, False)),
        ])
        _link_type, frames = self.convert(content)
        # Der Rahmen kam 2 s nach der Position, also 2 s nach deren Uhrzeit
        self.assertAlmostEqual(clock_ms / 1e3 + 2.0, frames[0][0], places=2)

    def test_without_positions_time_starts_at_capture_begin(self):
        content = capture([
            (0.0, encode_status(esp_time_micros=10_000_000)),
            (3.0, encode_frame(FRAME, 13_000_000, -80, False)),
        ])
        _link_type, frames = self.convert(content)
        self.assertAlmostEqual(3.0, frames[0][0], places=2)

    def test_esp_clock_sorts_frames_buffered_in_one_block(self):
        """
        Rückstau beim Anstecken: Drei Rahmen kommen gemeinsam in einem Block, ihre ESP-Zeiten
        liegen aber Sekunden auseinander – die Reihenfolge und die Abstände müssen stimmen.
        """
        backlog = (encode_frame(FRAME, 7_000_000, -70, False)
                   + encode_frame(FRAME, 5_000_000, -71, False)
                   + encode_frame(FRAME, 6_000_000, -72, False))
        content = capture([
            (10.0, encode_status(esp_time_micros=10_000_000)),
            (10.5, backlog),
        ])
        _link_type, frames = self.convert(content)
        times = [round(time, 2) for time, _frame in frames]
        self.assertEqual([5.0, 6.0, 7.0], times)

    def test_broken_records_are_skipped(self):
        good = encode_frame(FRAME, 1_000_000, -70, False)
        damaged = bytearray(encode_frame(FRAME, 2_000_000, -70, False))
        # CRC zerstören (das Byte vor dem Trennzeichen)
        damaged[-2] ^= 0xFF
        content = capture([(0.0, good + bytes(damaged))])
        _link_type, frames = self.convert(content)
        self.assertEqual(1, len(frames))

    def test_record_split_across_blocks_is_reassembled(self):
        record = encode_frame(FRAME, 1_000_000, -70, False)
        content = capture([(0.0, record[:10]), (0.1, record[10:])])
        _link_type, frames = self.convert(content)
        self.assertEqual(1, len(frames))
        self.assertEqual(FRAME, frames[0][1][converter.RADIOTAP_LENGTH:])

    def test_foreign_file_is_rejected(self):
        with self.assertRaises(ValueError):
            self.convert(b"NOTPFUSB" + bytes(20))


if __name__ == "__main__":
    unittest.main()
