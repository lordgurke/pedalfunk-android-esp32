#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0
"""
Auswertung der Aufnahmen von traeger_messen.py (docs/senden.md).

Für einen Dauerträger ist Peak-over-Median untauglich – der Träger steckt im Median. Gemessen wird
deshalb schmalbandig im gemittelten Spektrum: der Pegel am Trägeroffset gegen den Rauschboden, je
einmal mit und ohne Träger. Die Differenz ist das Ergebnis.

    python3 tools/rf-test/traeger_auswerten.py <Verzeichnis>
"""
import glob
import os
import sys

import numpy as np

SAMPLE_RATE = 10_000_000
OFFSET_HZ = 2_000_000
FFT = 8192
# Suchfenster um den Sollwert: Der Oszillator des ESP trifft ihn nicht auf den Hertz
SEARCH_BINS = 20


def spectrum(path: str) -> tuple[float, float]:
    raw = np.fromfile(path, dtype=np.int8)
    samples = raw[0::2].astype(np.float32) + 1j * raw[1::2].astype(np.float32)
    blocks = len(samples) // FFT
    window = np.hanning(FFT).astype(np.float32)
    total = np.zeros(FFT, dtype=np.float64)
    for iFor1 in range(blocks):
        block = samples[iFor1 * FFT:(iFor1 + 1) * FFT] * window
        total += np.abs(np.fft.fftshift(np.fft.fft(block))) ** 2
    power = total / blocks
    # Median als Rauschboden: robust gegen einzelne starke Linien
    floor = float(np.median(power))
    bins = np.fft.fftshift(np.fft.fftfreq(FFT, 1.0 / SAMPLE_RATE))
    target = int(np.argmin(np.abs(bins - OFFSET_HZ)))
    window_bins = slice(target - SEARCH_BINS, target + SEARCH_BINS + 1)
    peak = float(np.max(power[window_bins]))
    where = float(bins[window_bins][int(np.argmax(power[window_bins]))])
    return 10 * np.log10(peak / floor), where


def main() -> None:
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    rows: dict[tuple[str, str, str], dict[str, tuple[float, float]]] = {}
    for path in sorted(glob.glob(os.path.join(sys.argv[1], "*.iq"))):
        # Name: <MHz>-a<Abschnitt>-<Marker>-<traeger|stille>.iq
        measured, section, marker, label = os.path.basename(path)[:-3].split("-")
        rows.setdefault((section, marker, measured), {})[label] = spectrum(path)

    print(f"{'Abschnitt':>9} {'gesendet':>9} {'Träger':>9} {'Stille':>9} {'Differenz':>10}   Ablage")
    for key in sorted(rows):
        section, marker, _ = key
        entry = rows[key]
        if "traeger" not in entry or "stille" not in entry:
            print(f"{section:>9} {marker:>9}  unvollständig: {sorted(entry)}")
            continue
        on, where = entry["traeger"]
        off = entry["stille"][0]
        print(f"{section:>9} {marker + ' MHz':>9} {on:>8.1f}dB {off:>8.1f}dB {on - off:>9.1f}dB"
              f"   {(where - OFFSET_HZ) / 1000:+.1f} kHz")


if __name__ == "__main__":
    main()
