#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Liest den USB-Strom des ESP32 (docs/esp32.md) für eine Weile mit und gibt eine JSON-Zeile aus:
erster und letzter Status, Zahl der Frames insgesamt und vom Testsender, Median des RSSI vom Testsender. Nur lesend; DTR und RTS
bleiben, wie der Kernel sie setzt (setzt den ESP nicht zurück).
"""
import argparse
import json
import os
import select
import statistics
import struct
import sys
import time
import tty
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "esp-sim"))
from usb_stream import DIAGNOSTICS_FIELDS, DIAGNOSTICS_FORMAT, STATUS_FORMAT, cobs_decode  # noqa: E402

# Abstand der Testrahmen: 5,35 ms – größere Lücken heißen verlorene Rahmen
GAP_THRESHOLD_US = 20_000


def parse_status(payload: bytes) -> dict:
    version, major, minor, patch, channel, flags, received, queue_full, usb_full, esp_time = \
        struct.unpack_from(STATUS_FORMAT, payload)
    status = {"protocolVersion": version, "firmware": f"{major}.{minor}.{patch}", "channelMhz": channel,
              "radioReady": bool(flags & 1), "receivedFrames": received, "queueFull": queue_full,
              "usbFull": usb_full, "espTimeMicros": esp_time}
    # Diagnosezähler hängen ab Firmware 0.2 hinten an
    if len(payload) >= 27 + 20:
        status["diagnostics"] = dict(zip(DIAGNOSTICS_FIELDS, struct.unpack_from(DIAGNOSTICS_FORMAT, payload, 27)))
    return status


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--device", default="/dev/ttyACM0")
    parser.add_argument("--seconds", type=float, default=3.0, help="so lange mitlesen")
    parser.add_argument("--first-status", action="store_true", help="beim ersten Status aufhören")
    parser.add_argument("--source-mac", default="02:00:00:00:be:ef", help="Absender des Testsenders (Adresse 2)")
    arguments = parser.parse_args()
    source = bytes.fromhex(arguments.source_mac.replace(":", ""))

    fd = os.open(arguments.device, os.O_RDONLY | os.O_NOCTTY | os.O_NONBLOCK)
    tty.setraw(fd)
    result = {"firstStatus": None, "lastStatus": None, "frames": 0, "framesFromSource": 0, "errors": 0,
              "maxGapMs": 0.0, "gapsOver20ms": 0}
    last_source_time = None
    source_rssi = []
    buffer = b""
    end = time.monotonic() + arguments.seconds
    try:
        while time.monotonic() < end:
            ready, _, _ = select.select([fd], [], [], max(0.0, end - time.monotonic()))
            if not ready:
                continue
            buffer += os.read(fd, 65536)
            *records, buffer = buffer.split(b"\x00")
            for record in filter(None, records):
                try:
                    data = cobs_decode(record)
                except ValueError:
                    result["errors"] += 1
                    continue
                if data[0] == 0x02 and len(data) >= 28 + 4:
                    status = parse_status(data[1:-4])
                    result["firstStatus"] = result["firstStatus"] or status
                    result["lastStatus"] = status
                    if arguments.first_status:
                        end = 0
                elif data[0] == 0x01 and len(data) >= 11 + 16 + 4:
                    result["frames"] += 1
                    # Frame ab Byte 11: Frame Control, Duration, Adresse 1, Adresse 2 (Absender)
                    if data[11 + 10:11 + 16] == source:
                        result["framesFromSource"] += 1
                        # Datensatz: Typ, ESP-Zeit (8 Byte), RSSI (int8), Flags, Frame
                        source_rssi.append(struct.unpack_from("<b", data, 9)[0])
                        esp_time = struct.unpack_from("<Q", data, 1)[0]
                        if last_source_time is not None:
                            gap = esp_time - last_source_time
                            result["maxGapMs"] = max(result["maxGapMs"], gap / 1000)
                            result["gapsOver20ms"] += gap > GAP_THRESHOLD_US
                        last_source_time = esp_time
    finally:
        os.close(fd)
    result["rssiMedianDbm"] = statistics.median(source_rssi) if source_rssi else None
    print(json.dumps(result))


if __name__ == "__main__":
    main()
