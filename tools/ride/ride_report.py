#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Werkzeug zur Auswertung aufgezeichneter Fahrten, siehe docs/aufzeichnung.md.

    ride_report.py positions <aufzeichnung>                    Standorte für its-map-query (stdout)
    ride_report.py report <aufzeichnung> <kartenantworten>     Bericht (stdout)
                   [--csv <tabelle.csv>] [--timeline <zeitleiste.json>]
"""
import argparse
import json
import sys

import ride as ride_module


def main():
    parser = argparse.ArgumentParser(description="Aufgezeichnete Fahrt auswerten")
    commands = parser.add_subparsers(dest="command", required=True)
    positions = commands.add_parser("positions", help="Standorte für its-map-query ausgeben")
    positions.add_argument("recording")
    report = commands.add_parser("report", help="Bericht aus Aufzeichnung und Kartenantworten")
    report.add_argument("recording")
    report.add_argument("answers")
    report.add_argument("--csv", help="Tabelle mit einer Zeile je Standort schreiben")
    report.add_argument("--timeline", help="Zeitleiste für den Simulator schreiben")
    arguments = parser.parse_args()

    try:
        recorded = ride_module.read_ride(arguments.recording)
        if not recorded.fixes:
            raise ride_module.RideError("Aufzeichnung enthält keine Standorte")
        if arguments.command == "positions":
            print("\n".join(ride_module.positions(recorded)))
            return 0
        answers = ride_module.read_map_answers(arguments.answers, len(recorded.fixes))
        print(ride_module.report_text(recorded, ride_module.evaluate(recorded, answers)))
        if arguments.csv:
            with open(arguments.csv, "w", encoding="utf-8") as stream:
                stream.write("\n".join(ride_module.table(recorded, answers)) + "\n")
        if arguments.timeline:
            with open(arguments.timeline, "w", encoding="utf-8") as stream:
                json.dump(ride_module.timeline(recorded, "Aufgezeichnete Fahrt"), stream, separators=(",", ":"))
        return 0
    except (ride_module.RideError, OSError) as error:
        print(f"Fehler: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
