# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Gibt die Empfangsstatistik von its-rx als eine JSON-Zeile aus. Läuft auf dem Pi, rf-test.sh reicht es per SSH durch:
`ssh root@pi python3 - [port] < its_rx_stats.py`. Nur Standardbibliothek, liest den WebSocket von its-rx
(listen-port, Default 8765) bis zur ersten Nachricht mit Statistik.
"""
import base64
import json
import os
import socket
import struct
import sys

port = int(sys.argv[1]) if len(sys.argv) > 1 else 8765
connection = socket.create_connection(('127.0.0.1', port), timeout=10)
key = base64.b64encode(os.urandom(16)).decode()
connection.sendall((f'GET /ws HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n'
                    f'Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n').encode())
buffer = b''
while b'\r\n\r\n' not in buffer:
    buffer += connection.recv(4096)
buffer = buffer.split(b'\r\n\r\n', 1)[1]


def receive(count):
    global buffer
    while len(buffer) < count:
        chunk = connection.recv(65536)
        if not chunk:
            sys.exit('its-rx hat die Verbindung geschlossen')
        buffer += chunk
    data, buffer = buffer[:count], buffer[count:]
    return data


while True:
    head = receive(2)
    length = head[1] & 0x7f
    if length == 126:
        length = struct.unpack('!H', receive(2))[0]
    elif length == 127:
        length = struct.unpack('!Q', receive(8))[0]
    payload = receive(length)
    try:
        message = json.loads(payload)
    except ValueError:
        continue
    if isinstance(message, dict) and 'stats' in message:
        print(json.dumps(message['stats']))
        break
connection.close()
