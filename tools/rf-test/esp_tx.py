#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Bringt den ESP32 vom Rechner aus zum Senden – die Rolle, die im Fahrbetrieb das Smartphone hat
(docs/senden.md). Nur mit einer Sendefirmware; eine Betriebsfirmware liest nichts vom USB.

Schickt die Sendeerlaubnis (Datensatz 0x82), danach Rahmen aus einem pcap (0x81) in der
angegebenen Rate, liest parallel den Status mit und **nimmt die Erlaubnis am Ende zurück** – auch
bei Abbruch oder Fehler.

Die Rahmen kommen von `its-cam-pcap`, sind also echte eigene CAMs. Was davon über die Luft geht,
entscheidet danach die Grenzprüfung in der Firmware; ihre Ablehnungszähler stehen im Status.

    esp_tx.py send <pcap> --seconds 10 [--rate 10] [--device /dev/ttyACM0]
    esp_tx.py status                    nur den Sendeteil des Status zeigen
    esp_tx.py disable                   Erlaubnis zurücknehmen (nach einem Abbruch)
"""
import argparse
import json
import os
import select
import struct
import sys
import time
import tty
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "esp-sim"))
from usb_stream import (  # noqa: E402
    COMPATIBILITY_FORMAT, DIAGNOSTICS_FORMAT, STATUS_FORMAT, TRANSMIT_BAND_FIELDS, TRANSMIT_FIELDS,
    TRANSMIT_FORMAT, MODE_FLAG_CAN_TRANSMIT, MODE_FLAG_SWITCHABLE, MODE_FORMAT, SEND_ERROR_FORMAT, TX_DONE_FORMAT,
    cobs_decode, encode_mode, encode_tx_control, encode_tx_frame,
)
sys.path.insert(0, str(Path(__file__).resolve().parent))
from dot11p_gen import read_pcap_frames  # noqa: E402

STATUS_SIZE = struct.calcsize(STATUS_FORMAT)
DIAGNOSTICS_SIZE = struct.calcsize(DIAGNOSTICS_FORMAT)
COMPATIBILITY_SIZE = struct.calcsize(COMPATIBILITY_FORMAT)
TRANSMIT_OFFSET = STATUS_SIZE + DIAGNOSTICS_SIZE + COMPATIBILITY_SIZE
MODE_OFFSET = TRANSMIT_OFFSET + struct.calcsize(TRANSMIT_FORMAT)
SEND_ERROR_OFFSET = MODE_OFFSET + struct.calcsize(MODE_FORMAT)
TX_DONE_OFFSET = SEND_ERROR_OFFSET + struct.calcsize(SEND_ERROR_FORMAT)
# So lange darf der ESP für einen Wechsel der Betriebsart brauchen; gemessen sind rund 2 s,
# weil der Status nur jede Sekunde rausgeht
MODE_TIMEOUT_S = 6.0


def parse_mode(payload: bytes):
    """
    Betriebsart des Status (docs/senden.md).

    :return: None bei einer Firmware vor 0.6 – die läuft fest auf der gebauten Frequenz
    """
    if len(payload) < MODE_OFFSET + struct.calcsize(MODE_FORMAT):
        return None
    mode, flags, normal_mhz, test_mhz = struct.unpack_from(MODE_FORMAT, payload, MODE_OFFSET)
    return {
        "mode": "TX-Test" if mode else "normal",
        "switchable": bool(flags & MODE_FLAG_SWITCHABLE),
        "canTransmit": bool(flags & MODE_FLAG_CAN_TRANSMIT),
        "normalMhz": normal_mhz,
        "testMhz": test_mhz,
        "currentMhz": test_mhz if mode else normal_mhz,
    }


# esp_err.h und esp_wifi.h (ESP-IDF v6.1); die WLAN-Fehler liegen ab ESP_ERR_WIFI_BASE 0x3000
SEND_ERROR_NAMES = {
    0x0000: "keiner", 0x0101: "ESP_ERR_NO_MEM", 0x0102: "ESP_ERR_INVALID_ARG",
    0x0103: "ESP_ERR_INVALID_STATE", 0x0104: "ESP_ERR_INVALID_SIZE", 0x0105: "ESP_ERR_NOT_FOUND",
    0x0106: "ESP_ERR_NOT_SUPPORTED", 0x0107: "ESP_ERR_TIMEOUT", 0xFFFF: "ESP_FAIL",
    0x3001: "ESP_ERR_WIFI_NOT_INIT", 0x3002: "ESP_ERR_WIFI_NOT_STARTED",
    0x3003: "ESP_ERR_WIFI_NOT_STOPPED", 0x3004: "ESP_ERR_WIFI_IF", 0x3005: "ESP_ERR_WIFI_MODE",
    0x3006: "ESP_ERR_WIFI_STATE", 0x3007: "ESP_ERR_WIFI_CONN", 0x300C: "ESP_ERR_WIFI_TIMEOUT",
    0x300D: "ESP_ERR_WIFI_WAKE_FAIL", 0x300E: "ESP_ERR_WIFI_WOULD_BLOCK",
    0x3014: "ESP_ERR_WIFI_STOP_STATE", 0x3016: "ESP_ERR_WIFI_TX_DISALLOW",
    0x301B: "ESP_ERR_WIFI_DISCARD", 0x301C: "ESP_ERR_WIFI_ROC_IN_PROGRESS",
}


def describe_send_error(code: int) -> str:
    return f"0x{code:04X} {SEND_ERROR_NAMES.get(code, 'unbekannt')}"


def parse_send_error(payload: bytes):
    """
    Erster und letzter Fehler von esp_wifi_80211_tx() (docs/senden.md).

    :return: None bei einer Firmware vor 0.6.1
    """
    if len(payload) < SEND_ERROR_OFFSET + struct.calcsize(SEND_ERROR_FORMAT):
        return None
    first, last = struct.unpack_from(SEND_ERROR_FORMAT, payload, SEND_ERROR_OFFSET)
    return {"first": describe_send_error(first), "last": describe_send_error(last)}


def parse_tx_done(payload: bytes):
    """
    Was der Treiber nach dem Sendeversuch zurückmeldet (docs/senden.md).

    :return: None bei einer Firmware vor 0.6.2
    """
    if len(payload) < TX_DONE_OFFSET + struct.calcsize(TX_DONE_FORMAT):
        return None
    success, failed = struct.unpack_from(TX_DONE_FORMAT, payload, TX_DONE_OFFSET)
    return {"success": success, "failed": failed}


def parse_transmit(payload: bytes):
    """
    Sendeteil des Status (docs/esp32.md, Typ 0x02).

    :return: None, wenn die Firmware keinen hat – dann ist sie eine reine Empfangsfirmware
    """
    if len(payload) < TRANSMIT_OFFSET + struct.calcsize(TRANSMIT_FORMAT):
        return None
    values = struct.unpack_from(TRANSMIT_FORMAT, payload, TRANSMIT_OFFSET)
    transmit = {"capable": bool(values[0]), "enabled": bool(values[1]), "channelBusyPermille": values[2]}
    zaehler = len(TRANSMIT_FIELDS)
    transmit.update(dict(zip(TRANSMIT_FIELDS, values[3:3 + zaehler])))
    # Die Banddiagnose am Ende; das letzte Byte ist frei und wird nicht gemeldet
    band = dict(zip(TRANSMIT_BAND_FIELDS, values[3 + zaehler:3 + zaehler + len(TRANSMIT_BAND_FIELDS)]))
    transmit.update(band)
    transmit["band"] = describe_band(band)
    send_error = parse_send_error(payload)
    if send_error is not None:
        transmit["sendError"] = send_error
    tx_done = parse_tx_done(payload)
    if tx_done is not None:
        transmit["txDone"] = tx_done
    return transmit


# Fehlerbits aus usb_record.h; sie sagen, welcher Aufruf der Bandumstellung abgelehnt wurde
BAND_ERROR_NAMES = ((0x01, "Bandmodus"), (0x02, "Protokoll"), (0x04, "Bandbreite"),
                    (0x08, "Abfrage Bandmodus"), (0x10, "Abfrage Protokoll"),
                    (0x20, "Empfang wiederherstellen"), (0x40, "Interface neu einstellen"),
                    (0x80, "Kanal nach Bandwechsel"))
BAND_MODE_NAMES = {0: "nicht abgefragt", 1: "nur 2,4 GHz", 2: "nur 5 GHz", 3: "gemischt"}
# Untere acht Bit der ESP_ERR-Werte aus esp_err.h
BAND_ERROR_CODES = {0x01: "ESP_FAIL", 0x02: "ESP_ERR_INVALID_ARG", 0x03: "ESP_ERR_INVALID_STATE",
                    0x04: "ESP_ERR_INVALID_SIZE", 0x05: "ESP_ERR_NOT_FOUND",
                    0x06: "ESP_ERR_NOT_SUPPORTED", 0x07: "ESP_ERR_TIMEOUT"}
# Protokollbits aus esp_wifi_types_generic.h
BAND_PROTOCOL_NAMES = ((0x01, "11b"), (0x02, "11g"), (0x04, "11n"), (0x10, "11a"), (0x20, "11ac"),
                       (0x40, "11ax"))


def describe_band(band):
    """
    Macht die Banddiagnose lesbar (docs/senden.md).

    Ohne sie war nicht zu unterscheiden, ob der Treiber die Umstellung ablehnt oder annimmt und der
    Sender aus einem anderen Grund schweigt - die Konsole des ESP ist am Board nicht herausgefuehrt.
    """
    modus = BAND_MODE_NAMES.get(band.get("bandMode", 0), f"unbekannt ({band.get('bandMode')})")
    maske = band.get("bandProtocol", 0)
    standards = [name for bit, name in BAND_PROTOCOL_NAMES if maske & bit] or ["keine"]
    fehler = [name for bit, name in BAND_ERROR_NAMES if band.get("bandErrors", 0) & bit]
    code = band.get("bandErrorCode", 0)
    return {
        "mode": modus,
        "protocols": standards,
        "rejected": fehler or None,
        "reason": BAND_ERROR_CODES.get(code, f"0x{code:02x}") if code else None,
    }


def parse_firmware(payload: bytes):
    version, major, minor, patch, channel = struct.unpack_from("<BBBBH", payload)
    return {"protocolVersion": version, "firmware": f"{major}.{minor}.{patch}", "channelMhz": channel}


class Link:
    """Offene Verbindung zum ESP: lesen und schreiben auf demselben Gerät"""

    def __init__(self, device):
        # Lesen und Schreiben; DTR und RTS bleiben, wie der Kernel sie setzt (kein Reset)
        self.fd = os.open(device, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        tty.setraw(self.fd)
        self.buffer = b""

    def close(self):
        os.close(self.fd)

    def write(self, data: bytes):
        os.write(self.fd, data)

    def records(self, timeout_s):
        """Liest, was bis zum Ablauf kommt, und liefert die vollständigen Datensätze"""
        end = time.monotonic() + timeout_s
        found = []
        while time.monotonic() < end:
            ready, _, _ = select.select([self.fd], [], [], max(0.0, end - time.monotonic()))
            if not ready:
                break
            self.buffer += os.read(self.fd, 65536)
            *complete, self.buffer = self.buffer.split(b"\x00")
            for record in filter(None, complete):
                try:
                    found.append(cobs_decode(record))
                except ValueError:
                    continue
        return found

    def latest_status(self, timeout_s=2.0):
        """
        Wartet auf den nächsten Status des ESP.

        :return: (Firmware-Angaben, Sendeteil, Betriebsart) – fehlende Teile als None,
            alles None bei Zeitablauf
        """
        end = time.monotonic() + timeout_s
        while time.monotonic() < end:
            for data in self.records(min(1.5, max(0.1, end - time.monotonic()))):
                if data[0] == 0x02 and len(data) >= STATUS_SIZE + 4:
                    payload = data[1:-4]
                    return parse_firmware(payload), parse_transmit(payload), parse_mode(payload)
        return None, None, None


def require_sending_firmware(link):
    """
    Bricht ab, wenn die Firmware nicht senden kann oder nicht im TX-Testmodus steht – sonst liefe
    alles ins Leere. Im Normalbetrieb liegt der Funk auf dem ITS-Kanal und die Firmware lehnt dort
    jeden Rahmen ab (docs/senden.md).
    """
    firmware, transmit, mode = link.latest_status(3.0)
    if firmware is None:
        raise SystemExit("Kein Status vom ESP. Hängt er am USB und läuft die Firmware?")
    print(f"ESP: Firmware {firmware['firmware']}, {firmware['channelMhz']} MHz", file=sys.stderr)
    if mode is not None and mode["mode"] != "TX-Test":
        raise SystemExit(
            f"Der ESP steht im Normalbetrieb auf {mode['normalMhz']} MHz und sendet dort nicht.\n"
            f"  python3 tools/rf-test/esp_tx.py mode txtest\n"
            f"schaltet ihn auf {mode['testMhz']} MHz."
        )
    if transmit is None or not transmit["capable"]:
        raise SystemExit(
            f"Diese Firmware ({firmware['firmware']}) kann nicht senden. Eine Sendefirmware bauen und flashen:\n"
            "  FIRMWARE_TX=1 docker compose run --rm build-firmware\n"
            "  FIRMWARE_DIST=pedalfunk-esp32c5-tx-5825 docker compose run --rm flash-firmware")
    return firmware, transmit


def send(arguments):
    frames = read_pcap_frames(arguments.pcap)
    if not frames:
        raise SystemExit(f"Keine Rahmen in {arguments.pcap}")
    print(f"{len(frames)} Rahmen aus {arguments.pcap}, "
          f"{min(len(f) for f in frames)} bis {max(len(f) for f in frames)} Byte", file=sys.stderr)

    link = Link(arguments.device)
    try:
        require_sending_firmware(link)

        print(f"Senden freigeben, dann {arguments.rate} Rahmen/s für {arguments.seconds} s", file=sys.stderr)
        link.write(encode_tx_control(True))

        interval = 1.0 / arguments.rate
        end = time.monotonic() + arguments.seconds
        sent = 0
        index = 0
        next_frame = time.monotonic()
        while time.monotonic() < end:
            now = time.monotonic()
            if now >= next_frame:
                link.write(encode_tx_frame(frames[index % len(frames)]))
                index += 1
                sent += 1
                next_frame += interval
                # Nach einer Verzögerung nicht nachfeuern: Die Rate soll gleichmäßig bleiben
                next_frame = max(next_frame, now)
            # Status mitlesen, damit der Strom nicht volläuft
            link.records(min(0.05, max(0.0, next_frame - time.monotonic())))

        print(f"{sent} Rahmen geschickt, Erlaubnis zurücknehmen", file=sys.stderr)
    finally:
        # Auch bei Abbruch: Der ESP darf nicht freigegeben zurückbleiben
        try:
            link.write(encode_tx_control(False))
            firmware, transmit, mode = link.latest_status(2.0)
            if transmit is not None:
                print(json.dumps({"firmware": firmware, "mode": mode, "transmit": transmit}, indent=2))
        finally:
            link.close()


def status(arguments):
    link = Link(arguments.device)
    try:
        firmware, transmit, mode = link.latest_status(3.0)
        if firmware is None:
            raise SystemExit("Kein Status vom ESP")
        print(json.dumps({"firmware": firmware, "mode": mode, "transmit": transmit}, indent=2))
    finally:
        link.close()


def switch_mode(arguments):
    """
    Betriebsart umschalten und das Ergebnis zeigen – gemeldet wird, was der ESP wirklich tut.

    Die Reihenfolge spiegelt die der Firmware: beim Weg in den Normalbetrieb erst die
    Sendeerlaubnis zurücknehmen, dann umschalten. Sonst läge der Funk kurz mit offener Erlaubnis
    auf dem ITS-Kanal.
    """
    tx_test = arguments.wanted == "txtest"
    link = Link(arguments.device)
    try:
        if not tx_test:
            link.write(encode_tx_control(False))
        link.write(encode_mode(tx_test))
        print(f"Betriebsart {'TX-Test' if tx_test else 'normal'} angefordert", file=sys.stderr)
        """
        Auf den Status warten, der den Wechsel zeigt – nicht auf den ersten, der kommt: Der Status
        geht jede Sekunde raus und kann schon vor dem Befehl entstanden sein.
        """
        firmware = transmit = mode = None
        deadline = time.monotonic() + MODE_TIMEOUT_S
        while time.monotonic() < deadline:
            firmware, transmit, mode = link.latest_status(min(2.0, deadline - time.monotonic()))
            if mode is not None and (mode["mode"] == "TX-Test") == tx_test:
                break
        if firmware is None:
            raise SystemExit("Kein Status vom ESP")
        if mode is None:
            raise SystemExit("Diese Firmware kennt keine Betriebsarten (vor 0.6)")
        print(json.dumps({"firmware": firmware, "mode": mode, "transmit": transmit}, indent=2))
        if (mode["mode"] == "TX-Test") != tx_test:
            raise SystemExit(f"Der ESP hat die Betriebsart in {MODE_TIMEOUT_S:.0f} s nicht gewechselt")
    finally:
        link.close()


def disable(arguments):
    link = Link(arguments.device)
    try:
        link.write(encode_tx_control(False))
        print("Sendeerlaubnis zurückgenommen", file=sys.stderr)
        firmware, transmit, mode = link.latest_status(2.0)
        if transmit is not None:
            print(json.dumps({"firmware": firmware, "mode": mode, "transmit": transmit}, indent=2))
    finally:
        link.close()


def main():
    parser = argparse.ArgumentParser(description="Den ESP32 vom Rechner aus senden lassen")
    parser.add_argument("--device", default="/dev/ttyACM0")
    sub = parser.add_subparsers(dest="mode", required=True)

    run = sub.add_parser("send", help="Rahmen aus einem pcap schicken")
    run.add_argument("pcap", help="pcap mit 802.11-Rahmen, z.B. von its-cam-pcap")
    run.add_argument("--seconds", type=float, default=10.0)
    run.add_argument("--rate", type=float, default=10.0,
                     help="Rahmen je Sekunde; die Firmware erlaubt höchstens 10 (Toff 100 ms)")

    sub.add_parser("status", help="Sendeteil und Betriebsart des Status zeigen")
    switch = sub.add_parser("mode", help="Betriebsart umschalten (docs/senden.md)")
    switch.add_argument("wanted", choices=("normal", "txtest"),
                        help="normal: ITS-Kanal, nur Empfang; txtest: SRD-Band, Senden frei")
    sub.add_parser("disable", help="Sendeerlaubnis zurücknehmen")

    arguments = parser.parse_args()
    if arguments.mode == "send":
        if not 0.1 <= arguments.rate <= 100.0:
            raise SystemExit("--rate muss zwischen 0,1 und 100 liegen")
        send(arguments)
    elif arguments.mode == "status":
        status(arguments)
    elif arguments.mode == "mode":
        switch_mode(arguments)
    else:
        disable(arguments)


if __name__ == "__main__":
    main()
