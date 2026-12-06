#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""Tests für die 802.11-<->Ethernet-Umsetzung der MQTT-Brücke (ohne Netzwerk, ohne paho)."""
import struct
import unittest
import zlib

from its_mqtt_bridge import (
    BROADCAST,
    LLC_SNAP_HEADER,
    FrameError,
    dot11_to_ethernet,
    ethernet_to_dot11,
    strip_fcs,
)

SOURCE = bytes.fromhex("02a1b2c3d4e5")
BSSID = bytes([0xFF] * 6)
GEONET = bytes.fromhex("8947")
PAYLOAD = bytes(range(64))
ETHERNET = BROADCAST + SOURCE + GEONET + PAYLOAD


def dot11(frame_control=0x88, flags=0x00, address1=BROADCAST, address2=SOURCE, address3=BSSID,
          extra_header=b"\x00\x00", body=LLC_SNAP_HEADER + GEONET + PAYLOAD):
    return bytes([frame_control, flags, 0, 0]) + address1 + address2 + address3 + b"\x00\x00" + extra_header + body


def with_fcs(frame):
    return frame + struct.pack("<I", zlib.crc32(frame))


class Dot11ToEthernet(unittest.TestCase):
    def assertRejected(self, frame, reason):
        with self.assertRaises(FrameError) as context:
            dot11_to_ethernet(frame)
        self.assertEqual(str(context.exception), reason)

    def test_qos_data_without_fcs(self):
        self.assertEqual(dot11_to_ethernet(dot11()), ETHERNET)

    def test_qos_data_with_fcs(self):
        self.assertEqual(dot11_to_ethernet(with_fcs(dot11())), ETHERNET)

    def test_plain_data_frame(self):
        self.assertEqual(dot11_to_ethernet(dot11(frame_control=0x08, extra_header=b"")), ETHERNET)

    def test_qos_with_ht_control(self):
        frame = dot11(flags=0x80, extra_header=b"\x00\x00" + b"\x00" * 4)
        self.assertEqual(dot11_to_ethernet(frame), ETHERNET)

    def test_from_ds_takes_source_from_address3(self):
        frame = dot11(flags=0x02, address2=BSSID, address3=SOURCE)
        self.assertEqual(dot11_to_ethernet(frame), ETHERNET)

    def test_to_ds_takes_destination_from_address3(self):
        frame = dot11(flags=0x01, address1=BSSID, address3=BROADCAST)
        self.assertEqual(dot11_to_ethernet(frame), ETHERNET)

    def test_round_trip(self):
        for fcs in (True, False):
            self.assertEqual(dot11_to_ethernet(ethernet_to_dot11(ETHERNET, with_fcs=fcs)), ETHERNET)

    def test_rejects_non_data_frames(self):
        self.assertRejected(dot11(frame_control=0x80), "not-data")       # Beacon
        self.assertRejected(dot11(frame_control=0xD4), "not-data")       # ACK-artig (Control)
        self.assertRejected(dot11(frame_control=0xC8), "no-payload")     # QoS Null

    def test_rejects_encrypted_and_four_address(self):
        self.assertRejected(dot11(flags=0x40), "encrypted")
        self.assertRejected(dot11(flags=0x03), "four-address")

    def test_rejects_foreign_payload(self):
        self.assertRejected(dot11(body=LLC_SNAP_HEADER + bytes.fromhex("0800") + PAYLOAD), "other-ethertype")
        self.assertRejected(dot11(body=bytes.fromhex("e0e003") + PAYLOAD), "not-snap")
        self.assertRejected(dot11(body=LLC_SNAP_HEADER), "no-llc")

    def test_rejects_garbage(self):
        self.assertRejected(b"", "too-short")
        self.assertRejected(b"\x88" * 10, "too-short")
        self.assertRejected(bytes(5000), "too-large")
        self.assertRejected(dot11(frame_control=0x89), "protocol-version")

    def test_never_raises_anything_but_frame_error(self):
        # Abgeschnittene Frames jeder Länge dürfen die Brücke nicht umwerfen
        frame = with_fcs(dot11())
        for iFor1 in range(len(frame)):
            try:
                dot11_to_ethernet(frame[:iFor1])
            except FrameError:
                pass

    def test_strip_fcs_keeps_frames_without_fcs(self):
        self.assertEqual(strip_fcs(dot11()), dot11())
        self.assertEqual(strip_fcs(with_fcs(dot11())), dot11())


if __name__ == "__main__":
    unittest.main()
