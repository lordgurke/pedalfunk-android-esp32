#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Smartphone-Simulator für its-rx: schickt Positionsmeldungen ("ego") wie die künftige App
und zeigt die empfangenen Events/Status an.

Das Rad pendelt langsam auf der Nord-Süd-Achse durch die Ego-Position von its-sim,
damit dessen Kreuzungsszenarien weiterhin Warnungen auslösen.
"""
import argparse
import asyncio
import json
import math
import time

import websockets

EARTH_RADIUS_M = 6371008.8


def offset_position(latitude, longitude, north_m, east_m):
    """Äquirektangulare Verschiebung – für einige Meter völlig ausreichend."""
    delta_latitude = math.degrees(north_m / EARTH_RADIUS_M)
    delta_longitude = math.degrees(east_m / (EARTH_RADIUS_M * math.cos(math.radians(latitude))))
    return latitude + delta_latitude, longitude + delta_longitude


async def send_positions(websocket, arguments):
    started = time.monotonic()
    interval = 1.0 / arguments.rate
    while True:
        elapsed = (time.monotonic() - started) % arguments.period
        # Von -span/2 bis +span/2 nach Norden, dann von vorn
        north = -arguments.span / 2 + arguments.speed * elapsed
        latitude, longitude = offset_position(arguments.latitude, arguments.longitude, north, 0.0)
        await websocket.send(json.dumps({
            "type": "ego",
            "lat": round(latitude, 8),
            "lon": round(longitude, 8),
            "speed": arguments.speed,
            "heading": 0.0,
            "accuracy": 3.0,
            "ageMs": 120,
        }))
        await asyncio.sleep(interval)


async def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--url", default="ws://127.0.0.1:8765/ws")
    parser.add_argument("--latitude", type=float, default=52.5163)
    parser.add_argument("--longitude", type=float, default=13.3777)
    parser.add_argument("--speed", type=float, default=1.0, help="Radgeschwindigkeit [m/s]")
    parser.add_argument("--span", type=float, default=20.0, help="Pendelstrecke [m]")
    parser.add_argument("--period", type=float, default=20.0, help="Periode [s] (wie its-sim)")
    parser.add_argument("--rate", type=float, default=5.0, help="Positionsrate [Hz]")
    parser.add_argument("--live", action="store_true", help="Lagebild-Strom abonniert lassen")
    parser.add_argument("--duration", type=float, default=0.0, help="Nach N Sekunden beenden (0 = endlos)")
    arguments = parser.parse_args()

    for attempt in range(30):
        try:
            websocket = await websockets.connect(arguments.url)
            break
        except OSError:
            await asyncio.sleep(1)
    else:
        raise SystemExit(f"its-rx unter {arguments.url} nicht erreichbar")

    async with websocket:
        if not arguments.live:
            await websocket.send(json.dumps({"type": "subscribe", "live": False}))
        # Absichtlich ungültige Meldung: muss als egoRejected gezählt werden
        await websocket.send(json.dumps({"type": "ego", "lat": 999, "lon": 13.0, "ageMs": 0}))

        sender = asyncio.create_task(send_positions(websocket, arguments))
        started = time.monotonic()
        situation_count = 0
        try:
            async for raw in websocket:
                message = json.loads(raw)
                kind = message.get("type")
                if kind == "situation":
                    situation_count += 1
                    continue
                elapsed = time.monotonic() - started
                if kind == "event":
                    details = {key: message.get(key) for key in ("level", "stationId", "stationType", "sector", "timeToConflict", "cause") if message.get(key) is not None}
                    print(f"{elapsed:6.1f}s EVENT  {message['kind']:<16} {details}", flush=True)
                elif kind in ("hello", "status"):
                    stats = message.get("stats", {})
                    print(f"{elapsed:6.1f}s {kind.upper():<6} egoSource={message.get('egoSource')} fix={message.get('egoFix')} "
                          f"cam={stats.get('cam')} egoRejected={stats.get('egoRejected')} situations={situation_count}", flush=True)
                if arguments.duration and elapsed > arguments.duration:
                    break
        finally:
            sender.cancel()
    print(f"Lagebild-Nachrichten empfangen: {situation_count}", flush=True)


if __name__ == "__main__":
    asyncio.run(main())
