#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Spektrum eines Senders mit dem HackRF als Empfänger (docs/senden.md, Stufe 5).

Beantwortet die zwei Fragen, die vor dem ersten Senden über die Luft offen sind – und zwar **relativ**,
also ohne kalibrierten Messempfänger:

1. Greift die Leistungsregelung im 802.11p-Modus? Dazu je Einstellung einmal messen und den
   Gesamtpegel vergleichen: Die Kurve muss monoton fallen. Bleibt sie flach, wird nicht geregelt.
2. Wie viel landet im Band der Mauterfassung (5795–5815 MHz)? Als dBc gegen den Träger, direkt mit
   der OFDM-Maske vergleichbar.

Dazu die belegte Bandbreite, damit sich 10 MHz von 20 MHz unterscheiden lässt.

Der HackRF ist kein kalibrierter Messempfänger: Alle Pegel sind relativ. Für einen absoluten Wert
siehe Messung B in docs/senden.md (Linkbudget) oder das EMV-Labor.

Der sichtbare Bereich ist so breit wie die Abtastrate, und der HackRF One schafft höchstens 20 MS/s –
bei 20 verliert er schon Samples. Für die Nachbarschaft genügt das: Eine Aufnahme auf der
Sendefrequenz zeigt die belegte Bandbreite und die Flanken, und mit Mitte 5825 MHz bei 20 MS/s
liegt die Oberkante des Mautbands (5815 MHz) genau am unteren Rand des Bildes. Ein OFDM-Spektrum
fällt nach außen weiter ab, die Kante ist also die ungünstigste Stelle.

Was eine Flanke nicht zeigt, sind Mischprodukte weiter draußen – die folgen keiner Maske. Dafür
einmal gezielt auf das fremde Band schauen, bei gleicher Verstärkung; dann sind die dBFS beider
Aufnahmen vergleichbar und `compare` bildet ihre Differenz.

    tx_measure.py capture <MHz> <s> [--sample-rate 10]   mit dem HackRF aufnehmen und auswerten
    tx_measure.py analyse <datei.iq> --centre 5825       eine vorhandene Aufnahme auswerten
"""
import argparse
import json
import subprocess
import sys
from pathlib import Path

import numpy as np

# Band der Mauterfassung (CEN DSRC und HDR DSRC), EN 302 571 Abschnitt 4.2.9
TOLLING_BAND_MHZ = (5795.0, 5815.0)
# Darunter beginnt das ITS-Band
ITS_BAND_START_MHZ = 5855.0
# Länge der FFT; bei 20 MS/s sind das 19,5 kHz je Bin
FFT_SIZE = 1024
# Der HackRF One kann nicht mehr; schon bei 20 MS/s verliert er Samples (docs/rf-test.md)
MAXIMUM_SAMPLE_RATE_MHZ = 20.0
# Der Direktmischer des HackRF legt einen Gleichanteil in die Mitte der Aufnahme. Diese Bins
# tragen keine Signalinformation und werden verworfen, sonst täuschen sie Leistung vor.
DC_BINS_TO_DROP = 3
# Ein Band wird nur ausgewertet, wenn es so weit im sichtbaren Bereich liegt. Sonst käme eine Zahl
# heraus, die nur den Rand der Aufnahme beschreibt – gefährlich, weil sie zu niedrig ausfällt.
MINIMUM_BAND_COVERAGE = 0.8
# Abstand der Spitze zum Mittelwert der Bins, ab dem ein Träger als erkannt gilt. Reines
# Rauschen bringt über 1024 Bins etwa 12 bis 16 dB mit; ein Signal liegt deutlich darüber.
# Ohne diese Prüfung sähe eine Messung ohne Sender wie ein Ergebnis aus.
MINIMUM_PEAK_TO_MEDIAN_DB = 20.0


def read_iq(path, maximum_samples=None):
    """int8-IQ wie hackrf_transfer es schreibt: abwechselnd I und Q"""
    raw = np.fromfile(path, dtype=np.int8)
    if raw.size < 2 * FFT_SIZE:
        raise SystemExit(f"Aufnahme zu kurz: {raw.size // 2} Abtastwerte")
    if raw.size % 2:
        raw = raw[:-1]
    if maximum_samples is not None:
        raw = raw[: 2 * maximum_samples]
    return raw[0::2].astype(np.float32) + 1j * raw[1::2].astype(np.float32)


def burst_blocks(samples, threshold_db=10.0):
    """
    Findet die FFT-Blöcke, in denen gesendet wurde.

    Nötig, weil eine CAM bei 10 Hz nur rund 0,33 ms von 100 ms dauert: Über die ganze Aufnahme
    gemittelt verschwindet das Signal fast im Rauschen, und Flanken wären nicht mehr ablesbar.
    Gemittelt wird deshalb nur über die Blöcke mit Signal – wie der Gated Sweep eines
    Spektrumanalysators.

    :param threshold_db: Abstand zum Median der Blockleistungen, ab dem ein Block als Sendung gilt
    :return: Maske über die Blöcke; alle True, wenn nichts heraussticht (Dauersignal oder Rauschen)
    """
    blocks = samples.size // FFT_SIZE
    if blocks == 0:
        return np.zeros(0, dtype=bool)
    trimmed = samples[:blocks * FFT_SIZE].reshape(blocks, FFT_SIZE)
    power = np.mean(np.abs(trimmed) ** 2, axis=1)
    median = float(np.median(power))
    if median <= 0:
        return np.ones(blocks, dtype=bool)
    loud = power >= median * 10.0 ** (threshold_db / 10.0)
    # Sticht nichts heraus, ist es ein Dauersignal oder Rauschen: dann alles nehmen
    return loud if loud.any() else np.ones(blocks, dtype=bool)


def spectrum(samples, sample_rate_hz, centre_mhz, only_bursts=True):
    """
    Gemitteltes Leistungsdichtespektrum in dBFS, also mit einem Bezug, der über mehrere Aufnahmen
    hinweg gilt – solange Verstärkung und Aufbau gleich bleiben.

    Das ist der Grund für den absoluten Bezug: Sendekanal und Mautband passen beim HackRF nicht in
    eine Aufnahme (höchstens 20 MS/s). Mit dBc je Aufnahme wären die beiden nicht vergleichbar.

    :return: (Frequenzen in MHz, Pegel in dBFS)
    """
    window = np.hanning(FFT_SIZE)
    blocks = samples.size // FFT_SIZE
    if blocks == 0:
        raise SystemExit("Aufnahme zu kurz für eine FFT")
    wanted = burst_blocks(samples) if only_bursts else np.ones(blocks, dtype=bool)
    used = 0
    power = np.zeros(FFT_SIZE)
    for index in range(blocks):
        if not wanted[index]:
            continue
        block = samples[index * FFT_SIZE:(index + 1) * FFT_SIZE] * window
        power += np.abs(np.fft.fftshift(np.fft.fft(block))) ** 2
        used += 1
    power /= max(used, 1)
    # Leerlauf abfangen: Ohne Signal ist alles Rauschen und jede Aussage beliebig
    if power.max() <= 0:
        raise SystemExit("Kein Signal in der Aufnahme")
    # Bezug ist ein Ton mit Vollausschlag: Der landet nach Fenster und FFT auf diesem Wert.
    # Damit liegt ein solcher Ton bei 0 dBFS, und zwei Aufnahmen sind vergleichbar.
    reference = (127.0 * FFT_SIZE * float(np.mean(window))) ** 2
    levels = 10.0 * np.log10(np.maximum(power / reference, 1e-20))
    offsets = np.fft.fftshift(np.fft.fftfreq(FFT_SIZE, d=1.0 / sample_rate_hz)) / 1e6
    frequencies = centre_mhz + offsets
    # Gleichanteil des Empfängers entfernen; die Bins um die Mitte fallen dafür heraus
    middle = FFT_SIZE // 2
    keep = np.ones(FFT_SIZE, dtype=bool)
    keep[middle - DC_BINS_TO_DROP:middle + DC_BINS_TO_DROP + 1] = False
    return frequencies[keep], levels[keep]


def occupied_bandwidth_mhz(frequencies, levels, threshold_dbc=-26.0):
    """
    Breite zwischen den äußersten Bins über der Schwelle, bezogen auf den stärksten Bin dieser
    Aufnahme. -26 dBc ist der Punkt, an dem die OFDM-Maske von 802.11 ihre erste Stufe hat.
    """
    above = np.flatnonzero(levels >= levels.max() + threshold_dbc)
    if above.size == 0:
        return 0.0
    return float(frequencies[above[-1]] - frequencies[above[0]])


# Abstände von der Mitte, an denen das Maskenprofil abgelesen wird. 5 MHz ist der Rand eines
# 10-MHz-Kanals, 7,5 MHz der Punkt, an dem die OFDM-Maske von 802.11 bei -40 dBr liegt.
MASK_OFFSETS_MHZ = (5.0, 6.0, 7.5, 10.0)


def level_beyond_dbc(frequencies, levels, centre_mhz, offset_mhz):
    """
    Stärkster Bin, der weiter als `offset_mhz` von der Mitte entfernt liegt, in dBc.

    Das ist die Aussage, die eine Spektrumsmaske macht: "außerhalb von ±X MHz höchstens Y". Wer sie
    für mehrere Abstände kennt, weiß, wie steil die Flanken abfallen – und damit auch, was weiter
    draußen noch zu erwarten ist.

    :return: None, wenn die Aufnahme nicht so weit reicht
    """
    outside = np.abs(frequencies - centre_mhz) >= offset_mhz
    if not outside.any():
        return None
    return float(levels[outside].max() - levels.max())


def mask_profile_dbc(frequencies, levels, centre_mhz, offsets=MASK_OFFSETS_MHZ):
    """Maskenprofil als Abbildung Abstand -> dBc; Abstände jenseits der Aufnahme fehlen"""
    profile = {}
    for offset in offsets:
        level = level_beyond_dbc(frequencies, levels, centre_mhz, offset)
        if level is not None:
            profile[offset] = round(level, 1)
    return profile


def edge_level_dbc(frequencies, levels, edge_mhz, window_mhz=0.2):
    """
    Pegel an einer Bandgrenze, in dBc – gemessen in einem schmalen Fenster um sie herum.

    Reicht die Aufnahme genau bis zu einer Grenze, sagt dieser Wert mehr als der Pegel im Band
    dahinter: Ein OFDM-Spektrum fällt nach außen weiter ab, die Grenze ist also die ungünstigste
    Stelle. Für Mischprodukte weiter draußen gilt das nicht – dafür braucht es eine eigene Aufnahme.

    :return: None, wenn die Grenze nicht in der Aufnahme liegt
    """
    nearby = np.abs(frequencies - edge_mhz) <= window_mhz
    if not nearby.any():
        return None
    return round(float(levels[nearby].max() - levels.max()), 1)


def band_coverage(frequencies, band_mhz):
    """Anteil des Bandes, der im sichtbaren Bereich der Aufnahme liegt"""
    lower = max(band_mhz[0], float(frequencies.min()))
    upper = min(band_mhz[1], float(frequencies.max()))
    width = band_mhz[1] - band_mhz[0]
    if width <= 0:
        return 0.0
    return max(0.0, (upper - lower) / width)


def band_level_dbfs(frequencies, levels, band_mhz):
    """
    Stärkster Bin in einem Frequenzbereich, in dBFS.

    Liegt das Band nur zum Teil in der Aufnahme, kommt None heraus statt einer Zahl: Der Rand einer
    Aufnahme sagt nichts über ein Band, das größtenteils daneben liegt – und zu niedrig wäre der
    Wert in der gefährlichen Richtung falsch.

    :return: None, wenn das Band nicht weit genug im sichtbaren Bereich liegt
    """
    if band_coverage(frequencies, band_mhz) < MINIMUM_BAND_COVERAGE:
        return None
    inside = (frequencies >= band_mhz[0]) & (frequencies <= band_mhz[1])
    if not inside.any():
        return None
    return float(levels[inside].max())


def total_power_dbfs(samples):
    """
    Gesamtpegel der Aufnahme, bezogen auf den Vollausschlag des Wandlers.

    Nur für den Vergleich mehrerer Messungen im selben Aufbau gedacht – das ist genau, was für die
    Frage nach der Leistungsregelung gebraucht wird.
    """
    mean_square = float(np.mean(np.abs(samples) ** 2))
    if mean_square <= 0:
        return float('-inf')
    # Bezug ist ein Ton mit Vollausschlag, also |x| = 127 – damit liegt ein solcher
    # Ton bei genau 0 dBFS. Der Eckpunkt des IQ-Quadrats wäre 3 dB höher.
    return 10.0 * np.log10(mean_square / 127.0 ** 2)


def analyse(samples, sample_rate_hz, centre_mhz, only_bursts=True):
    frequencies, levels = spectrum(samples, sample_rate_hz, centre_mhz, only_bursts)
    blocks = samples.size // FFT_SIZE
    bursts = int(np.count_nonzero(burst_blocks(samples))) if only_bursts else blocks
    lower = centre_mhz - sample_rate_hz / 2e6
    upper = centre_mhz + sample_rate_hz / 2e6
    tolling = band_level_dbfs(frequencies, levels, TOLLING_BAND_MHZ)
    its = band_level_dbfs(frequencies, levels, (ITS_BAND_START_MHZ, upper))
    return {
        "centreMhz": centre_mhz,
        "sampleRateHz": sample_rate_hz,
        "samples": int(samples.size),
        "blocks": blocks,
        # Blöcke mit Signal; bei einem gepulsten Sender ein kleiner Teil der Aufnahme
        "burstBlocks": bursts,
        "burstFraction": round(bursts / blocks, 4) if blocks else 0.0,
        "spanMhz": [round(lower, 3), round(upper, 3)],
        "totalPowerDbfs": round(total_power_dbfs(samples), 2),
        "peakDbfs": round(float(levels.max()), 1),
        "peakMhz": round(float(frequencies[int(np.argmax(levels))]), 3),
        "peakToMedianDb": round(float(levels.max() - np.median(levels)), 1),
        "carrierFound": bool(levels.max() - np.median(levels) >= MINIMUM_PEAK_TO_MEDIAN_DB),
        "occupiedBandwidthMhz": round(occupied_bandwidth_mhz(frequencies, levels), 3),
        "maskProfileDbc": mask_profile_dbc(frequencies, levels, centre_mhz),
        # Pegel an den Bandgrenzen, die uns angehen – ohne dass das Band selbst sichtbar sein muss
        "tollingEdgeDbc": edge_level_dbc(frequencies, levels, TOLLING_BAND_MHZ[1]),
        "itsEdgeDbc": edge_level_dbc(frequencies, levels, ITS_BAND_START_MHZ),
        "tollingBandDbfs": None if tolling is None else round(tolling, 1),
        "tollingCoverage": round(band_coverage(frequencies, TOLLING_BAND_MHZ), 2),
        "itsBandDbfs": None if its is None else round(its, 1),
    }


def report(result):
    if not result["carrierFound"]:
        # Ohne Träger sind Bandbreite und Flanken Rauschstatistik und keine Messwerte
        return "\n".join([
            f"Mitte {result['centreMhz']:.1f} MHz, {result['sampleRateHz'] / 1e6:.0f} MS/s, "
            f"{result['samples']} Abtastwerte",
            f"Gesamtpegel: {result['totalPowerDbfs']:.2f} dBFS",
            f"Stärkster Bin: {result['peakDbfs']:.1f} dBFS bei {result['peakMhz']:.2f} MHz, "
            f"nur {result['peakToMedianDb']:.1f} dB über dem Mittelwert",
            "",
            "KEIN TRÄGER ERKENNBAR – das ist der Rauschboden, kein Signal.",
            "Bandbreite und Flanken wären hier Rauschstatistik und werden nicht ausgegeben.",
            "Sendet der ESP? Senden muss freigegeben sein und es müssen Rahmen anliegen "
            "(tools/rf-test/esp_tx.py).",
        ])
    lines = [
        f"Mitte {result['centreMhz']:.1f} MHz, {result['sampleRateHz'] / 1e6:.0f} MS/s, "
        f"{result['samples']} Abtastwerte",
        f"Sichtbarer Bereich: {result['spanMhz'][0]:.1f} bis {result['spanMhz'][1]:.1f} MHz",
        f"Gesamtpegel: {result['totalPowerDbfs']:.2f} dBFS",
        f"Stärkster Bin: {result['peakDbfs']:.1f} dBFS bei {result['peakMhz']:.2f} MHz",
        f"Belegte Bandbreite (-26 dB unter der Spitze): {result['occupiedBandwidthMhz']:.2f} MHz",
    ]
    if result["maskProfileDbc"]:
        profile = ", ".join(f"ab ±{offset:.1f} MHz {level:.1f} dBc"
                            for offset, level in sorted(result["maskProfileDbc"].items()))
        lines.append(f"Flanken: {profile}")

    # An den Bandgrenzen zählt der Pegel dort, nicht der im Band dahinter: weiter draußen fällt es ab
    if result["tollingEdgeDbc"] is not None:
        lines.append(f"Oberkante Mautband ({TOLLING_BAND_MHZ[1]:.0f} MHz): "
                     f"{result['tollingEdgeDbc']:.1f} dBc")
    elif result["tollingBandDbfs"] is not None:
        lines.append(f"Mautband {TOLLING_BAND_MHZ[0]:.0f}-{TOLLING_BAND_MHZ[1]:.0f} MHz: "
                     f"{result['tollingBandDbfs']:.1f} dBFS")
    else:
        lines.append(f"Mautband {TOLLING_BAND_MHZ[0]:.0f}-{TOLLING_BAND_MHZ[1]:.0f} MHz: "
                     f"nicht im Bild (Überdeckung {result['tollingCoverage'] * 100:.0f} %) – "
                     "Mitte so legen, dass seine Oberkante am Rand liegt (docs/senden.md)")
    if result["itsEdgeDbc"] is not None:
        lines.append(f"Unterkante ITS-Band ({ITS_BAND_START_MHZ:.0f} MHz): {result['itsEdgeDbc']:.1f} dBc")
    lines.append("Flankenpegel sind relativ zur Spitze (dBc), Absolutpegel nur im selben Aufbau "
                 "und bei gleicher Verstärkung vergleichbar.")
    return "\n".join(lines)


def capture(frequency_mhz, seconds, sample_rate_hz, target):
    """Nimmt mit dem HackRF auf; es wird nur empfangen, nichts gesendet."""
    command = [
        "hackrf_transfer", "-r", str(target),
        "-f", str(int(frequency_mhz * 1e6)),
        "-s", str(int(sample_rate_hz)),
        "-n", str(int(seconds * sample_rate_hz)),
        # Verstärkung fest, damit mehrere Messungen vergleichbar bleiben
        "-l", "24", "-g", "20",
    ]
    print(" ".join(command), file=sys.stderr)
    subprocess.run(command, check=True)


def compare(carrier, tolling):
    """
    Verknüpft die Aufnahme des Sendekanals mit der des Mautbands.

    Beide müssen bei gleicher Verstärkung und gleichem Aufbau entstanden sein – nur dann sind ihre
    dBFS vergleichbar und ihre Differenz der gesuchte Abstand.

    :return: Abstand in dB, oder None wenn eine der Aufnahmen ihr Band nicht zeigt
    """
    if carrier.get("peakDbfs") is None or tolling.get("tollingBandDbfs") is None:
        return None
    return round(carrier["peakDbfs"] - tolling["tollingBandDbfs"], 1)


def main():
    parser = argparse.ArgumentParser(description="Spektrum eines Senders, relativ (dBc)")
    sub = parser.add_subparsers(dest="mode", required=True)

    grab = sub.add_parser("capture", help="mit dem HackRF aufnehmen und auswerten")
    grab.add_argument("frequency_mhz", type=float, help="Mittenfrequenz [MHz]")
    grab.add_argument("seconds", type=float, help="Dauer der Aufnahme [s]")
    grab.add_argument("--sample-rate", type=float, default=10.0,
                  help="Abtastrate [MS/s], 2 bis 20; Vorgabe 10, weil der HackRF darüber Samples verliert")
    grab.add_argument("--output", type=Path, help="IQ-Datei (Vorgabe: neben dem Bericht)")

    look = sub.add_parser("analyse", help="eine vorhandene Aufnahme auswerten")
    look.add_argument("file", type=Path, help="int8-IQ, wie hackrf_transfer es schreibt")
    look.add_argument("--centre", type=float, required=True, help="Mittenfrequenz der Aufnahme [MHz]")
    look.add_argument("--sample-rate", type=float, default=10.0, help="Abtastrate der Aufnahme [MS/s], Vorgabe 10")

    for candidate in (grab, look):
        candidate.add_argument("--json", action="store_true", help="Ergebnis als JSON ausgeben")

    arguments = parser.parse_args()
    if not 2.0 <= arguments.sample_rate <= MAXIMUM_SAMPLE_RATE_MHZ:
        raise SystemExit(f"--sample-rate muss zwischen 2 und {MAXIMUM_SAMPLE_RATE_MHZ:.0f} liegen: "
                         "Mehr kann der HackRF One nicht, und schon bei 20 MS/s verliert er Samples "
                         "(docs/rf-test.md). Für einen breiteren Bereich mehrere Aufnahmen machen.")
    sample_rate_hz = arguments.sample_rate * 1e6

    if arguments.mode == "capture":
        target = arguments.output or Path(f"tx-{arguments.frequency_mhz:.0f}mhz.iq")
        capture(arguments.frequency_mhz, arguments.seconds, sample_rate_hz, target)
        samples = read_iq(target)
        centre = arguments.frequency_mhz
    else:
        samples = read_iq(arguments.file)
        centre = arguments.centre

    result = analyse(samples, sample_rate_hz, centre)
    print(json.dumps(result, indent=2) if arguments.json else report(result))


if __name__ == "__main__":
    main()
