"""What the Python tests share: a stand-in server on a free port, a plain HTTP call and a WebSocket client (stdlib only)."""
import base64
import http.client
import json
import os
import socket
import struct
import sys
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import mock_backend  # noqa: E402

CONNECT = "/api/devices/connect"
PAIRING = {"code": "WDJB-MJHT", "board": "test", "firmware": "0.0.0"}
_failed = []


def check(condition, message):
    print(f"  {'ok' if condition else 'FAIL'}: {message}")
    if not condition:
        _failed.append(message)


def finish(name):
    print(f"{name}: {len(_failed)} failures")
    return 1 if _failed else 0


class Server:
    """The stand-in, serving until the block ends."""

    def __enter__(self):
        self.http = mock_backend.start()
        self.port = self.http.server_address[1]
        self.flowsynt = self.http.flowsynt
        threading.Thread(target=self.http.serve_forever, daemon=True).start()
        return self

    def __exit__(self, *_):
        self.http.shutdown()
        self.http.server_close()

    def request(self, method, path, body=None, headers=None):
        """(status, decoded JSON or None). body: an object, or bytes as they are."""
        connection = http.client.HTTPConnection("127.0.0.1", self.port, timeout=5)
        try:
            data = body if isinstance(body, bytes) or body is None else json.dumps(body).encode()
            connection.request(method, path, data, headers or {})
            answer = connection.getresponse()
            text = answer.read()
            try:
                return answer.status, json.loads(text)
            except ValueError:
                return answer.status, None
        finally:
            connection.close()

    def pair(self, key=None, **changes):
        headers = {"Authorization": f"Bearer {key}"} if key else None
        return self.request("POST", "/api/devices/pair", {**PAIRING, **changes}, headers)

    def pair_new(self):
        """A device paired with a fresh code."""
        return self.pair(code=self.flowsynt.new_code())[1]


def received(server, type_, count):
    """The messages of a type, once `count` have arrived: a device can show its state before the server has read them."""
    until = time.monotonic() + 10
    while True:
        messages = [message for message in server.flowsynt.received if message["type"] == type_]
        if len(messages) >= count or time.monotonic() > until:
            return messages
        time.sleep(0.01)


class Socket:
    """A device's connection. status is the HTTP answer: 101 when it is open."""

    def __init__(self, port, key=None, path=CONNECT):
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=5)
        lines = [f"GET {path} HTTP/1.1", "Host: 127.0.0.1", "Upgrade: websocket", "Connection: Upgrade",
                 f"Sec-WebSocket-Key: {base64.b64encode(os.urandom(16)).decode()}", "Sec-WebSocket-Version: 13"]
        if key is not None:
            lines.append(f"Authorization: Bearer {key}")
        self.sock.sendall(("\r\n".join(lines) + "\r\n\r\n").encode())
        self.buffer = b""
        while b"\r\n\r\n" not in self.buffer:
            self._more()
        head, self.buffer = self.buffer.split(b"\r\n\r\n", 1)
        self.status = int(head.split()[1])

    def _more(self):
        chunk = self.sock.recv(4096)
        if not chunk:
            raise ConnectionError("closed")
        self.buffer += chunk

    def _take(self, size):
        while len(self.buffer) < size:
            self._more()
        taken, self.buffer = self.buffer[:size], self.buffer[size:]
        return taken

    def frame(self, payload, opcode=0x1, final=True, masked=True, size=None):
        """size: what the header claims, when not the truth."""
        size = len(payload) if size is None else size
        first, bit = (0x80 if final else 0) | opcode, 0x80 if masked else 0
        if size < 126:
            header = bytes([first, bit | size])
        elif size < 65536:
            header = bytes([first, bit | 126]) + struct.pack(">H", size)
        else:
            header = bytes([first, bit | 127]) + struct.pack(">Q", size)
        mask = os.urandom(4) if masked else b""
        self.sock.sendall(header + mask + (bytes(byte ^ mask[i % 4] for i, byte in enumerate(payload)) if masked else payload))

    def send(self, message):
        self.frame(json.dumps(message).encode())

    def receive(self):
        """(opcode, payload), or (None, None) when the connection ended without a word."""
        try:
            first, size = self._take(2)
            if size == 126:
                size = struct.unpack(">H", self._take(2))[0]
            return first & 0x0F, self._take(size)
        except OSError:
            return None, None

    def message(self):
        """The next message, or None when there is none."""
        opcode, payload = self.receive()
        return json.loads(payload) if opcode == 0x1 else None

    def close_code(self):
        """The code it was closed with, or None when it ended without one."""
        opcode, payload = self.receive()
        while opcode == 0x1:
            opcode, payload = self.receive()
        return struct.unpack(">H", payload[:2])[0] if opcode == 0x8 else None

    def opened(self):
        """hello_ack and the state. The message about speaking, in between, is in `voice`."""
        hello, self.voice = self.message(), self.message()
        return hello, self.message()

    def close(self):
        self.sock.close()
