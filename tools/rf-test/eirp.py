#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0
"""
Messung B aus docs/senden.md: die abgestrahlte Leistung des ESP über das Linkbudget.

Ein kalibrierter Messempfänger fehlt, ein absoluter Bezug ist aber vorhanden – die gemessene
Empfindlichkeit der vorhandenen Empfänger (docs/rf-test.md, Vergleichsmessung 2026-10-23). Damit
gilt für einen bekannten Abstand

    EIRP = RSSI + FSPL(d, f) - G_rx

und ohne RSSI, allein über den Abstand, bei dem die Rahmenrate auf 50 % fällt

    EIRP = Empfindlichkeit + FSPL(d_50, f) - G_rx

Die zweite Form braucht kein kalibriertes RSSI und ist deshalb die belastbarere; die erste kommt
mit wenigen Metern aus. Beide zusammen sind die Querprüfung.

Dieses Werkzeug rechnet und bewertet nur – gemessen wird mit rf-test.sh (Pi) oder einem zweiten
ESP. Es verbindet sich zu nichts.
"""
import argparse
import math

# Grenze für den Eigenbetrieb: 25 mW EIRP im SRD-Band 5725 bis 5875 MHz (EN 300 440)
SRD_LIMIT_DBM = 14.0
# Empfindlichkeit der Empfänger bei 50 % Rahmenrate (docs/rf-test.md)
SENSITIVITY_DBM = {
    # 2763 Rahmen fehlerfrei bei -82 dBm, Schwelle bei TX-VGA ~19
    "esp32c5": -91.0,
    # Rund 16 dB schlechter als der ESP, gemessen am 2026-10-23 über die Luft
    "ath9k": -75.0,
}
# Antennengewinn der Empfänger in dBi, soweit bekannt
RECEIVER_GAIN_DBI = {
    "esp32c5": 2.0,
    "ath9k": 5.0,
}
"""
Unsicherheit der Rechnung in dB. Sie steckt in der RSSI-Skala des Empfängers (±3 dB), im
Antennengewinn (±2 dB) und darin, dass der Freiraum keiner ist – Boden- und Wandreflexionen
verschieben den Pegel über kurze Strecken um mehrere dB. Bei 10 dB geplanter Reserve zum
Grenzwert trägt das.
"""
UNCERTAINTY_DB = 5.0
"""
Kleinster Abstand, für den die Freiraumformel taugt.

Bei 5825 MHz ist die Wellenlänge 5,15 cm. Die Fraunhofer-Grenze 2·D²/λ liegt für eine Stabantenne
von rund 10 cm Länge bei etwa 40 cm; darunter ist die Richtcharakteristik nicht ausgebildet, der
Antennengewinn gilt nicht, und die Antennen koppeln direkt. Ein Meter ist der Sicherheitsabstand
dazu – alles darunter ist keine Messung, sondern eine Zahl.
"""
MINIMUM_DISTANCE_M = 1.0
"""
Oberhalb dieses Pegels ist der Empfänger übersteuert und sein RSSI bedeutungslos.

Ein WLAN-Frontend arbeitet linear bis etwa -30 dBm. Darüber regelt die Verstärkungsregelung ab,
der gemeldete Wert wird unsinnig – und Rahmen kommen weiter an, der Empfang verrät den Fehler
also nicht.
"""
OVERLOAD_DBM = -30.0


def free_space_loss_db(distance_m: float, frequency_mhz: float) -> float:
    """
    Freiraumdämpfung nach ITU-R P.525, mit dem Abstand in Metern.

    32,44 dB gilt für Kilometer und MHz; für Meter sind das 60 dB weniger.
    """
    if distance_m <= 0 or frequency_mhz <= 0:
        raise ValueError("Abstand und Frequenz müssen positiv sein")
    return -27.56 + 20 * math.log10(distance_m) + 20 * math.log10(frequency_mhz)


def eirp_from_rssi(rssi_dbm: float, distance_m: float, frequency_mhz: float,
                   receiver_gain_dbi: float) -> float:
    """Abgestrahlte Leistung des Senders aus einem gemessenen Empfangspegel"""
    return rssi_dbm + free_space_loss_db(distance_m, frequency_mhz) - receiver_gain_dbi


def plausibility(rssi_dbm: float, distance_m: float) -> list[str]:
    """
    Einwände gegen eine Messung, bevor aus ihr eine Leistungsangabe wird.

    Am 2026-11-09 ergab eine Messung über 10 cm rechnerisch -35 dBm EIRP, also 0,3 µW – ein Wert,
    mit dem derselbe Aufbau über 2 m nichts mehr hätte empfangen dürfen. Solche Widersprüche sind
    einer Zahl nicht anzusehen, deshalb stehen sie hier.
    """
    objections = []
    if distance_m < MINIMUM_DISTANCE_M:
        objections.append(
            f"Abstand {distance_m:.2f} m ist kein Fernfeld (unter {MINIMUM_DISTANCE_M:.0f} m). "
            "Die Freiraumformel gilt dort nicht, der Antennengewinn auch nicht")
    if rssi_dbm > OVERLOAD_DBM:
        objections.append(
            f"Empfangspegel {rssi_dbm:.0f} dBm über {OVERLOAD_DBM:.0f} dBm: Der Empfänger ist "
            "übersteuert, sein RSSI ist dann bedeutungslos")
    return objections


def distance_for_eirp(eirp_dbm: float, level_dbm: float, frequency_mhz: float,
                      receiver_gain_dbi: float) -> float:
    """
    Abstand, bei dem eine EIRP den genannten Pegel erzeugt – die Umkehrung, um vor der Messung zu
    wissen, wie weit auseinander die Geräte müssen.
    """
    loss_db = eirp_dbm - level_dbm + receiver_gain_dbi
    return 10 ** ((loss_db + 27.56 - 20 * math.log10(frequency_mhz)) / 20)


# Das Gate aus Stufe 5: mindestens so viel Abstand zum Grenzwert
REQUIRED_MARGIN_DB = 10.0


def verdict(eirp_dbm: float) -> tuple[str, bool]:
    """
    Bewertung gegen den Grenzwert, nominal und im schlechtesten Fall.

    Das Gate aus plan-senden.md verlangt mindestens 10 dB Abstand zu 14 dBm, also eine EIRP von
    höchstens 4 dBm. Das ist der nominale Wert; zusätzlich wird die obere Kante des
    Unsicherheitsbereichs genannt, denn eine Reserve, die nur im Mittel besteht, ist keine. Beide
    Zahlen stehen da, damit die Entscheidung nicht an einer stillschweigend verschärften
    Auslegung hängt.
    """
    nominal = SRD_LIMIT_DBM - eirp_dbm
    worst = SRD_LIMIT_DBM - (eirp_dbm + UNCERTAINTY_DB)
    if worst < 0.0:
        return (f"ÜBER dem Grenzwert von {SRD_LIMIT_DBM:.0f} dBm, im schlechtesten Fall um "
                f"{-worst:.1f} dB. Nicht senden", False)
    if nominal < REQUIRED_MARGIN_DB:
        return (f"Nur {nominal:.1f} dB unter dem Grenzwert, im schlechtesten Fall {worst:.1f} dB – "
                f"das Gate verlangt {REQUIRED_MARGIN_DB:.0f} dB", False)
    if worst < REQUIRED_MARGIN_DB:
        return (f"Gate nominal bestanden: {nominal:.1f} dB Reserve, im schlechtesten Fall aber nur "
                f"{worst:.1f} dB", True)
    return (f"Gate bestanden: {nominal:.1f} dB Reserve, auch im schlechtesten Fall noch "
            f"{worst:.1f} dB", True)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--receiver", choices=sorted(SENSITIVITY_DBM), default="ath9k",
                        help="Messempfänger; bestimmt Empfindlichkeit und Antennengewinn")
    parser.add_argument("--frequency", type=float, default=5825.0, help="MHz")
    parser.add_argument("--gain", type=float, default=None,
                        help="Antennengewinn des Empfängers in dBi, sonst der hinterlegte Wert")
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--rssi", type=float, metavar="DBM",
                       help="gemessener Empfangspegel; braucht --distance")
    group.add_argument("--half-rate-distance", type=float, metavar="METER",
                       help="Abstand, bei dem die Rahmenrate auf 50 %% fällt")
    group.add_argument("--plan", type=float, metavar="DBM",
                       help="nur rechnen: Abstände für eine erwartete EIRP")
    parser.add_argument("--distance", type=float, default=None, help="Abstand in Metern")
    arguments = parser.parse_args()

    gain = arguments.gain if arguments.gain is not None else RECEIVER_GAIN_DBI[arguments.receiver]
    sensitivity = SENSITIVITY_DBM[arguments.receiver]

    if arguments.plan is not None:
        print(f"Erwartete EIRP {arguments.plan:.1f} dBm, Empfänger {arguments.receiver} "
              f"({gain:.1f} dBi, 50 % bei {sensitivity:.0f} dBm)")
        print(f"  50-%-Schwelle bei etwa "
              f"{distance_for_eirp(arguments.plan, sensitivity, arguments.frequency, gain):.0f} m")
        for level in (-40.0, -50.0, -60.0, -70.0):
            distance = distance_for_eirp(arguments.plan, level, arguments.frequency, gain)
            print(f"  Pegel {level:.0f} dBm bei {distance:6.1f} m")
        return

    if arguments.half_rate_distance is not None:
        distance = arguments.half_rate_distance
        eirp = eirp_from_rssi(sensitivity, distance, arguments.frequency, gain)
        basis = f"50-%-Schwelle bei {distance:.1f} m, Empfindlichkeit {sensitivity:.0f} dBm"
    else:
        if arguments.distance is None:
            raise SystemExit("--rssi braucht --distance")
        distance = arguments.distance
        eirp = eirp_from_rssi(arguments.rssi, distance, arguments.frequency, gain)
        basis = f"RSSI {arguments.rssi:.0f} dBm bei {distance:.1f} m"

    objections = plausibility(arguments.rssi if arguments.rssi is not None else sensitivity, distance)
    loss = free_space_loss_db(distance, arguments.frequency)
    print(f"Empfänger {arguments.receiver}, {arguments.frequency:.0f} MHz, Gewinn {gain:.1f} dBi")
    print(f"Grundlage:  {basis}")
    print(f"FSPL:       {loss:.1f} dB über {distance:.1f} m")
    print(f"EIRP:       {eirp:.1f} dBm  (±{UNCERTAINTY_DB:.0f} dB), also "
          f"{10 ** (eirp / 10):.2f} mW")
    print(f"Grenzwert:  {SRD_LIMIT_DBM:.0f} dBm (25 mW EIRP, EN 300 440)")
    if objections:
        print()
        for objection in objections:
            print(f"UNGÜLTIG:   {objection}")
        print("Bewertung:  keine – die Messung trägt die Zahl nicht")
        raise SystemExit(2)
    text, passed = verdict(eirp)
    print(f"Bewertung:  {text}")
    raise SystemExit(0 if passed else 1)


if __name__ == "__main__":
    main()
