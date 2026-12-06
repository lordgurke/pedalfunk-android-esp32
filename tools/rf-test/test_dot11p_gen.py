#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""Tests für den 802.11a/p-Testsender gegen das Rechenbeispiel aus IEEE 802.11, Annex I (SIGNAL, 36 Mbit/s)."""
import os
import struct
import tempfile
import unittest
import zlib

import numpy as np

import dot11p_gen as gen


def bit_string(bits):
    return ''.join(str(int(bit)) for bit in bits)


class AnnexExampleTest(unittest.TestCase):
    # RATE 36 Mbit/s (1011), LENGTH 100 Byte
    SIGNAL = '101100010011000000000000'
    SIGNAL_CODED = '110100011010000100000010001111100111000000000000'
    SIGNAL_INTERLEAVED = '100101001101000000010100100000110010010010010100'

    def test_signal_field(self):
        self.assertEqual(bit_string(gen.signal_bits([1, 0, 1, 1], 100)), self.SIGNAL)

    def test_convolutional_code(self):
        coded = gen.convolutional_encode(gen.signal_bits([1, 0, 1, 1], 100))
        self.assertEqual(bit_string(coded), self.SIGNAL_CODED)

    def test_interleaver(self):
        coded = np.array([int(bit) for bit in self.SIGNAL_CODED], dtype=np.uint8)
        self.assertEqual(bit_string(gen.interleave(coded, 48, 1)), self.SIGNAL_INTERLEAVED)


class SequenceTest(unittest.TestCase):
    def test_scrambler_all_ones(self):
        self.assertEqual(bit_string(gen.scrambler_bits([1] * 7, 16)), '0000111011110010')

    def test_pilot_polarity(self):
        self.assertEqual(list(gen.PILOT_POLARITY[:16]), [1, 1, 1, 1, -1, -1, -1, 1, -1, -1, -1, -1, 1, 1, -1, 1])

    def test_interleaver_is_permutation(self):
        for coded_bits, bits_per_subcarrier in ((48, 1), (96, 2), (192, 4)):
            with self.subTest(coded_bits=coded_bits):
                # Jedes Eingangsbit landet auf genau einer eigenen Ausgangsposition
                marked = np.zeros(coded_bits, dtype=np.uint8)
                for iFor1 in range(coded_bits):
                    single = np.zeros(coded_bits, dtype=np.uint8)
                    single[iFor1] = 1
                    marked += gen.interleave(single, coded_bits, bits_per_subcarrier)
                self.assertTrue(np.all(marked == 1))


class FrameTest(unittest.TestCase):
    SOURCE = bytes([0x02, 0, 0, 0, 0xbe, 0xef])

    def test_mac_frame(self):
        frame = gen.mac_frame(self.SOURCE, 7, b'\x01\x02')
        self.assertEqual(frame[:2], b'\x88\x00')
        self.assertEqual(frame[4:10], b'\xff' * 6)
        self.assertEqual(frame[10:16], self.SOURCE)
        self.assertEqual(frame[16:22], b'\xff' * 6)
        self.assertEqual(struct.unpack('<H', frame[22:24])[0] >> 4, 7)
        self.assertEqual(frame[26:34], bytes.fromhex('aaaa030000008947'))
        self.assertEqual(struct.unpack('<I', frame[-4:])[0], zlib.crc32(frame[:-4]) & 0xffffffff)

    def test_ppdu_length(self):
        psdu = gen.mac_frame(self.SOURCE, 0, bytes.fromhex(gen.CAM_HEX))
        # Präambel 320, SIGNAL 80, je DATA-Symbol 80 Abtastungen; BPSK 1/2 trägt 24 Bit je Symbol
        data_symbols = -(-(16 + 8 * len(psdu) + 6) // 24)
        self.assertEqual(len(gen.ppdu(psdu, 'bpsk')), 320 + 80 * (1 + data_symbols))

    def test_power_of_fields_matches(self):
        waveform = gen.ppdu(gen.mac_frame(self.SOURCE, 0, b'\x00' * 20), 'qpsk')
        short, long_, rest = waveform[:160], waveform[160:320], waveform[320:]
        power = [np.mean(np.abs(part) ** 2) for part in (short, long_, rest)]
        self.assertAlmostEqual(power[0] / power[1], 1.0, delta=0.05)
        self.assertAlmostEqual(power[2] / power[1], 1.0, delta=0.1)


class PcapTest(unittest.TestCase):
    def write_pcap(self, frames, link_type=105):
        handle, path = tempfile.mkstemp(suffix='.pcap')
        with os.fdopen(handle, 'wb') as file:
            file.write(struct.pack('<IHHiIII', 0xa1b2c3d4, 2, 4, 0, 0, 65535, link_type))
            for frame in frames:
                file.write(struct.pack('<IIII', 0, 0, len(frame), len(frame)) + frame)
        self.addCleanup(os.remove, path)
        return path

    def test_read_frames(self):
        frames = [b'\x88\x00' + bytes(30), b'\x88\x00' + bytes(range(50))]
        self.assertEqual(gen.read_pcap_frames(self.write_pcap(frames)), frames)

    def test_reject_other_link_type(self):
        with self.assertRaises(ValueError):
            gen.read_pcap_frames(self.write_pcap([bytes(40)], link_type=1))

    def test_fcs_appended_once(self):
        frame = b'\x88\x00' + bytes(range(40))
        with_fcs = gen.with_fcs(frame)
        self.assertEqual(len(with_fcs), len(frame) + 4)
        self.assertEqual(struct.unpack('<I', with_fcs[-4:])[0], zlib.crc32(frame) & 0xffffffff)
        self.assertEqual(gen.with_fcs(with_fcs), with_fcs)


if __name__ == '__main__':
    unittest.main()
