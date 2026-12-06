#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
USB-Protokoll des ESP32-Empfängers (Version 1, docs/esp32.md), Gegenstück zu src/core/usb_stream.

Datensätze aus Typ (1 Byte), Nutzlast und CRC-32 (LE), einzeln COBS-kodiert und mit 0x00
abgeschlossen. Zahlen in der Nutzlast sind little-endian.

Aufgerufen mit --write-vectors schreibt das Modul die Testvektoren, gegen die C++ und Python prüfen.
"""
import argparse
import json
import struct
import sys
import time
import zlib
from pathlib import Path

PROTOCOL_VERSION = 1
TYPE_FRAME = 0x01
TYPE_STATUS = 0x02
# 0x10 bleibt für ein GNSS am ESP reserviert; 0x11 streut der Mitschnitt-Schreiber selbst ein
TYPE_POSITION = 0x11
# Ab 0x80 geht es von der App zum ESP: ein roher 802.11-Rahmen zum Senden
TYPE_TX_FRAME = 0x81
# Ein Byte: 1 gibt das Senden frei, 0 sperrt es
TYPE_TX_CONTROL = 0x82
TYPE_MODE = 0x83
FLAG_FCS = 0x01
FLAG_RADIO_READY = 0x01

# Fassung 2: Drehrate (i16, 0,01 Grad/s) und Flags (u8) hinten angehängt; Fassung 3: Längsbeschleunigung (i16, 0,01 m/s²)
POSITION_FORMAT = "<QiiiHHHQhBh"
POSITION_FORMAT_V2 = "<QiiiHHHQhB"
POSITION_FORMAT_V1 = "<QiiiHHHQ"
ALTITUDE_UNKNOWN = -2 ** 31
UINT16_UNKNOWN = 0xFFFF
HEADING_MAXIMUM = 35999
YAW_RATE_UNKNOWN = -2 ** 15
ACCELERATION_UNKNOWN = -2 ** 15
FLAG_HEADING_TRUSTED = 0x01

VECTORS_FILE = Path(__file__).resolve().parents[2] / "src/tests/fixtures/usb-stream-vectors.json"


def cobs_encode(data: bytes) -> bytes:
    """COBS ohne abschließendes 0x00. Endet die Eingabe mit einem vollen Block, folgt kein Codebyte."""
    encoded = bytearray([0])
    code_index = 0
    code = 1
    for index, byte in enumerate(data):
        if byte:
            encoded.append(byte)
            code += 1
        if not byte or code == 0xFF:
            encoded[code_index] = code
            code = 1
            if not byte or index + 1 < len(data):
                code_index = len(encoded)
                encoded.append(0)
            else:
                return bytes(encoded)
    encoded[code_index] = code
    return bytes(encoded)


def cobs_decode(encoded: bytes) -> bytes:
    """:raises ValueError: bei ungültiger Kodierung"""
    decoded = bytearray()
    index = 0
    while index < len(encoded):
        code = encoded[index]
        index += 1
        if code == 0 or index + code - 1 > len(encoded):
            raise ValueError("cobs")
        block = encoded[index:index + code - 1]
        if 0 in block:
            raise ValueError("cobs")
        decoded += block
        index += code - 1
        if code != 0xFF and index < len(encoded):
            decoded.append(0)
    return bytes(decoded)


def encode_record(record_type: int, payload: bytes) -> bytes:
    content = bytes([record_type]) + payload
    return cobs_encode(content + struct.pack("<I", zlib.crc32(content))) + b"\x00"


def encode_frame(frame: bytes, esp_time_micros: int, rssi_dbm: int, has_fcs: bool) -> bytes:
    header = struct.pack("<QbB", esp_time_micros, rssi_dbm, FLAG_FCS if has_fcs else 0)
    return encode_record(TYPE_FRAME, header + frame)


STATUS_FORMAT = "<BBBBHBIIIQ"
# Angehängt (Firmware ab 0.2): gesehen, gestört, nicht Broadcast, falsche Länge, PHY neu gesetzt
DIAGNOSTICS_FORMAT = "<IIIII"
DIAGNOSTICS_FIELDS = ("framesSeen", "rxErrors", "notBroadcast", "badLength", "phyReapplied")
# Angehängt (Firmware ab 0.3): kleinster versionCode der App, der zu dieser Firmware passt
COMPATIBILITY_FORMAT = "<I"
# Sendeteil (ab Firmware 0.5): kann senden, sendet gerade, Kanalauslastung in Promille, dann Zähler
# Am Ende die Banddiagnose: angenommener Bandmodus, Protokollmaske, Fehlerbits, ein freies Byte
TRANSMIT_FORMAT = "<BBHIIIIIIBBBB"
TRANSMIT_FIELDS = ("framesSent", "sendErrors", "rejectedDisabled", "rejectedTooSoon",
                   "rejectedDutyCycle", "rejectedLength")
# Nicht in jedem Datensatz gesetzt; 0 heißt „nicht abgefragt" (docs/senden.md)
# bandErrorCode sind die unteren acht Bit von esp_err_t des abgelehnten Aufrufs
TRANSMIT_BAND_FIELDS = ("bandMode", "bandProtocol", "bandErrors", "bandErrorCode")
# Betriebsart (ab Firmware 0.6): Modus, Flags, Frequenz des Normalbetriebs, Frequenz des Testmodus
MODE_FORMAT = "<BBHH"
MODE_FLAG_SWITCHABLE = 0x01
MODE_FLAG_CAN_TRANSMIT = 0x02
# Sendefehler (ab Firmware 0.6.1): esp_err_t des ersten und letzten abgelehnten Rahmens, 0 = keiner
SEND_ERROR_FORMAT = "<HH"
# Sendebestätigungen (ab Firmware 0.6.2): vom Treiber als gesendet und als gescheitert gemeldet
TX_DONE_FORMAT = "<II"


def encode_status(firmware=(0, 0, 0), channel_mhz=5900, radio_ready=True, received_frames=0,
                  queue_full=0, usb_full=0, esp_time_micros=0, protocol_version=PROTOCOL_VERSION,
                  diagnostics=None, min_app_version_code=None, transmit=None, mode=None, send_error=None,
                  tx_done=None) -> bytes:
    """
    :param diagnostics: Zähler wie DIAGNOSTICS_FIELDS, None = ohne (Firmware 0.1)
    :param min_app_version_code: None = ohne (Firmware vor 0.3); nur mit diagnostics zulässig,
        weil die Blöcke in fester Reihenfolge hinter der Nutzlast stehen
    :param transmit: Sendeteil mit capable, enabled, channelBusyPermille und TRANSMIT_FIELDS,
        None = ohne (Firmware vor 0.5, also eine reine Empfangsfirmware); braucht
        min_app_version_code, weil die Blöcke in fester Reihenfolge stehen
    :param mode: Betriebsart mit mode, switchable, canTransmit, normalMhz, testMhz,
        None = ohne (Firmware vor 0.6, die nur auf der gebauten Frequenz läuft); braucht transmit,
        weil die Blöcke in fester Reihenfolge stehen
    :param send_error: erster und letzter Sendefehler als first, last; None = ohne (Firmware vor
        0.6.1); braucht mode
    :param tx_done: Sendebestätigungen als success, failed; None = ohne (Firmware vor 0.6.2);
        braucht send_error
    """
    if tx_done is not None and send_error is None:
        raise ValueError("die Sendebestätigungen stehen hinter den Sendefehlern und brauchen sie")
    if send_error is not None and mode is None:
        raise ValueError("die Sendefehler stehen hinter der Betriebsart und brauchen sie")
    if mode is not None and transmit is None:
        raise ValueError("die Betriebsart steht hinter dem Sendeteil und braucht ihn")
    if min_app_version_code is not None and diagnostics is None:
        raise ValueError("min_app_version_code steht hinter den Diagnosezählern und braucht sie")
    if transmit is not None and min_app_version_code is None:
        raise ValueError("der Sendeteil steht hinter der Verträglichkeitsangabe und braucht sie")
    payload = struct.pack(STATUS_FORMAT, protocol_version, *firmware, channel_mhz,
                          FLAG_RADIO_READY if radio_ready else 0, received_frames, queue_full, usb_full,
                          esp_time_micros)
    if diagnostics is not None:
        payload += struct.pack(DIAGNOSTICS_FORMAT, *(diagnostics[name] for name in DIAGNOSTICS_FIELDS))
    if min_app_version_code is not None:
        payload += struct.pack(COMPATIBILITY_FORMAT, min_app_version_code)
    if transmit is not None:
        payload += struct.pack(TRANSMIT_FORMAT, 1 if transmit["capable"] else 0,
                               1 if transmit["enabled"] else 0, transmit["channelBusyPermille"],
                               *(transmit[name] for name in TRANSMIT_FIELDS),
                               *(transmit.get(name, 0) for name in TRANSMIT_BAND_FIELDS))
    if mode is not None:
        flags = (MODE_FLAG_SWITCHABLE if mode.get("switchable") else 0) \
            | (MODE_FLAG_CAN_TRANSMIT if mode.get("canTransmit") else 0)
        payload += struct.pack(MODE_FORMAT, mode["mode"], flags, mode["normalMhz"], mode["testMhz"])
    if send_error is not None:
        payload += struct.pack(SEND_ERROR_FORMAT, send_error["first"], send_error["last"])
    if tx_done is not None:
        payload += struct.pack(TX_DONE_FORMAT, tx_done["success"], tx_done["failed"])
    return encode_record(TYPE_STATUS, payload)


def encode_tx_frame(frame: bytes) -> bytes:
    """Rahmen, den die App zum Senden an den ESP gibt – ohne Kopf, die FCS ergänzt der Funk"""
    return encode_record(TYPE_TX_FRAME, frame)


def encode_mode(tx_test: bool) -> bytes:
    """Betriebsart von der App zum ESP: 0 Normalbetrieb auf dem ITS-Kanal, 1 TX-Testmodus"""
    return encode_record(TYPE_MODE, bytes([1 if tx_test else 0]))


def encode_tx_control(enabled: bool) -> bytes:
    """Sendeerlaubnis; ohne sie sendet der ESP nichts, auch wenn er es könnte"""
    return encode_record(TYPE_TX_CONTROL, bytes([1 if enabled else 0]))


def _scaled_uint16(value, scale):
    """None und negative Werte werden zur "unbekannt"-Marke, zu große begrenzt"""
    if value is None or value < 0:
        return UINT16_UNKNOWN
    scaled = round(value * scale)
    return UINT16_UNKNOWN - 1 if scaled >= UINT16_UNKNOWN else scaled


def encode_position(writer_time_micros, latitude_deg, longitude_deg, altitude_m=None, speed_mps=None,
                    heading_deg=None, accuracy_m=None, clock_time_ms=None, yaw_rate_deg_per_sec=None,
                    heading_trusted=False, acceleration_mps2=None) -> bytes:
    """Position des Mitschnitt-Schreibers (Typ 0x11, docs/esp32.md)"""
    altitude = ALTITUDE_UNKNOWN if altitude_m is None else round(altitude_m * 100)
    if heading_deg is None:
        heading = UINT16_UNKNOWN
    else:
        # Kurs im Kreis halten, damit 359,999 Grad nicht auf die "unbekannt"-Marke läuft
        heading = round(heading_deg % 360.0 * 100) % (HEADING_MAXIMUM + 1)
    if yaw_rate_deg_per_sec is None:
        yaw_rate = YAW_RATE_UNKNOWN
    else:
        yaw_rate = max(YAW_RATE_UNKNOWN + 1, min(2 ** 15 - 1, round(yaw_rate_deg_per_sec * 100)))
    if acceleration_mps2 is None:
        acceleration = ACCELERATION_UNKNOWN
    else:
        acceleration = max(ACCELERATION_UNKNOWN + 1, min(2 ** 15 - 1, round(acceleration_mps2 * 100)))
    payload = struct.pack(POSITION_FORMAT, writer_time_micros, round(latitude_deg * 1e7), round(longitude_deg * 1e7),
                          altitude, _scaled_uint16(speed_mps, 100), heading, _scaled_uint16(accuracy_m, 100),
                          clock_time_ms or 0, yaw_rate, FLAG_HEADING_TRUSTED if heading_trusted else 0, acceleration)
    return encode_record(TYPE_POSITION, payload)


CAPTURE_MAGIC = b"PFUSB001"


class CaptureWriter:
    """
    Mitschnitt des USB-Stroms wie in der App (docs/esp32.md): Kennung, dann Blöcke aus Zeit
    (u64 LE, µs seit Beginn), Länge (u32 LE) und den Bytes
    """

    def __init__(self, stream, clock=time.monotonic):
        self.stream = stream
        self.clock = clock
        self.start = self.clock()
        stream.write(CAPTURE_MAGIC)

    def write(self, data: bytes):
        elapsed_micros = int((self.clock() - self.start) * 1_000_000)
        self.stream.write(struct.pack("<QI", elapsed_micros, len(data)) + data)


def read_capture(data: bytes):
    """Blöcke eines Mitschnitts als (µs, Bytes); :raises ValueError: bei fremder oder kaputter Datei"""
    if not data.startswith(CAPTURE_MAGIC):
        raise ValueError("kein USB-Mitschnitt")
    chunks, offset = [], len(CAPTURE_MAGIC)
    while offset < len(data):
        if offset + 12 > len(data):
            raise ValueError("abgeschnitten")
        micros, length = struct.unpack_from("<QI", data, offset)
        offset += 12
        if offset + length > len(data):
            raise ValueError("abgeschnitten")
        chunks.append((micros, data[offset:offset + length]))
        offset += length
    return chunks


def has_valid_fcs(frame: bytes) -> bool:
    """Ob der Frame mit einer gültigen FCS endet (OTM-Feed: je nach Node mit oder ohne)"""
    return len(frame) > 28 and zlib.crc32(frame[:-4]) == struct.unpack("<I", frame[-4:])[0]


def _cobs_examples():
    """Die üblichen Beispiele aus der Literatur (Wikipedia „Consistent Overhead Byte Stuffing“)"""
    run = bytes(range(1, 255))
    return [
        (b"\x00", b"\x01\x01"),
        (b"\x00\x00", b"\x01\x01\x01"),
        (b"\x00\x11\x00", b"\x01\x02\x11\x01"),
        (b"\x11\x22\x00\x33", b"\x03\x11\x22\x02\x33"),
        (b"\x11\x22\x33\x44", b"\x05\x11\x22\x33\x44"),
        (b"\x11\x00\x00\x00", b"\x02\x11\x01\x01\x01"),
        (run, b"\xFF" + run),
        (b"\x00" + run, b"\x01\xFF" + run),
        (run + b"\xFF", b"\xFF" + run + b"\x02\xFF"),
        (bytes(range(2, 256)) + b"\x00", b"\xFF" + bytes(range(2, 256)) + b"\x01\x01"),
        (bytes(range(3, 256)) + b"\x00\x01", b"\xFE" + bytes(range(3, 256)) + b"\x02\x01"),
    ]


def build_vectors() -> dict:
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "mqtt-bridge"))
    from its_mqtt_bridge import ethernet_to_dot11

    # GeoNetworking-Rahmen mit Nullbytes und über einen COBS-Block (254 Byte) hinaus
    ethernet = bytes([0xFF] * 6) + bytes.fromhex("02a1b2c3d4e5") + bytes.fromhex("8947") + bytes(i % 7 for i in range(300))
    frame_with_fcs = ethernet_to_dot11(ethernet, with_fcs=True)
    frame_without_fcs = ethernet_to_dot11(ethernet, with_fcs=False)
    status = dict(firmware=[1, 2, 3], channelMhz=5900, radioReady=True, receivedFrames=123456,
                  queueFull=7, usbFull=0, espTimeMicros=3_600_000_123)
    status_idle = dict(firmware=[0, 0, 0], channelMhz=5900, radioReady=False, receivedFrames=0,
                       queueFull=0, usbFull=0, espTimeMicros=0)
    status_diagnostics = dict(status, firmware=[0, 2, 0], diagnostics=dict(
        framesSeen=987654, rxErrors=12345, notBroadcast=678, badLength=9, phyReapplied=120))
    # Firmware ab 0.3: dahinter die Mindest-App-Version
    status_compatibility = dict(status_diagnostics, firmware=[0, 3, 0], minAppVersionCode=42)
    # Firmware ab 0.5: dahinter der Sendeteil. Einmal sendend, einmal eine Firmware, die es nicht kann.
    status_transmit = dict(status_compatibility, firmware=[0, 5, 0], transmit=dict(
        capable=True, enabled=True, channelBusyPermille=174, framesSent=4321, sendErrors=2,
        rejectedDisabled=7, rejectedTooSoon=19, rejectedDutyCycle=3, rejectedLength=1,
        # Bandmodus 2 ist „nur 5 GHz", 0x10 ist 802.11a, Fehlerbit 4 die abgelehnte Bandbreite
        bandMode=2, bandProtocol=0x10, bandErrors=0x04, bandErrorCode=0x06))
    # Firmware ab 0.6: dahinter die Betriebsart. Hier im TX-Testmodus auf 5825 MHz.
    status_mode = dict(status_transmit, firmware=[0, 6, 0], channelMhz=5825, mode=dict(
        mode=1, switchable=True, canTransmit=True, normalMhz=5900, testMhz=5825))
    # Firmware ab 0.6.1: dahinter die Sendefehler. 0x3002 ist ESP_ERR_WIFI_NOT_STARTED, 0x101 ESP_ERR_NO_MEM
    status_send_error = dict(status_mode, firmware=[0, 6, 1], sendError=dict(first=0x3002, last=0x101))
    # Firmware ab 0.6.2: dahinter, was der Treiber nach dem Sendeversuch zurückmeldet
    status_tx_done = dict(status_send_error, firmware=[0, 6, 2], txDone=dict(success=235, failed=5))
    # Eine Empfangsfirmware, die umschalten aber nicht senden kann
    status_mode_receive_only = dict(status_compatibility, firmware=[0, 6, 0], transmit=dict(
        capable=False, enabled=False, channelBusyPermille=0, framesSent=0, sendErrors=0,
        rejectedDisabled=0, rejectedTooSoon=0, rejectedDutyCycle=0, rejectedLength=0), mode=dict(
        mode=0, switchable=True, canTransmit=False, normalMhz=5900, testMhz=5825))
    status_receive_only = dict(status_compatibility, firmware=[0, 5, 0], transmit=dict(
        capable=False, enabled=False, channelBusyPermille=0, framesSent=0, sendErrors=0,
        rejectedDisabled=0, rejectedTooSoon=0, rejectedDutyCycle=0, rejectedLength=0))

    def status_vector(fields):
        encoded = encode_status(tuple(fields["firmware"]), fields["channelMhz"], fields["radioReady"],
                                fields["receivedFrames"], fields["queueFull"], fields["usbFull"],
                                fields["espTimeMicros"], diagnostics=fields.get("diagnostics"),
                                min_app_version_code=fields.get("minAppVersionCode"),
                                transmit=fields.get("transmit"), mode=fields.get("mode"),
                                send_error=fields.get("sendError"), tx_done=fields.get("txDone"))
        return dict(fields, protocolVersion=PROTOCOL_VERSION, encoded=encoded.hex())

    # Positionen: alles belegt, alles unbekannt, Kurs knapp unter dem Vollkreis, Drehrate und Beschleunigung beidseitig
    positions = [
        dict(writerTimeMicros=1_234_567_890, latitudeDeg=51.2720970, longitudeDeg=7.1943830,
             altitudeMeters=207.6, speedMps=4.25, headingDeg=183.47, accuracyMeters=6.5,
             clockTimeMs=1792858266345, yawRateDegPerSec=-12.75, headingTrusted=True, accelerationMps2=-2.37),
        dict(writerTimeMicros=0, latitudeDeg=-33.8688197, longitudeDeg=151.2092955),
        dict(writerTimeMicros=987_654_321, latitudeDeg=51.0, longitudeDeg=7.0, speedMps=0.0,
             headingDeg=359.999, accuracyMeters=0.0, clockTimeMs=1, yawRateDegPerSec=38.4, accelerationMps2=0.85),
    ]

    def position_vector(fields):
        encoded = encode_position(fields["writerTimeMicros"], fields["latitudeDeg"], fields["longitudeDeg"],
                                  fields.get("altitudeMeters"), fields.get("speedMps"), fields.get("headingDeg"),
                                  fields.get("accuracyMeters"), fields.get("clockTimeMs"),
                                  fields.get("yawRateDegPerSec"), fields.get("headingTrusted", False),
                                  fields.get("accelerationMps2"))
        # Was beim Lesen herauskommt: der Kurs wird auf Hundertstel gerundet und im Kreis gehalten
        decoded = dict(fields)
        if fields.get("headingDeg") is not None:
            decoded["headingDeg"] = round(fields["headingDeg"] % 360.0 * 100) % (HEADING_MAXIMUM + 1) / 100
        return dict(decoded, encoded=encoded.hex())

    return {
        "comment": "Erzeugt mit tools/esp-sim/usb_stream.py --write-vectors; geprüft von C++ und Python",
        "cobs": [{"data": data.hex(), "encoded": encoded.hex()} for data, encoded in _cobs_examples()],
        "frames": [
            {"espTimeMicros": 123_456_789_012, "rssiDbm": -71, "hasFcs": True, "frame": frame_with_fcs.hex(),
             "ethernet": ethernet.hex(),
             "encoded": encode_frame(frame_with_fcs, 123_456_789_012, -71, True).hex()},
            {"espTimeMicros": 0, "rssiDbm": -95, "hasFcs": False, "frame": frame_without_fcs.hex(),
             "ethernet": ethernet.hex(),
             "encoded": encode_frame(frame_without_fcs, 0, -95, False).hex()},
        ],
        "status": [status_vector(status), status_vector(status_idle), status_vector(status_diagnostics),
                   status_vector(status_compatibility), status_vector(status_transmit),
                   status_vector(status_receive_only), status_vector(status_mode), status_vector(status_send_error),
                   status_vector(status_tx_done),
                   status_vector(status_mode_receive_only)],
        # Sendeerlaubnis von der App zum ESP (Typ 0x82)
        "txControls": [
            {"enabled": True, "encoded": encode_tx_control(True).hex()},
            {"enabled": False, "encoded": encode_tx_control(False).hex()},
        ],
        # Betriebsart von der App zum ESP (Typ 0x83)
        "modes": [
            {"txTest": True, "encoded": encode_mode(True).hex()},
            {"txTest": False, "encoded": encode_mode(False).hex()},
        ],
        # Rahmen von der App zum ESP (Typ 0x81): der kürzeste mögliche und ein echter
        "txFrames": [
            {"frame": "88000000ffffffffffff", "encoded": encode_tx_frame(bytes.fromhex("88000000ffffffffffff")).hex()},
            {"frame": frame_without_fcs.hex(), "encoded": encode_tx_frame(frame_without_fcs).hex()},
        ],
        "positions": [position_vector(fields) for fields in positions],
        # Fassung 1 (34 Byte, ohne Drehrate und Flags): muss ein Leser weiter annehmen
        "positionsLegacy": [{
            "writerTimeMicros": 1_234_567_890, "latitudeDeg": 51.2720970, "longitudeDeg": 7.1943830,
            "altitudeMeters": 207.6, "speedMps": 4.25, "headingDeg": 183.47, "accuracyMeters": 6.5,
            "clockTimeMs": 1792858266345,
            "encoded": encode_record(TYPE_POSITION, struct.pack(
                POSITION_FORMAT_V1, 1_234_567_890, round(51.2720970 * 1e7), round(7.1943830 * 1e7),
                20760, 425, 18347, 650, 1792858266345)).hex(),
        }],
        # Fassung 2 (37 Byte, mit Drehrate und Flags, ohne Beschleunigung): ebenso
        "positionsV2": [{
            "writerTimeMicros": 1_234_567_890, "latitudeDeg": 51.2720970, "longitudeDeg": 7.1943830,
            "altitudeMeters": 207.6, "speedMps": 4.25, "headingDeg": 183.47, "accuracyMeters": 6.5,
            "clockTimeMs": 1792858266345, "yawRateDegPerSec": -12.75, "headingTrusted": True,
            "encoded": encode_record(TYPE_POSITION, struct.pack(
                POSITION_FORMAT_V2, 1_234_567_890, round(51.2720970 * 1e7), round(7.1943830 * 1e7),
                20760, 425, 18347, 650, 1792858266345, -1275, FLAG_HEADING_TRUSTED)).hex(),
        }],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--write-vectors", action="store_true", help=f"Testvektoren nach {VECTORS_FILE} schreiben")
    arguments = parser.parse_args()
    if arguments.write_vectors:
        VECTORS_FILE.write_text(json.dumps(build_vectors(), indent=1, ensure_ascii=False) + "\n")
        print(f"geschrieben: {VECTORS_FILE}")


if __name__ == "__main__":
    main()
