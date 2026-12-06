#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Die Rechnung hinter Messung B (docs/senden.md). Geprüft wird gegen Werte, die sich von Hand
nachrechnen lassen – eine falsche Konstante in der Freiraumdämpfung verschiebt sonst stillschweigend
jede EIRP-Angabe des Projekts.
"""
import unittest

import eirp


class FreeSpaceLoss(unittest.TestCase):
    def test_matches_the_textbook_formula_in_kilometres(self):
        # 32,44 dB ist die Konstante für Kilometer und MHz: bei 1 km und 1 MHz genau das
        self.assertAlmostEqual(eirp.free_space_loss_db(1000.0, 1.0), 32.44, places=1)

    def test_one_metre_at_one_megahertz(self):
        # Für Meter sind es 60 dB weniger
        self.assertAlmostEqual(eirp.free_space_loss_db(1.0, 1.0), -27.56, places=2)

    def test_doubling_the_distance_costs_six_decibels(self):
        near = eirp.free_space_loss_db(10.0, 5825.0)
        far = eirp.free_space_loss_db(20.0, 5825.0)
        self.assertAlmostEqual(far - near, 6.02, places=2)

    def test_the_value_used_in_the_plan(self):
        # docs/plan-senden.md rechnet mit 88 dB über 100 m bei 5825 MHz; exakt sind es 87,75
        self.assertAlmostEqual(eirp.free_space_loss_db(100.0, 5825.0), 87.75, places=2)

    def test_rejects_nonsense(self):
        for distance, frequency in ((0.0, 5825.0), (-1.0, 5825.0), (10.0, 0.0)):
            with self.assertRaises(ValueError):
                eirp.free_space_loss_db(distance, frequency)


class Eirp(unittest.TestCase):
    def test_rssi_and_distance_give_the_transmitted_power(self):
        # 61,7 dB Dämpfung über 5 m; -56 dBm empfangen mit 2 dBi macht gut 4 dBm EIRP
        value = eirp.eirp_from_rssi(-56.0, 5.0, 5825.0, 2.0)
        self.assertAlmostEqual(value, 3.7, places=1)

    def test_a_stronger_signal_means_a_stronger_transmitter(self):
        weak = eirp.eirp_from_rssi(-70.0, 10.0, 5825.0, 5.0)
        strong = eirp.eirp_from_rssi(-60.0, 10.0, 5825.0, 5.0)
        self.assertAlmostEqual(strong - weak, 10.0, places=6)

    def test_receiver_gain_is_subtracted(self):
        # Eine bessere Empfangsantenne heißt: derselbe Pegel braucht weniger Sendeleistung
        plain = eirp.eirp_from_rssi(-60.0, 10.0, 5825.0, 0.0)
        better = eirp.eirp_from_rssi(-60.0, 10.0, 5825.0, 6.0)
        self.assertAlmostEqual(plain - better, 6.0, places=6)

    def test_distance_is_the_inverse_of_the_level(self):
        for distance in (1.0, 12.5, 65.0, 150.0):
            level = -60.0
            value = eirp.eirp_from_rssi(level, distance, 5825.0, 5.0)
            back = eirp.distance_for_eirp(value, level, 5825.0, 5.0)
            self.assertAlmostEqual(back, distance, places=6)


class Plausibility(unittest.TestCase):
    def test_the_measurement_from_2026_11_09_is_rejected(self):
        """10 cm Abstand, -58 dBm: rechnerisch 0,3 µW, und damit in sich widersprüchlich"""
        objections = eirp.plausibility(-58.0, 0.1)
        self.assertEqual(len(objections), 1)
        self.assertIn("kein Fernfeld", objections[0])

    def test_a_proper_distance_passes(self):
        self.assertEqual(eirp.plausibility(-58.0, 3.0), [])

    def test_an_overloaded_receiver_is_rejected(self):
        objections = eirp.plausibility(-19.0, 3.0)
        self.assertEqual(len(objections), 1)
        self.assertIn("übersteuert", objections[0])

    def test_both_objections_can_apply(self):
        self.assertEqual(len(eirp.plausibility(-10.0, 0.1)), 2)

    def test_the_contradiction_is_what_gives_it_away(self):
        """
        Die Widerlegung in Zahlen: Wäre die EIRP so klein, wie 10 cm sie rechnen, dann hätte
        derselbe Aufbau über 2 m nichts mehr empfangen – empfangen wurden aber 194 von 195.
        """
        tiny = eirp.eirp_from_rssi(-58.0, 0.1, 5825.0, 5.0)
        at_two_metres = tiny - eirp.free_space_loss_db(2.0, 5825.0) + 5.0
        self.assertLess(at_two_metres, eirp.SENSITIVITY_DBM["ath9k"],
                        "unter der Schwelle: der Widerspruch, der die Messung erledigt")


class Verdict(unittest.TestCase):
    def test_the_gate_is_the_nominal_ten_decibels(self):
        """Das Kriterium aus plan-senden.md: 10 dB unter 14 dBm, also höchstens 4 dBm EIRP"""
        text, passed = eirp.verdict(4.0)
        self.assertTrue(passed, text)
        self.assertIn("10.0 dB Reserve", text)

    def test_just_above_the_gate_does_not_pass(self):
        text, passed = eirp.verdict(4.5)
        self.assertFalse(passed)
        self.assertIn("das Gate verlangt 10 dB", text)

    def test_the_worst_case_is_named_even_when_it_passes(self):
        """Nominal bestanden heißt nicht, dass die Reserve im schlechtesten Fall noch steht"""
        text, passed = eirp.verdict(4.0)
        self.assertTrue(passed)
        self.assertIn("im schlechtesten Fall aber nur 5.0 dB", text)

    def test_plenty_of_margin_passes_in_the_worst_case_too(self):
        text, passed = eirp.verdict(-2.0)
        self.assertTrue(passed)
        self.assertIn("auch im schlechtesten Fall", text)

    def test_above_the_limit_says_do_not_transmit(self):
        text, passed = eirp.verdict(12.0)
        self.assertFalse(passed)
        self.assertIn("Nicht senden", text)


if __name__ == "__main__":
    unittest.main()
