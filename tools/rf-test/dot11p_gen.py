#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
802.11a/p-Testsender für den Labortest der Funkkarte am Kabel (docs/rf-test.md).

Erzeugt OFDM-Rahmen als int8-IQ für `hackrf_transfer -t`. Die Abtastrate ist gleich der Kanalbreite
(10 MHz → 10 MS/s, 20 MHz → 20 MS/s); der LO-Durchschlag des HackRF fällt damit auf den unbelegten
DC-Unterträger. Die Rahmen sehen aus wie ITS-G5: QoS-Data an Broadcast mit Wildcard-BSSID, LLC/SNAP mit
EtherType 0x8947 und einer echten CAM als Nutzlast – so nimmt its0 sie auch im OCB-Betrieb an.
Mit --pcap werden stattdessen echte, mitgeschnittene Rahmen bitgleich gesendet (je einmal, FCS wird ergänzt).

Neben die IQ-Datei kommt <datei>.json mit Rahmenzahl, Dauer und Länge, das liest rf-test.sh.
"""
import argparse
import json
import struct
import zlib

import numpy as np

# RATE-Bits R1..R4 (in Sendereihenfolge) und Bits je Unterträger, nur Coderate 1/2 (keine Punktierung)
RATES = {
    'bpsk': ([1, 1, 0, 1], 1),
    'qpsk': ([0, 1, 0, 1], 2),
    'qam16': ([1, 0, 0, 1], 4),
}
PILOT_SUBCARRIERS = (-21, -7, 7, 21)
PILOT_VALUES = np.array([1, 1, 1, -1], dtype=complex)
DATA_SUBCARRIERS = [k for k in range(-26, 27) if k != 0 and k not in PILOT_SUBCARRIERS]

STF_SIGNS = {-24: 1, -20: -1, -16: 1, -12: -1, -8: -1, -4: 1, 4: -1, 8: -1, 12: 1, 16: 1, 20: 1, 24: 1}
LTF_VALUES = [1, 1, -1, -1, 1, 1, -1, 1, -1, 1, 1, 1, 1, 1, 1, -1, -1, 1, 1, -1, 1, -1, 1, 1, 1, 1,
              0,
              1, -1, -1, 1, 1, -1, 1, -1, 1, -1, -1, -1, -1, -1, 1, 1, -1, -1, 1, -1, 1, -1, 1, 1, 1, 1]

# Echte CAM eines Pkw (UPER), dieselbe wie in src/tests/fixtures/cam_messages.hpp
CAM_HEX = ('0202000f4a1204d2405a9e485f0e68630d1ffdec02a9b77436585746019f8302d68a933415a204de104120145980101e043b7e9dd9000030b03203f0'
           'f6c670024581b3dfa0961a8012c0')
DEFAULT_SOURCE_MAC = '02:00:00:00:be:ef'
SCRAMBLER_SEED = [1, 0, 1, 1, 1, 0, 1]
LINK_TYPE_IEEE802_11 = 105
# LENGTH im SIGNAL-Feld hat 12 Bit
MAX_PSDU_LENGTH = 4095


def scrambler_bits(initial_state, count):
    """Folge des Scramblers x^7 + x^4 + 1, initial_state als 7 Bit x1..x7."""
    register = list(initial_state)
    out = np.zeros(count, dtype=np.uint8)
    for iFor1 in range(count):
        feedback = register[6] ^ register[3]
        out[iFor1] = feedback
        register = [feedback] + register[:6]
    return out


PILOT_POLARITY = 1 - 2 * scrambler_bits([1] * 7, 127).astype(int)


def convolutional_encode(bits):
    """Faltungscode K=7, g0 = 133 (oktal), g1 = 171 (oktal), Rate 1/2."""
    delay = [0] * 6
    out = np.zeros(2 * len(bits), dtype=np.uint8)
    for iFor1, bit in enumerate(bits):
        out[2 * iFor1] = bit ^ delay[1] ^ delay[2] ^ delay[4] ^ delay[5]
        out[2 * iFor1 + 1] = bit ^ delay[0] ^ delay[1] ^ delay[2] ^ delay[5]
        delay = [bit] + delay[:5]
    return out


def interleave(bits, coded_bits_per_symbol, bits_per_subcarrier):
    step = max(bits_per_subcarrier // 2, 1)
    out = np.zeros(coded_bits_per_symbol, dtype=np.uint8)
    for iFor1 in range(coded_bits_per_symbol):
        first = (coded_bits_per_symbol // 16) * (iFor1 % 16) + iFor1 // 16
        second = step * (first // step) + (first + coded_bits_per_symbol
                                           - (16 * first) // coded_bits_per_symbol) % step
        out[second] = bits[iFor1]
    return out


def map_bits(bits, bits_per_subcarrier):
    if bits_per_subcarrier == 1:
        return 2.0 * bits - 1.0
    if bits_per_subcarrier == 2:
        return ((2.0 * bits[0::2] - 1.0) + 1j * (2.0 * bits[1::2] - 1.0)) / np.sqrt(2)
    levels = {(0, 0): -3, (0, 1): -1, (1, 1): 1, (1, 0): 3}
    in_phase = [levels[(bits[iFor1], bits[iFor1 + 1])] for iFor1 in range(0, len(bits), 4)]
    quadrature = [levels[(bits[iFor1 + 2], bits[iFor1 + 3])] for iFor1 in range(0, len(bits), 4)]
    return (np.array(in_phase) + 1j * np.array(quadrature)) / np.sqrt(10)


def ofdm_symbol(data_values, pilot_polarity):
    spectrum = np.zeros(64, dtype=complex)
    for subcarrier, value in zip(DATA_SUBCARRIERS, data_values):
        spectrum[subcarrier % 64] = value
    for subcarrier, value in zip(PILOT_SUBCARRIERS, PILOT_VALUES * pilot_polarity):
        spectrum[subcarrier % 64] = value
    symbol = np.fft.ifft(spectrum)
    return np.concatenate([symbol[-16:], symbol])


def preamble():
    short = np.zeros(64, dtype=complex)
    for subcarrier, sign in STF_SIGNS.items():
        short[subcarrier % 64] = np.sqrt(13 / 6) * sign * (1 + 1j)
    short_symbol = np.fft.ifft(short)
    long_ = np.zeros(64, dtype=complex)
    for index, value in enumerate(LTF_VALUES):
        long_[(index - 26) % 64] = value
    long_symbol = np.fft.ifft(long_)
    return np.concatenate([np.tile(short_symbol, 3)[:160], long_symbol[-32:], long_symbol, long_symbol])


def signal_bits(rate_bits, length):
    """SIGNAL-Feld: RATE, reserviert, LENGTH (LSB zuerst), gerade Parität, 6 Tail-Bits."""
    bits = list(rate_bits) + [0] + [(length >> iFor1) & 1 for iFor1 in range(12)]
    return np.array(bits + [sum(bits) % 2] + [0] * 6, dtype=np.uint8)


def ppdu(psdu, rate):
    """Basisband des ganzen Rahmens (Präambel, SIGNAL, DATA), 64er-FFT, eine Abtastung je Takt."""
    rate_bits, bits_per_subcarrier = RATES[rate]
    coded_bits_per_symbol = 48 * bits_per_subcarrier
    data_bits_per_symbol = coded_bits_per_symbol // 2

    signal_coded = interleave(convolutional_encode(signal_bits(rate_bits, len(psdu))), 48, 1)
    symbols = [ofdm_symbol(map_bits(signal_coded, 1), PILOT_POLARITY[0])]

    # DATA: SERVICE (16 Nullbits), PSDU (je Byte LSB zuerst), 6 Tail-Bits, Auffüllen auf ganze Symbole
    psdu_bits = np.unpackbits(np.frombuffer(psdu, dtype=np.uint8), bitorder='little')
    symbol_count = -(-(16 + len(psdu_bits) + 6) // data_bits_per_symbol)
    data = np.zeros(symbol_count * data_bits_per_symbol, dtype=np.uint8)
    data[16:16 + len(psdu_bits)] = psdu_bits
    data ^= scrambler_bits(SCRAMBLER_SEED, len(data))
    # Tail-Bits nach dem Verwürfeln wieder auf null, damit der Decoder im Nullzustand endet
    data[16 + len(psdu_bits):16 + len(psdu_bits) + 6] = 0
    coded = convolutional_encode(data)
    for iFor1 in range(symbol_count):
        block = coded[iFor1 * coded_bits_per_symbol:(iFor1 + 1) * coded_bits_per_symbol]
        values = map_bits(interleave(block, coded_bits_per_symbol, bits_per_subcarrier), bits_per_subcarrier)
        symbols.append(ofdm_symbol(values, PILOT_POLARITY[(iFor1 + 1) % 127]))
    return np.concatenate([preamble()] + symbols)


def mac_frame(source_mac, sequence, payload):
    """QoS-Data an Broadcast mit Wildcard-BSSID, LLC/SNAP mit EtherType 0x8947, FCS."""
    header = bytes([0x88, 0x00, 0x00, 0x00]) + b'\xff' * 6 + source_mac + b'\xff' * 6
    header += struct.pack('<H', (sequence & 0x0fff) << 4) + b'\x00\x00'
    frame = header + bytes([0xaa, 0xaa, 0x03, 0x00, 0x00, 0x00, 0x89, 0x47]) + payload
    return frame + struct.pack('<I', zlib.crc32(frame) & 0xffffffff)


def with_fcs(frame):
    """Hängt die FCS an, falls der Rahmen nicht schon mit einer gültigen endet (je nach Empfänger enthalten)."""
    if len(frame) > 4 and zlib.crc32(frame[:-4]) & 0xffffffff == struct.unpack('<I', frame[-4:])[0]:
        return frame
    return frame + struct.pack('<I', zlib.crc32(frame) & 0xffffffff)


def read_pcap_frames(path):
    """Rahmen eines klassischen pcap mit Linktyp 105 (802.11 ohne Radiotap), z.B. aus mqtt_capture.py."""
    with open(path, 'rb') as file:
        data = file.read()
    byte_order = {b'\xd4\xc3\xb2\xa1': '<', b'\x4d\x3c\xb2\xa1': '<',
                  b'\xa1\xb2\xc3\xd4': '>', b'\xa1\xb2\x3c\x4d': '>'}.get(data[:4])
    if byte_order is None:
        raise ValueError(f'{path}: kein pcap (pcapng wird nicht unterstützt)')
    link_type = struct.unpack(byte_order + 'I', data[20:24])[0]
    if link_type != LINK_TYPE_IEEE802_11:
        raise ValueError(f'{path}: Linktyp {link_type}, erwartet {LINK_TYPE_IEEE802_11} (802.11 ohne Radiotap)')
    frames = []
    offset = 24
    while offset + 16 <= len(data):
        length = struct.unpack(byte_order + 'I', data[offset + 8:offset + 12])[0]
        frames.append(data[offset + 16:offset + 16 + length])
        offset += 16 + length
    return frames


def parse_mac(text):
    parts = text.split(':')
    if len(parts) != 6:
        raise argparse.ArgumentTypeError(f'keine MAC-Adresse: {text}')
    address = bytes(int(part, 16) for part in parts)
    if address[0] & 0x01:
        raise argparse.ArgumentTypeError('Absender muss eine Unicast-Adresse sein')
    return address


def write_iq(signal, path):
    """Effektivwert auf 1/4 Vollaussteuerung: OFDM-Spitzen bleiben unter der int8-Grenze."""
    active = signal[np.abs(signal) > 0]
    signal = signal * 32 / np.sqrt(np.mean(np.abs(active) ** 2))
    interleaved = np.empty(2 * len(signal), dtype=np.int8)
    interleaved[0::2] = np.clip(np.round(signal.real), -127, 127)
    interleaved[1::2] = np.clip(np.round(signal.imag), -127, 127)
    interleaved.tofile(path)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('output', help='IQ-Datei (int8, I/Q abwechselnd)')
    parser.add_argument('--bandwidth', type=int, choices=(10, 20), default=10, help='Kanalbreite in MHz')
    parser.add_argument('--rate', choices=sorted(RATES), default='bpsk')
    parser.add_argument('--frames', type=int, default=50, help='Testrahmen je Durchlauf (Sequenznummern 0..n-1)')
    parser.add_argument('--gap-ms', type=float, default=5.0, help='Pause nach jedem Rahmen')
    parser.add_argument('--source-mac', type=parse_mac, default=parse_mac(DEFAULT_SOURCE_MAC))
    parser.add_argument('--pcap', help='statt Testrahmen die Rahmen dieses pcap (Linktyp 105) je einmal senden')
    arguments = parser.parse_args()

    if arguments.pcap:
        psdus = [with_fcs(frame) for frame in read_pcap_frames(arguments.pcap)]
        too_long = [len(psdu) for psdu in psdus if len(psdu) > MAX_PSDU_LENGTH]
        if not psdus or too_long:
            parser.error(f'{arguments.pcap}: keine Rahmen oder zu lang für das LENGTH-Feld ({too_long[:3]})')
    else:
        payload = bytes.fromhex(CAM_HEX)
        psdus = [mac_frame(arguments.source_mac, sequence, payload) for sequence in range(arguments.frames)]

    sample_rate = arguments.bandwidth * 1e6
    gap = np.zeros(int(arguments.gap_ms * 1e-3 * sample_rate), dtype=complex)
    parts = []
    for psdu in psdus:
        parts += [ppdu(psdu, arguments.rate), gap]
    signal = np.concatenate(parts)
    write_iq(signal, arguments.output)

    metadata = {
        'bandwidth_mhz': arguments.bandwidth,
        'sample_rate': int(sample_rate),
        'rate': arguments.rate,
        'frames': len(psdus),
        'duration_s': len(signal) / sample_rate,
    }
    if arguments.pcap:
        metadata['pcap'] = arguments.pcap
    else:
        metadata['frame_length'] = len(psdus[0])
        metadata['source_mac'] = ':'.join(f'{byte:02x}' for byte in arguments.source_mac)
    with open(arguments.output + '.json', 'w', encoding='utf-8') as file:
        json.dump(metadata, file, indent=2)
    origin = f'aus {arguments.pcap}' if arguments.pcap else f'Testrahmen à {len(psdus[0])} Byte'
    print(f'{len(psdus)} Rahmen ({origin}, {arguments.rate}, {arguments.bandwidth} MHz), '
          f'{metadata["duration_s"] * 1e3:.1f} ms je Durchlauf')


if __name__ == '__main__':
    main()
