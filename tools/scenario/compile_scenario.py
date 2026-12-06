#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Übersetzt eine Szenario-Datei in die Zeitleiste für its-sim.

    compile_scenario.py szenario.yml zeitleiste.json [--map karte.cbrm]
"""
import argparse
import json
import os
import sys

import gpx
import scenario


def main(arguments=None):
    parser = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    parser.add_argument("scenario", help="Szenario-Datei (YAML)")
    parser.add_argument("timeline", help="Ausgabe: Zeitleiste (JSON)")
    parser.add_argument("--map", help="Straßenkarte (CBRM2), nötig für Fahrzeuge mit follow_roads")
    options = parser.parse_args(arguments)

    try:
        timeline, reports, light_reports = scenario.compile_scenario(options.scenario, options.map)
    except (scenario.ScenarioError, gpx.GpxError) as error:
        print(f"Fehler: {error}", file=sys.stderr)
        return 1
    except OSError as error:
        print(f"Fehler: {error.filename}: {error.strerror}", file=sys.stderr)
        return 1

    temporary = options.timeline + ".part"
    with open(temporary, "w", encoding="utf-8") as output:
        json.dump(timeline, output, separators=(",", ":"))
    os.replace(temporary, options.timeline)

    print(f"{timeline['name']}: Fahrt {timeline['duration']:.0f} s, {len(timeline['vehicles'])} Fahrzeug(e), "
          f"{len(timeline['trafficLights'])} Ampel(n)")
    for report in reports:
        start = f"steht bis {report['moves_at']:.1f} s" if "moves_at" in report else f"Start {report['start']:.1f} s"
        parts = [start, f"Ende {report['end']:.1f} s", f"Weg {report['path_length']} m"]
        if report["crosses_ego"]:
            if report["vehicle_at_crossing"] is None:
                parts.append("erreicht die Kreuzungsstelle nicht")
            else:
                slowest = report["slowest_before_crossing"] * 3.6
                braking = ", hält vorher an" if report["stopped"] else f", bremst vorher auf {slowest:.0f} km/h"
                parts.append(f"an der Kreuzungsstelle {report['vehicle_at_crossing'] - report['ego_at_crossing']:+.1f} s "
                             f"gegenüber dem Rad{braking if slowest < report['cruise'] * 3.6 - 1.0 else ''}")
        else:
            parts.append("kreuzt den Weg des Rads nicht")
        if report.get("indicates"):
            parts.append("blinkt vor der Ausfahrt aus dem Kreisverkehr")
        if "start_clamped" in report:
            parts.append(f"ACHTUNG: müsste {report['start_clamped']:.1f} s vor Szenario-Beginn starten")
        print(f"  {report['name']}: " + ", ".join(parts))
        if "ego_reaction" in report:
            reaction = report["ego_reaction"]
            if "stopped" in reaction and "resumed" in reaction:
                print(f"    Rad bremst bei {reaction['brake']:.1f} s, steht ab {reaction['stopped']:.1f} s, fährt bei "
                      f"{reaction['resumed']:.1f} s weiter und ist danach {reaction['delay']:.1f} s später dran")
            else:
                print(f"    Rad bremst bei {reaction['brake']:.1f} s (kommt bis zum Ende der Fahrt nicht mehr in Gang)")
    signal_names = {"green": "Grün", "amber": "Gelb", "red": "Rot", "red-amber": "Rot-Gelb"}
    for report in light_reports:
        print(f"  {report['name']}: Rad an der Haltlinie bei {report['arrival']:.1f} s, dann "
              f"{signal_names[report['state']]}, noch {report['remaining']:.1f} s")
    return 0


if __name__ == "__main__":
    sys.exit(main())
