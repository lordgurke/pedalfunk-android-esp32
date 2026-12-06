#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Stellt den ESP32-Empfänger am USB nach (docs/esp32.md): schreibt den USB-Strom – Frames und jede
Sekunde einen Status – in eine FIFO, aus der its-rx mit link.source = serial liest.

Quellen:
  --interface IF          GeoNetworking-Rahmen eines Interfaces mitlesen (z.B. its-sim auf lo)
  --broker URL --topic T  rohe 802.11-Frames per MQTT, z.B. vom OpenTrafficMap-Node; Argumente und
                          Umgebungsvariablen (ITS_MQTT_*) wie bei der MQTT-Brücke

Mit --capture DATEI --duration S entsteht statt dessen ein Mitschnitt (wie in der App, docs/esp32.md), den die
Debug-Seite der App statt des ESP abspielen kann.

Eine eigene Position gehört in so einen Mitschnitt dazu (Typ 0x11), sonst hat die Wiedergabe keinen Fix und
bewertet nichts. Sie kommt entweder fest (--position) oder als Fahrt aus derselben Zeitleiste, die its-sim
abspielt (--scenario). Die Zeitleiste wird dabei am ersten empfangenen Rahmen ausgerichtet: its-sim schickt
seine erste CAM, sobald das früheste Fahrzeug losfährt, und alle 100 ms eine weitere – genauer lässt sich der
Nullpunkt von außen nicht bestimmen.

Eine FIFO statt eines pty, weil esp-sim und its-rx in getrennten Containern laufen: Ein pty gehört
zur devpts-Instanz seines Containers, eine FIFO auf einem gemeinsamen Volume sehen beide.
Es wird nichts gefunkt.
"""
import argparse
import json
import logging
import os
import queue
import socket
import stat
import sys
import threading
import time
from pathlib import Path
from urllib.parse import urlparse

from its_mqtt_bridge import ETHERTYPE_GEONETWORKING, FrameError, ethernet_to_dot11
from usb_stream import CaptureWriter, encode_frame, encode_position, encode_status, has_valid_fcs

log = logging.getLogger("esp-sim")

FIRMWARE_VERSION = (0, 0, 0)
CHANNEL_MHZ = 5900
RSSI_DBM = -70
# Wie die Warteschlange im ESP: Was darüber hinaus wartet, wird verworfen und gezählt
QUEUE_LIMIT = 256
# Wie oft die App ihre Position in den Mitschnitt schreibt
POSITION_RATE_HZ = 5
# Genauigkeit, die der Mitschnitt für die erfundene Position ausweist
POSITION_ACCURACY_M = 3.0


class EgoTrack:
    """
    Eigene Position für den Mitschnitt (Typ 0x11): entweder fest oder als Fahrt aus einer Zeitleiste
    von tools/scenario. Die Zeitleiste trägt sie in genau den Feldern, die der Datensatz braucht:
    ego.samples = [[Breite, Länge, Tempo m/s, Kurs, Drehrate °/s], …] im Abstand ego.interval.
    """

    def __init__(self, fixed=None, timeline=None):
        self.fixed = fixed
        self.samples = None
        if timeline is not None:
            ego = timeline.get("ego") or {}
            self.samples = ego.get("samples") or None
            self.interval = ego.get("interval")
            if not self.samples or not self.interval:
                raise SystemExit("Zeitleiste ohne ego.samples – mit tools/scenario erzeugt?")
            # its-sim schickt die erste CAM, wenn das früheste Fahrzeug losfährt; Ampeln senden ab 0
            starts = [vehicle.get("start", 0.0) for vehicle in timeline.get("vehicles") or []]
            if timeline.get("trafficLights"):
                starts.append(0.0)
            self.first_send = min(starts, default=0.0)

    @property
    def needs_frame_anchor(self) -> bool:
        """Eine Fahrt muss an den Rahmen ausgerichtet werden, eine feste Position nicht"""
        return self.samples is not None

    def at(self, scenario_seconds):
        """
        @return (Breite, Länge, Tempo, Kurs, Drehrate) oder None, wenn die Zeitleiste dort nichts hat
        """
        if self.samples is None:
            return self.fixed
        index = int(round(scenario_seconds / self.interval))
        if index < 0 or index >= len(self.samples):
            return None
        latitude, longitude, speed, heading, yaw_rate = self.samples[index]
        return latitude, longitude, speed, heading, yaw_rate


class SimulatedEsp:
    def __init__(self, output: Path, ego: EgoTrack = None, clock=time.monotonic):
        self.output = output
        self.frames = queue.Queue()
        self.clock = clock
        self.start = self.clock()
        self.received = 0
        self.queue_full = 0
        self.usb_full = 0
        self.ego = ego
        self.positions = 0
        # Zeitpunkt des ersten Rahmens: Nullpunkt der Zeitleiste (siehe EgoTrack)
        self.first_frame = None

    def esp_time_micros(self) -> int:
        return int((self.clock() - self.start) * 1_000_000)

    def receive(self, dot11: bytes, has_fcs: bool):
        """Aus dem Empfangs-Thread: wie der Rückruf des WLAN-Treibers im ESP"""
        self.received += 1
        if self.first_frame is None:
            self.first_frame = self.clock()
        if self.frames.qsize() >= QUEUE_LIMIT:
            self.queue_full += 1
            return
        self.frames.put(encode_frame(dot11, self.esp_time_micros(), RSSI_DBM, has_fcs))

    def status(self) -> bytes:
        return encode_status(FIRMWARE_VERSION, CHANNEL_MHZ, True, self.received & 0xFFFFFFFF,
                             self.queue_full & 0xFFFFFFFF, self.usb_full & 0xFFFFFFFF, self.esp_time_micros())

    def open_output(self):
        if not self.output.exists():
            os.mkfifo(self.output)
            os.chmod(self.output, 0o666)
        elif not stat.S_ISFIFO(self.output.stat().st_mode):
            raise SystemExit(f"{self.output} ist keine FIFO")
        log.info("Warte auf its-rx an %s", self.output)
        # Blockiert, bis its-rx die FIFO zum Lesen öffnet
        stream = open(self.output, "wb", buffering=0)
        log.info("its-rx liest mit")
        # Wie die Firmware: Trennzeichen vorweg, damit Reste davor nicht am ersten Datensatz kleben
        stream.write(b"\x00")
        return stream

    def run(self):
        while True:
            stream = self.open_output()
            try:
                self.write_until_closed(stream)
            except BrokenPipeError:
                log.info("its-rx hat die FIFO geschlossen")
            finally:
                try:
                    stream.close()
                except OSError:
                    pass

    def position(self):
        """
        Positionsdatensatz für jetzt, oder None (keine Spur gewünscht, Zeitleiste noch nicht verankert
        oder schon zu Ende)
        """
        if self.ego is None:
            return None
        now = self.clock()
        if self.ego.needs_frame_anchor:
            if self.first_frame is None:
                # Vor dem ersten Rahmen steht der Nullpunkt der Zeitleiste noch nicht fest
                return None
            scenario_seconds = now - self.first_frame + self.ego.first_send
        else:
            scenario_seconds = now - self.start
        sample = self.ego.at(scenario_seconds)
        if sample is None:
            return None
        latitude, longitude, speed, heading, yaw_rate = sample
        return encode_position(int((now - self.start) * 1_000_000), latitude, longitude, speed_mps=speed,
                               heading_deg=heading, accuracy_m=POSITION_ACCURACY_M,
                               clock_time_ms=int(time.time() * 1000), yaw_rate_deg_per_sec=yaw_rate,
                               # Im Stand hat die erfundene Spur trotzdem einen Kurs
                               heading_trusted=True)

    def write_until_closed(self, stream, until=None):
        next_status = self.clock()
        next_position = self.clock()
        while until is None or self.clock() < until:
            now = self.clock()
            if now >= next_status:
                stream.write(self.status())
                next_status = now + 1.0
            if now >= next_position:
                record = self.position()
                if record is not None:
                    stream.write(record)
                    self.positions += 1
                next_position = now + 1.0 / POSITION_RATE_HZ
            deadline = next_status if self.ego is None else min(next_status, next_position)
            try:
                stream.write(self.frames.get(timeout=max(0.0, deadline - self.clock())))
            except queue.Empty:
                pass

    def capture(self, path: Path, seconds: float):
        """Schreibt den Strom für die angegebene Zeit in einen Mitschnitt statt in die FIFO ("-" = stdout)"""
        output = sys.stdout.buffer if str(path) == "-" else open(path, "wb")
        try:
            writer = CaptureWriter(output, clock=self.clock)
            writer.write(b"\x00")
            self.write_until_closed(writer, until=self.clock() + seconds)
            output.flush()
        finally:
            if output is not sys.stdout.buffer:
                output.close()
        log.info("Mitschnitt geschrieben: %s (%d Frames, %d Positionen)", path, self.received, self.positions)
        if self.ego is not None and self.positions == 0:
            log.warning("Keine Position im Mitschnitt: kein Rahmen empfangen, also kein Nullpunkt für die "
                        "Zeitleiste – läuft its-sim?")


def read_interface(esp: SimulatedEsp, interface: str):
    # Nur der Empfangspfad für GeoNetworking: auf lo kommt so jeder Frame genau einmal an
    sniffer = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(ETHERTYPE_GEONETWORKING))
    sniffer.bind((interface, ETHERTYPE_GEONETWORKING))
    log.info("Lese GeoNetworking-Rahmen von %s", interface)
    while True:
        frame = sniffer.recv(4096)
        try:
            esp.receive(ethernet_to_dot11(frame, with_fcs=True), True)
        except FrameError:
            continue


def read_mqtt(esp: SimulatedEsp, arguments):
    import paho.mqtt.client as mqtt

    broker = urlparse(arguments.broker)
    if broker.scheme not in ("mqtt", "mqtts") or not broker.hostname:
        raise SystemExit("--broker muss mqtt://host[:port] oder mqtts://host[:port] sein")
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
    if arguments.username:
        password = Path(arguments.password_file).read_text().strip() if arguments.password_file else None
        client.username_pw_set(arguments.username, password)
    if broker.scheme == "mqtts":
        client.tls_set(ca_certs=arguments.ca_file)
    client.on_connect = lambda client, userdata, flags, reason, properties: client.subscribe(arguments.topic, qos=0)
    # Die Node-Firmware schickt die Frames je nach Stand mit oder ohne FCS
    client.on_message = lambda client, userdata, message: esp.receive(message.payload, has_valid_fcs(message.payload))
    client.reconnect_delay_set(min_delay=1, max_delay=30)
    client.connect_async(broker.hostname, broker.port or (8883 if broker.scheme == "mqtts" else 1883), keepalive=30)
    client.loop_start()
    log.info("Lese 802.11-Frames von %s unter %s", broker.hostname, arguments.topic)


def parse_arguments(argv):
    environment = os.environ
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    output = parser.add_mutually_exclusive_group(required=True)
    output.add_argument("--output", type=Path, help="FIFO, aus der its-rx liest (wird angelegt)")
    output.add_argument("--capture", type=Path, help="statt dessen einen Mitschnitt für die App schreiben, - = stdout")
    parser.add_argument("--duration", type=float, default=60.0, help="Länge des Mitschnitts [s]")
    ego = parser.add_mutually_exclusive_group()
    ego.add_argument("--position", help="feste eigene Position für den Mitschnitt: BREITE,LÄNGE[,KURS]")
    ego.add_argument("--scenario", type=Path,
                     help="eigene Fahrt aus derselben Zeitleiste, die its-sim mit --play abspielt")
    parser.add_argument("--interface", help="Interface, auf dem its-sim sendet (sonst MQTT)")
    # Wie die MQTT-Brücke, auch über dieselben Umgebungsvariablen
    parser.add_argument("--broker", default=environment.get("ITS_MQTT_BROKER"), help="mqtt://host[:port] oder mqtts://host[:port]")
    parser.add_argument("--topic", default=environment.get("ITS_MQTT_TOPIC", "its/sim-node/packet"))
    parser.add_argument("--username", default=environment.get("ITS_MQTT_USERNAME") or None)
    parser.add_argument("--password-file", default=environment.get("ITS_MQTT_PASSWORD_FILE") or None)
    parser.add_argument("--ca-file", help="CA-Bundle für mqtts (Default: System-CAs)")
    arguments = parser.parse_args(argv)
    if not arguments.interface and not arguments.broker:
        parser.error("--interface oder --broker angeben")
    # its-rx nimmt den Typ 0x11 nur bei der Wiedergabe an; im Betrieb zählt er ihn als positionsIgnored
    if (arguments.position or arguments.scenario) and not arguments.capture:
        parser.error("--position und --scenario gelten nur für --capture")
    return arguments


def build_ego_track(arguments) -> EgoTrack:
    """@return Positionsquelle für den Mitschnitt, oder None, wenn keine gewünscht ist"""
    if arguments.scenario:
        try:
            timeline = json.loads(arguments.scenario.read_text())
        except (OSError, ValueError) as error:
            raise SystemExit(f"Zeitleiste nicht lesbar: {error}") from error
        track = EgoTrack(timeline=timeline)
        log.info("Eigene Fahrt aus %s: %d Stützstellen, erste CAM bei %.1f s",
                 arguments.scenario.name, len(track.samples), track.first_send)
        return track
    if arguments.position:
        parts = arguments.position.split(",")
        if len(parts) not in (2, 3):
            raise SystemExit("--position braucht BREITE,LÄNGE[,KURS]")
        try:
            latitude, longitude = float(parts[0]), float(parts[1])
            heading = float(parts[2]) if len(parts) == 3 else None
        except ValueError as error:
            raise SystemExit(f"--position nicht lesbar: {error}") from error
        log.info("Feste eigene Position %.6f, %.6f%s", latitude, longitude,
                 "" if heading is None else f", Kurs {heading:.0f}°")
        return EgoTrack(fixed=(latitude, longitude, 0.0, heading, 0.0))
    return None


def main(argv=None):
    arguments = parse_arguments(argv)
    # Geht der Mitschnitt nach stdout, muss das Log daneben
    log_stream = sys.stderr if arguments.capture and str(arguments.capture) == "-" else sys.stdout
    logging.basicConfig(level=logging.INFO, format="%(message)s", stream=log_stream)
    esp = SimulatedEsp(arguments.output, build_ego_track(arguments))
    if arguments.interface:
        threading.Thread(target=read_interface, args=(esp, arguments.interface), daemon=True).start()
    else:
        read_mqtt(esp, arguments)
    if arguments.capture:
        esp.capture(arguments.capture, arguments.duration)
    else:
        esp.run()


if __name__ == "__main__":
    main()
