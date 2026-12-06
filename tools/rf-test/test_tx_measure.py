#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Auswertung von tx_measure gegen Signale, deren Spektrum bekannt ist. Damit ist die Messung
belegt, bevor der erste echte Sender daran hängt (docs/senden.md, Stufe 5).
"""
import unittest

import numpy as np

import tx_measure


def tone(frequency_offset_mhz, sample_rate_hz, samples=65536, amplitude=100.0, on_bin=True):
    """
    Einzelner Träger mit Abstand zur Mitte.

    :param on_bin: Frequenz auf die nächste FFT-Binmitte legen. Sonst kostet das Hanning-Fenster
        bis zu 1,4 dB (Scalloping) und absolute Pegel stimmen nicht mehr.
    """
    offset_hz = frequency_offset_mhz * 1e6
    if on_bin:
        bin_width = sample_rate_hz / tx_measure.FFT_SIZE
        offset_hz = round(offset_hz / bin_width) * bin_width
    time = np.arange(samples) / sample_rate_hz
    return amplitude * np.exp(1j * 2.0 * np.pi * offset_hz * time)


def noise_band(width_mhz, sample_rate_hz, samples=65536, amplitude=40.0, seed=1):
    """Rauschen, auf `width_mhz` um die Mitte begrenzt – grob wie ein OFDM-Signal"""
    generator = np.random.default_rng(seed)
    spectrum = generator.normal(size=samples) + 1j * generator.normal(size=samples)
    frequencies = np.fft.fftfreq(samples, d=1.0 / sample_rate_hz) / 1e6
    spectrum[np.abs(frequencies) > width_mhz / 2.0] = 0.0
    shaped = np.fft.ifft(spectrum)
    return amplitude * shaped / np.max(np.abs(shaped))


class Spectrum(unittest.TestCase):
    def test_tone_appears_at_its_frequency(self):
        rate = 20e6
        frequencies, levels = tx_measure.spectrum(tone(3.0, rate), rate, 5825.0)
        peak = frequencies[int(np.argmax(levels))]
        self.assertAlmostEqual(peak, 5828.0, delta=0.05)

    def test_full_scale_tone_is_near_zero_dbfs(self):
        """Der Bezug muss über Aufnahmen hinweg gelten, sonst sind zwei nicht vergleichbar"""
        rate = 20e6
        _, levels = tx_measure.spectrum(tone(3.0, rate, amplitude=127.0), rate, 5825.0)
        self.assertAlmostEqual(float(levels.max()), 0.0, delta=0.5)

    def test_halving_the_amplitude_costs_six_decibels(self):
        rate = 20e6
        _, loud = tx_measure.spectrum(tone(3.0, rate, amplitude=100.0), rate, 5825.0)
        _, quiet = tx_measure.spectrum(tone(3.0, rate, amplitude=50.0), rate, 5825.0)
        self.assertAlmostEqual(float(loud.max()) - float(quiet.max()), 6.02, delta=0.2)

    def test_span_matches_the_sample_rate(self):
        rate = 20e6
        frequencies, _ = tx_measure.spectrum(tone(3.0, rate), rate, 5825.0)
        self.assertAlmostEqual(float(frequencies.min()), 5815.0, delta=0.05)
        self.assertAlmostEqual(float(frequencies.max()), 5835.0, delta=0.05)

    def test_direct_current_is_dropped(self):
        """
        Der Direktmischer legt einen Gleichanteil in die Mitte. Er darf keine Leistung vortäuschen –
        sonst zählte er bei einer Aufnahme mit Mitte 5815 als Mautband-Leistung.
        """
        rate = 20e6
        samples = tone(3.0, rate) + 60.0  # 60 ist der Gleichanteil
        frequencies, levels = tx_measure.spectrum(samples, rate, 5825.0)
        # Die Mitte der Aufnahme kommt im Ergebnis nicht mehr vor.
        # Absolut prüfen: np.isclose rechnet rtol gegen 5825 MHz und wäre um 58 kHz zu lax.
        self.assertGreater(float(np.min(np.abs(frequencies - 5825.0))), 0.05)
        # Und der stärkste Bin ist der Ton, nicht der Gleichanteil
        self.assertAlmostEqual(frequencies[int(np.argmax(levels))], 5828.0, delta=0.1)


class OccupiedBandwidth(unittest.TestCase):
    def test_ten_megahertz_signal_is_distinguished_from_twenty(self):
        """Bei 20 MS/s ist ein 20-MHz-Signal randvoll; es muss dennoch breiter messen als 10 MHz"""
        rate = 20e6
        narrow = tx_measure.analyse(noise_band(10.0, rate), rate, 5825.0)
        wide = tx_measure.analyse(noise_band(19.0, rate), rate, 5825.0)
        self.assertAlmostEqual(narrow["occupiedBandwidthMhz"], 10.0, delta=1.5)
        self.assertGreater(wide["occupiedBandwidthMhz"], narrow["occupiedBandwidthMhz"] + 5.0)

    def test_single_tone_is_narrow(self):
        rate = 20e6
        frequencies, levels = tx_measure.spectrum(tone(3.0, rate), rate, 5825.0)
        self.assertLess(tx_measure.occupied_bandwidth_mhz(frequencies, levels), 1.0)


class TollingBand(unittest.TestCase):
    """
    Die Frage aus EN 302 571, 4.2.9: Wie viel landet zwischen 5795 und 5815 MHz?

    Mit höchstens 20 MS/s passen Sendekanal und Mautband nicht in eine Aufnahme. Geprüft wird
    deshalb das Verfahren mit zwei Aufnahmen.
    """

    def test_capture_centred_on_the_tolling_band_covers_it(self):
        rate = 20e6
        # Mitte 5805 MHz, 20 MS/s: Span 5795 bis 5815, also genau das Mautband
        result = tx_measure.analyse(noise_band(10.0, rate), rate, 5805.0)
        self.assertEqual(result["tollingCoverage"], 1.0)
        self.assertIsNotNone(result["tollingBandDbfs"])

    def test_capture_on_the_channel_reports_the_tolling_edge(self):
        """
        Der praktische Weg: Mitte 5825 MHz bei 20 MS/s zeigt 5815 bis 5835. Die Oberkante des
        Mautbands liegt damit genau am unteren Rand – und das ist die ungünstigste Stelle, weil
        ein OFDM-Spektrum nach außen weiter abfällt. Eine zweite Aufnahme braucht es dafür nicht.
        """
        rate = 20e6
        result = tx_measure.analyse(noise_band(10.0, rate), rate, 5825.0)
        # Das Band selbst ist nicht im Bild, seine Oberkante schon
        self.assertLess(result["tollingCoverage"], 0.8)
        self.assertIsNone(result["tollingBandDbfs"])
        self.assertIsNotNone(result["tollingEdgeDbc"])
        # Ein 10 MHz breites Signal um 5825 reicht nicht bis 5815
        self.assertLess(result["tollingEdgeDbc"], -20.0)
        self.assertIn("Oberkante Mautband", tx_measure.report(result))

    def test_edge_outside_the_capture_is_reported_as_missing(self):
        rate = 20e6
        # Mitte 5900 MHz: Weder das Mautband noch seine Oberkante liegen im Bild
        result = tx_measure.analyse(noise_band(10.0, rate), rate, 5900.0)
        self.assertIsNone(result["tollingEdgeDbc"])
        self.assertIsNone(result["tollingBandDbfs"])
        self.assertIn("nicht im Bild", tx_measure.report(result))

    def test_wider_signal_reaches_further_towards_the_tolling_band(self):
        """Ein zu breites Signal muss sich an der Bandkante zeigen – das ist der Zweck der Messung"""
        rate = 20e6
        narrow = tx_measure.analyse(noise_band(10.0, rate), rate, 5825.0)
        wide = tx_measure.analyse(noise_band(19.0, rate), rate, 5825.0)
        self.assertGreater(wide["tollingEdgeDbc"], narrow["tollingEdgeDbc"])


def pulsed(width_mhz, sample_rate_hz, duty=0.0033, samples=1 << 20, amplitude=100.0, seed=3):
    """
    Gepulstes Signal wie eine CAM bei 10 Hz: kurze Bursts, dazwischen nur Rauschen.

    :param duty: Anteil der Zeit, in dem gesendet wird; 0,0033 entspricht 0,33 ms je 100 ms
    """
    quiet = noise_band(sample_rate_hz / 1e6, sample_rate_hz, samples=samples, amplitude=0.6, seed=seed + 1)
    loud = noise_band(width_mhz, sample_rate_hz, samples=samples, amplitude=amplitude, seed=seed)
    burst = np.zeros(samples, dtype=bool)
    # Bursts gleichmäßig verteilen, Länge aus dem Tastverhältnis
    period = max(int(samples / 10), 1)
    length = max(int(period * duty * 10), tx_measure.FFT_SIZE)
    for start in range(0, samples, period):
        burst[start:start + length] = True
    return np.where(burst, loud, quiet)


class BurstGating(unittest.TestCase):
    """
    Eine CAM bei 10 Hz dauert 0,33 ms von 100 ms. Ohne Auswahl der Sendeblöcke verschwindet
    das Signal in der Mittelung – die Flanken wären dann nicht mehr ablesbar.
    """

    def test_finds_only_the_sending_blocks(self):
        rate = 20e6
        samples = pulsed(10.0, rate)
        mask = tx_measure.burst_blocks(samples)
        self.assertGreater(np.count_nonzero(mask), 0)
        # Nur ein kleiner Teil der Aufnahme trägt Signal
        self.assertLess(np.count_nonzero(mask) / mask.size, 0.2)

    def test_gating_keeps_the_level_from_being_diluted(self):
        """
        Ohne Auswahl verdünnen die Pausen den Pegel um genau den Burst-Anteil. Gemessen an einem
        Puls mit 4 % Anteil sind das knapp 14 dB.
        """
        rate = 20e6
        samples = pulsed(10.0, rate)
        gated = tx_measure.analyse(samples, rate, 5825.0, only_bursts=True)
        flat = tx_measure.analyse(samples, rate, 5825.0, only_bursts=False)
        self.assertTrue(gated["carrierFound"])

        gain = gated["peakDbfs"] - flat["peakDbfs"]
        self.assertGreater(gain, 5.0)
        # Der Gewinn ist der Kehrwert des Burst-Anteils
        expected = -10.0 * np.log10(gated["burstFraction"])
        self.assertAlmostEqual(gain, expected, delta=2.0)

    def test_gating_measures_the_flanks_more_deeply(self):
        """
        Der eigentliche Zweck: Ohne Auswehl mittelt das Rauschen der Pausen in die Flanken und
        täuscht dort Leistung vor. Die Maske sähe damit flacher aus, als sie ist.
        """
        rate = 20e6
        samples = pulsed(10.0, rate)
        gated = tx_measure.analyse(samples, rate, 5825.0, only_bursts=True)
        flat = tx_measure.analyse(samples, rate, 5825.0, only_bursts=False)
        self.assertLess(gated["maskProfileDbc"][6.0], flat["maskProfileDbc"][6.0] - 2.0)

    def test_burst_fraction_is_reported(self):
        rate = 20e6
        result = tx_measure.analyse(pulsed(10.0, rate), rate, 5825.0)
        self.assertGreater(result["burstBlocks"], 0)
        self.assertLess(result["burstFraction"], 0.2)
        self.assertEqual(result["blocks"], result["samples"] // tx_measure.FFT_SIZE)

    def test_continuous_signal_uses_everything(self):
        """Ein Dauersignal hat keine Bursts – dann darf nicht ausgewählt werden"""
        rate = 20e6
        mask = tx_measure.burst_blocks(noise_band(10.0, rate))
        self.assertTrue(mask.all())

    def test_noise_only_uses_everything(self):
        rate = 20e6
        generator = np.random.default_rng(11)
        noise = generator.normal(size=1 << 18) + 1j * generator.normal(size=1 << 18)
        self.assertTrue(tx_measure.burst_blocks(noise).all())


class CarrierDetection(unittest.TestCase):
    """
    Ohne Träger darf keine Zahl ausgegeben werden, die wie ein Ergebnis aussieht.
    Belegt an einer echten Aufnahme vom 2026-11-08: Rauschboden liegt bei 14,9 dB.
    """

    def test_noise_is_not_mistaken_for_a_carrier(self):
        rate = 20e6
        generator = np.random.default_rng(5)
        noise = 3.0 * (generator.normal(size=1 << 19) + 1j * generator.normal(size=1 << 19))
        result = tx_measure.analyse(noise, rate, 5825.0)
        self.assertFalse(result["carrierFound"])
        self.assertLess(result["peakToMedianDb"], tx_measure.MINIMUM_PEAK_TO_MEDIAN_DB)
        text = tx_measure.report(result)
        self.assertIn("KEIN TRÄGER", text)
        # Bandbreite und Flanken wären Rauschstatistik und dürfen nicht erscheinen
        self.assertNotIn("Belegte Bandbreite", text)
        self.assertNotIn("Flanken: ", text)

    def test_tone_is_recognised_as_a_carrier(self):
        rate = 20e6
        result = tx_measure.analyse(tone(3.0, rate), rate, 5825.0)
        self.assertTrue(result["carrierFound"])
        self.assertIn("Belegte Bandbreite", tx_measure.report(result))


class MaskProfile(unittest.TestCase):
    """
    Das Maskenprofil sagt, wie steil die Flanken abfallen – und damit, was weiter draußen
    zu erwarten ist
    """

    def test_profile_falls_with_distance(self):
        rate = 20e6
        frequencies, levels = tx_measure.spectrum(noise_band(10.0, rate), rate, 5825.0)
        profile = tx_measure.mask_profile_dbc(frequencies, levels, 5825.0)
        self.assertIn(5.0, profile)
        self.assertIn(7.5, profile)
        # Je weiter draußen, desto leiser
        for nearer, farther in zip(sorted(profile), sorted(profile)[1:]):
            self.assertLessEqual(profile[farther], profile[nearer])

    def test_ten_megahertz_signal_is_quiet_beyond_its_edge(self):
        rate = 20e6
        frequencies, levels = tx_measure.spectrum(noise_band(10.0, rate), rate, 5825.0)
        # Außerhalb von ±6 MHz liegt bei einem 10-MHz-Signal nichts mehr
        self.assertLess(tx_measure.level_beyond_dbc(frequencies, levels, 5825.0, 6.0), -20.0)

    def test_offsets_beyond_the_capture_are_absent(self):
        rate = 10e6
        frequencies, levels = tx_measure.spectrum(noise_band(5.0, rate), rate, 5825.0)
        profile = tx_measure.mask_profile_dbc(frequencies, levels, 5825.0)
        # Bei 10 MS/s reicht das Bild nur ±5 MHz; größere Abstände fehlen
        self.assertNotIn(7.5, profile)
        self.assertNotIn(10.0, profile)

    def test_two_captures_give_the_distance(self):
        """
        Das eigentliche Verfahren: Träger und Mautband getrennt aufnehmen, Differenz bilden.
        Hier mit einem Sender, der nur auf dem Kanal strahlt – der Abstand muss groß sein.
        """
        rate = 20e6
        carrier = tx_measure.analyse(noise_band(10.0, rate, amplitude=100.0), rate, 5825.0)
        # Dieselbe Verstärkung, nur die Mitte verschoben: dort liegt fast nichts
        quiet = tx_measure.analyse(noise_band(10.0, rate, amplitude=0.4, seed=7), rate, 5805.0)
        distance = tx_measure.compare(carrier, quiet)
        self.assertIsNotNone(distance)
        self.assertGreater(distance, 20.0)

    def test_compare_refuses_incomplete_input(self):
        rate = 20e6
        on_channel = tx_measure.analyse(noise_band(10.0, rate), rate, 5825.0)
        self.assertIsNone(tx_measure.compare(on_channel, on_channel))


class TotalPower(unittest.TestCase):
    """
    Für die Frage nach der Leistungsregelung zählt allein, dass der Pegel monoton fällt
    """

    def test_power_follows_the_amplitude(self):
        rate = 20e6
        levels = [tx_measure.total_power_dbfs(tone(3.0, rate, amplitude=amplitude))
                  for amplitude in (100.0, 50.0, 25.0, 12.5)]
        for earlier, later in zip(levels, levels[1:]):
            self.assertLess(later, earlier)
        # Halbe Amplitude ist ein Viertel der Leistung, also 6 dB
        self.assertAlmostEqual(levels[0] - levels[1], 6.02, delta=0.1)

    def test_full_scale_is_near_zero_dbfs(self):
        rate = 20e6
        self.assertAlmostEqual(tx_measure.total_power_dbfs(tone(3.0, rate, amplitude=127.0)), 0.0, delta=0.1)


class Robustness(unittest.TestCase):
    def test_empty_capture_is_rejected(self):
        with self.assertRaises(SystemExit):
            tx_measure.spectrum(np.zeros(4096, dtype=complex), 20e6, 5825.0)

    def test_short_capture_is_rejected(self):
        with self.assertRaises(SystemExit):
            tx_measure.spectrum(tone(3.0, 20e6, samples=16), 20e6, 5825.0)

    def test_report_says_that_levels_are_relative(self):
        rate = 20e6
        text = tx_measure.report(tx_measure.analyse(noise_band(10.0, rate), rate, 5805.0))
        self.assertIn("dBFS", text)
        self.assertIn("gleicher Verstärkung", text)

    def test_sample_rate_above_the_device_limit_is_known(self):
        """Der HackRF One kann höchstens 20 MS/s – die Grenze steht im Werkzeug"""
        self.assertEqual(tx_measure.MAXIMUM_SAMPLE_RATE_MHZ, 20.0)


if __name__ == "__main__":
    unittest.main()
