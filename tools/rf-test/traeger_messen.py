#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0
"""
Trägertest über die PHY messen (docs/senden.md): Konsole des ESP mitlesen und den HackRF auf die
Marker hin auslösen.

Die Firmware meldet „TRAEGER AN" und „TRAEGER AUS"; darauf nimmt dieses Werkzeug je ein Fenster
auf – einmal mit Träger und einmal ohne. Das Stillefenster ist die Gegenprobe: Ohne sie wäre ein
gefundener Pegel nicht von einem Fremdsignal zu unterscheiden.

Der HackRF wird dabei **2 MHz neben** die Trägerfrequenz abgestimmt, weil sein LO-Leck immer genau
in der Mitte sitzt und dort alles überdeckt.

    FIRMWARE_DIST=pedalfunk-esp32c5-tx-5825-tone-carrier12-carrier72 \
        docker compose run --rm flash-firmware
    python3 tools/rf-test/traeger_messen.py <Zielverzeichnis>

Auswertung mit traeger_auswerten.py.
"""
import os
import subprocess
import sys
import time

import serial

SAMPLE_RATE = 10_000_000
SECONDS = 1
# Abstand zur Mittenfrequenz, damit das LO-Leck des HackRF nicht mitgemessen wird
OFFSET_HZ = 2_000_000
LNA = int(os.environ.get("LNA", "24"))
VGA = int(os.environ.get("VGA", "32"))
DEVICE = os.environ.get("ESP_DEVICE", "/dev/ttyACM0")
# So lange wird auf Marker gewartet; die Firmware beginnt nach rund 5 s
TIMEOUT_S = 150


def record(out_dir: str, mhz: int, label: str) -> None:
    center = mhz * 1_000_000 - OFFSET_HZ
    path = os.path.join(out_dir, f"{mhz}-{label}.iq")
    subprocess.run(
        ["hackrf_transfer", "-r", path, "-f", str(center), "-s", str(SAMPLE_RATE),
         "-n", str(SAMPLE_RATE * SECONDS), "-l", str(LNA), "-g", str(VGA), "-a", "1"],
        check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    print(f"  aufgenommen: {path}", flush=True)


def main() -> None:
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    out_dir = sys.argv[1]
    os.makedirs(out_dir, exist_ok=True)

    port = serial.Serial(DEVICE, 115200, timeout=1)
    # Reset auslösen, damit die Messreihe von vorn beginnt
    port.setDTR(False)
    port.setRTS(True)
    port.setRTS(False)

    deadline = time.time() + TIMEOUT_S
    section = 0
    pending = None
    while time.time() < deadline:
        raw = port.readline()
        if not raw:
            continue
        line = raw.decode("utf-8", "replace").strip()
        if "TRAEGER" not in line and "Stillefenster" not in line:
            continue
        print(line, flush=True)
        if "TRAEGER AN" in line:
            section += 1
            marker = int(line.split("MHz")[0].split()[-1])
            record(out_dir, marker, f"a{section}-{marker}-traeger")
            pending = (section, marker)
        elif "TRAEGER AUS" in line and pending is not None:
            # Kurz warten, damit der Sender sicher aus ist
            time.sleep(1)
            section_number, marker = pending
            record(out_dir, marker, f"a{section_number}-{marker}-stille")
            pending = None
    print(f"fertig, {section} Abschnitte", flush=True)


if __name__ == "__main__":
    main()
