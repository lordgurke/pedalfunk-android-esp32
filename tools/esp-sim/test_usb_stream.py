#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""Tests für das USB-Protokoll des ESP32-Empfängers (ohne Hardware, ohne paho)."""
import json
import struct
import unittest
import zlib

from usb_stream import (
    CAPTURE_MAGIC,
    DIAGNOSTICS_FIELDS,
    VECTORS_FILE,
    CaptureWriter,
    _cobs_examples,
    build_vectors,
    cobs_decode,
    cobs_encode,
    has_valid_fcs,
    read_capture,
    TRANSMIT_FIELDS,
    encode_status)


def decode_record(encoded: bytes):
    """Gegenprobe: Typ und Nutzlast aus einem Datensatz der Leitung"""
    assert encoded.endswith(b"\x00") and b"\x00" not in encoded[:-1]
    record = cobs_decode(encoded[:-1])
    content, crc = record[:-4], struct.unpack("<I", record[-4:])[0]
    assert zlib.crc32(content) == crc
    return content[0], content[1:]


class Cobs(unittest.TestCase):
    def test_examples_from_literature(self):
        for data, encoded in _cobs_examples():
            with self.subTest(data=data[:4].hex()):
                self.assertEqual(cobs_encode(data), encoded)
                self.assertEqual(cobs_decode(encoded), data)

    def test_round_trip_over_block_boundaries(self):
        for length in (0, 1, 253, 254, 255, 508, 509, 1000):
            for pattern in (bytes(length), bytes(i % 251 + 1 for i in range(length)), bytes(i % 3 for i in range(length))):
                encoded = cobs_encode(pattern)
                self.assertNotIn(0, encoded)
                self.assertEqual(cobs_decode(encoded), pattern)

    def test_rejects_broken_encoding(self):
        for broken in (b"\x00", b"\x05\x11\x22", b"\x03\x11\x00"):
            with self.assertRaises(ValueError):
                cobs_decode(broken)


class Vectors(unittest.TestCase):
    def test_file_is_up_to_date(self):
        # Sonst prüfen C++ und Python gegen etwas anderes als das, was esp-sim sendet
        self.assertEqual(json.loads(VECTORS_FILE.read_text()), build_vectors())

    def test_frames_decode_to_their_fields(self):
        for vector in build_vectors()["frames"]:
            record_type, payload = decode_record(bytes.fromhex(vector["encoded"]))
            self.assertEqual(record_type, 0x01)
            esp_time, rssi, flags = struct.unpack("<QbB", payload[:10])
            self.assertEqual((esp_time, rssi, bool(flags & 1)), (vector["espTimeMicros"], vector["rssiDbm"], vector["hasFcs"]))
            self.assertEqual(payload[10:].hex(), vector["frame"])
            self.assertEqual(has_valid_fcs(payload[10:]), vector["hasFcs"])

    def test_status_decodes_to_its_fields(self):
        for vector in build_vectors()["status"]:
            record_type, payload = decode_record(bytes.fromhex(vector["encoded"]))
            self.assertEqual(record_type, 0x02)
            fields = struct.unpack_from("<BBBBHBIIIQ", payload)
            self.assertEqual(fields, (vector["protocolVersion"], *vector["firmware"], vector["channelMhz"],
                                      1 if vector["radioReady"] else 0, vector["receivedFrames"], vector["queueFull"],
                                      vector["usbFull"], vector["espTimeMicros"]))
            diagnostics = vector.get("diagnostics")
            minimum = vector.get("minAppVersionCode")
            transmit = vector.get("transmit")
            mode = vector.get("mode")
            send_error = vector.get("sendError")
            tx_done = vector.get("txDone")
            expected_length = (27 + (20 if diagnostics else 0) + (4 if minimum is not None else 0)
                               + (32 if transmit else 0) + (6 if mode else 0) + (4 if send_error else 0)
                               + (8 if tx_done else 0))
            self.assertEqual(len(payload), expected_length)
            if diagnostics:
                self.assertEqual(struct.unpack_from("<IIIII", payload, 27),
                                 tuple(diagnostics[name] for name in DIAGNOSTICS_FIELDS))
            if minimum is not None:
                self.assertEqual(struct.unpack_from("<I", payload, 47)[0], minimum)
            if transmit:
                capable, enabled, permille = struct.unpack_from("<BBH", payload, 51)
                self.assertEqual((bool(capable), bool(enabled), permille),
                                 (transmit["capable"], transmit["enabled"], transmit["channelBusyPermille"]))
                self.assertEqual(struct.unpack_from("<IIIIII", payload, 55),
                                 tuple(transmit[name] for name in TRANSMIT_FIELDS))
            if send_error:
                # Hinter Sendeteil (ab 51, 32 Byte) und Betriebsart (6 Byte)
                self.assertEqual(struct.unpack_from("<HH", payload, 89),
                                 (send_error["first"], send_error["last"]))
            if tx_done:
                self.assertEqual(struct.unpack_from("<II", payload, 93),
                                 (tx_done["success"], tx_done["failed"]))

    def test_transmit_frames_decode_to_the_raw_frame(self):
        for vector in build_vectors()["txFrames"]:
            record_type, payload = decode_record(bytes.fromhex(vector["encoded"]))
            self.assertEqual(record_type, 0x81)
            self.assertEqual(payload.hex(), vector["frame"])

    def test_transmit_control_decodes_to_the_flag(self):
        for vector in build_vectors()["txControls"]:
            record_type, payload = decode_record(bytes.fromhex(vector["encoded"]))
            self.assertEqual(record_type, 0x82)
            self.assertEqual(len(payload), 1)
            self.assertEqual(bool(payload[0]), vector["enabled"])

    def test_transmit_block_needs_the_blocks_before_it(self):
        with self.assertRaises(ValueError):
            encode_status(transmit=dict(capable=True, enabled=True, channelBusyPermille=0, framesSent=0,
                                        sendErrors=0, rejectedDisabled=0, rejectedTooSoon=0,
                                        rejectedDutyCycle=0, rejectedLength=0))


class Capture(unittest.TestCase):
    def test_round_trip_with_times(self):
        import io
        now = [100.0]
        output = io.BytesIO()
        writer = CaptureWriter(output, clock=lambda: now[0])
        writer.write(b"\x00\x01")
        now[0] += 0.25
        writer.write(bytes(300))
        data = output.getvalue()
        self.assertTrue(data.startswith(CAPTURE_MAGIC))
        self.assertEqual(read_capture(data), [(0, b"\x00\x01"), (250_000, bytes(300))])

    def test_rejects_foreign_and_truncated_files(self):
        with self.assertRaises(ValueError):
            read_capture(b"PK\x03\x04")
        with self.assertRaises(ValueError):
            read_capture(CAPTURE_MAGIC + struct.pack("<QI", 0, 10) + b"kurz")


if __name__ == "__main__":
    unittest.main()
