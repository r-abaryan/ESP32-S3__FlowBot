#!/usr/bin/env python3
"""A stand-in for FlowSynt, for the simulator, the firmware and the tests (stdlib only).

It answers the three addresses of docs/API.md and keeps everything in memory. It is not
FlowSynt: give it no real Wi-Fi name, key or code.

Run:  python3 tools/mock_backend.py [--port 8765] [--host 127.0.0.1]
Pairing codes: WDJBMJHT, or FLOWBOT_MOCK_CODES=ONE,TWO. Each works once.

What the owner or the FlowBot would do is asked at addresses that FlowSynt does not have:
  POST /mock/code                               a new pairing code
  POST /mock/state   {"state", "text"}          what the face shows
  POST /mock/notify  {"kind", "text"}           a notice
  POST /mock/voice   {"max_seconds"}            speaking on, or off with 0
  POST /mock/answer  {"status", "body"}         the answer to the next recordings
  POST /mock/drop                               the connection breaks; the device stays paired
  POST /mock/remove                             the owner removes the device
"""
import argparse
import base64
import hashlib
import json
import os
import re
import secrets
import socket
import struct
import sys
import threading
import uuid
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

VERSION = 1
NAME = "Mock FlowBot"
CODE_LETTERS = "BCDFGHJKLMNPQRSTVWXZ"
CODE_LENGTH = 8
PAIR_ATTEMPTS = 5
#: Close codes a device tells apart: REMOVED ends its key, any other means try again.
REMOVED = 4401
REPLACED = 4409
#: Far above the longest message of protocol v1, which has under 200 characters.
MAX_MESSAGE_BYTES = 1024
WAV_HEADER, WAV_SECOND = 44, 32000
WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
TEXT, CLOSE, PING, PONG = 0x1, 0x8, 0x9, 0xA

ID = re.compile(r"[A-Za-z0-9_-]{1,64}")
LABEL = re.compile(r"[ -~]{1,40}")


def is_wav(data):
    """One second is 16,000 samples of 16 bit, after a header of exactly 44 bytes."""
    size = len(data) - WAV_HEADER
    return size >= 0 and size % 2 == 0 and data[:WAV_HEADER] == b"RIFF" + struct.pack("<I", size + 36) + b"WAVEfmt " \
        + struct.pack("<IHHIIHH", 16, 1, 1, 16000, WAV_SECOND, 2, 16) + b"data" + struct.pack("<I", size)


def label(value):
    return isinstance(value, str) and LABEL.fullmatch(value)


def battery(value):
    return value is None or (type(value) is int and 0 <= value <= 100)


def refusal_of(message):
    """The error code for a device's message, or None when it is one of protocol v1."""
    if not isinstance(message, dict):
        return "bad_message"
    if type(message.get("v")) is not int or message["v"] != VERSION:
        return "unsupported_version"
    if message.get("type") == "hello":
        good = label(message.get("board")) and label(message.get("firmware")) \
            and "battery" in message and battery(message["battery"])
    else:
        return "unknown_type"
    return None if good else "bad_message"


# -- WebSocket (RFC 6455), the server's side ---------------------------------

def receive_exactly(sock, size):
    data = b""
    while len(data) < size:
        chunk = sock.recv(size - len(data))
        if not chunk:
            raise ConnectionError("closed")
        data += chunk
    return data


def read_frame(sock):
    """One frame: (opcode, payload, final). Raises ConnectionError for one that must end the connection."""
    first, second = receive_exactly(sock, 2)
    if not second & 0x80:
        raise ConnectionError("a client's frames must be masked")
    size = second & 0x7F
    if size == 126:
        size = struct.unpack(">H", receive_exactly(sock, 2))[0]
    elif size == 127:
        size = struct.unpack(">Q", receive_exactly(sock, 8))[0]
    if size > MAX_MESSAGE_BYTES:
        raise ConnectionError("frame too large")
    mask = receive_exactly(sock, 4)
    payload = bytes(byte ^ mask[i % 4] for i, byte in enumerate(receive_exactly(sock, size)))
    return first & 0x0F, payload, bool(first & 0x80)


class Connection:
    """The live connection of the paired device."""

    def __init__(self, sock):
        self.sock = sock
        self.sending = threading.Lock()

    def frame(self, opcode, payload):
        size = len(payload)
        header = bytes([0x80 | opcode, size]) if size < 126 else bytes([0x80 | opcode, 126]) + struct.pack(">H", size)
        with self.sending:
            self.sock.sendall(header + payload)

    def send(self, type_, **fields):
        self.frame(TEXT, json.dumps({"v": VERSION, "type": type_, **fields}).encode())

    def close(self, code):
        try:
            self.frame(CLOSE, struct.pack(">H", code))
        except OSError:
            pass
        self.cut()

    def cut(self):
        """Ends it without a word, as a lost network does."""
        try:
            self.sock.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass

    def messages(self):
        """The device's messages, whole. Answers its pings."""
        parts, kind = b"", None
        while True:
            opcode, payload, final = read_frame(self.sock)
            if opcode == CLOSE:
                self.frame(CLOSE, payload[:2])
                return
            if opcode == PING:
                self.frame(PONG, payload)
                continue
            if opcode == PONG:
                continue
            if (opcode == 0) != (kind is not None):
                raise ConnectionError("a fragment out of order")
            kind, parts = opcode or kind, parts + payload
            if len(parts) > MAX_MESSAGE_BYTES:
                raise ConnectionError("message too large")
            if final:
                yield parts if kind == TEXT else None
                parts, kind = b"", None


class FlowSynt:
    """One FlowBot, its pairing codes and its device."""

    def __init__(self, codes):
        self.lock = threading.Lock()
        self.codes = set(codes)
        self.attempts = {}      # sender -> wrong codes
        self.key = None
        self.device_id = None
        self.connection = None
        self.state = {"state": "idle", "text": "Ready"}
        self.max_seconds = 0    # how long the owner lets one speak; 0: off
        self.voice_answer = (200, {"result": "sent"})
        self.recordings = []    # (bytes, age in ms) of each good one, not its sound
        self.received = []      # the device's messages, for the tests
        self.moved = []         # for each pairing, whether it came with the present key

    def new_code(self):
        code = "".join(secrets.choice(CODE_LETTERS) for _ in range(CODE_LENGTH))
        with self.lock:
            self.codes.add(code)
        return code

    def owns(self, header):
        """Whether an Authorization header has the present key."""
        return self.key is not None and secrets.compare_digest(header.encode(), f"Bearer {self.key}".encode())

    def pair(self, sender, body, header=""):
        """The HTTP status and answer. Pairing again replaces the device. Only the code decides: FlowSynt
        ends the key in the header when the device moves here, and ignores one that it does not know."""
        code, board, firmware = (body.get(field) for field in ("code", "board", "firmware"))
        typed = re.sub(r"[\s-]", "", code).upper() if isinstance(code, str) else ""
        if len(typed) != CODE_LENGTH or not label(board) or not label(firmware):
            return 400, {"error": "Send the code, the board and the firmware version."}
        with self.lock:
            if self.attempts.get(sender, 0) >= PAIR_ATTEMPTS:
                return 429, {"error": "Too many attempts. Try again later."}
            if typed not in self.codes:
                self.attempts[sender] = self.attempts.get(sender, 0) + 1
                return 404, {"error": "This code is wrong, used or expired."}
            self.codes.remove(typed)
            self.moved.append(self.owns(header))
            replaced, self.connection = self.connection, None
            self.key, self.device_id = "mock_" + secrets.token_urlsafe(32), str(uuid.uuid4())
            answer = {"device_id": self.device_id, "key": self.key, "name": NAME}
        if replaced:
            replaced.close(REMOVED)
        return 201, answer

    def connected(self, connection):
        with self.lock:
            replaced, self.connection = self.connection, connection
            state = dict(self.state)
        if replaced:
            replaced.close(REPLACED)
        connection.send("hello_ack", device_id=self.device_id, name=NAME)
        connection.send("voice", max_seconds=self.max_seconds)
        connection.send("agent.state", **state)

    def disconnected(self, connection):
        with self.lock:
            if self.connection is connection:
                self.connection = None

    def show(self, state, text):
        """Told only when it changed."""
        with self.lock:
            changed = self.state != {"state": state, "text": text}
            self.state = {"state": state, "text": text}
            connection = self.connection
        if changed and connection:
            connection.send("agent.state", state=state, text=text)

    def let_speak(self, max_seconds):
        with self.lock:
            self.max_seconds, connection = max_seconds, self.connection
        if connection:
            connection.send("voice", max_seconds=max_seconds)

    def refuse_voice(self, headers):
        """The answer that needs no sound, or None."""
        if not self.owns(headers.get("Authorization", "")):
            return 401, {"error": "This device is not paired."}
        if not self.max_seconds:
            return 403, {"result": "off"}
        age, size = headers.get("X-Recording-Age-Ms", ""), headers.get("Content-Length", "")
        if not re.fullmatch("[0-9]+", age) or not re.fullmatch("[0-9]+", size) \
                or int(size) > WAV_HEADER + self.max_seconds * WAV_SECOND:
            return 400, {"result": "bad_recording"}
        return None

    def remove(self):
        with self.lock:
            connection, self.connection, self.key = self.connection, None, None
        if connection:
            connection.close(REMOVED)

    def take(self, connection, payload):
        try:
            message = json.loads(payload) if payload is not None else None
        except ValueError:
            message = None
        refused = refusal_of(message)
        if refused:
            connection.send("error", code=refused)
            return
        with self.lock:
            self.received.append(message)


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "FlowBotMock/2"

    def log_message(self, format, *args):
        pass

    @property
    def flowsynt(self):
        return self.server.flowsynt

    def answer(self, status, body):
        data = json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def body(self):
        """The JSON object sent, or None. Never reads more than a device may send."""
        length = self.headers.get("Content-Length", "")
        if not length.isdecimal() or int(length) > MAX_MESSAGE_BYTES:
            self.close_connection = True
            return None
        try:
            body = json.loads(self.rfile.read(int(length)) or b"{}")
        except ValueError:
            return None
        return body if isinstance(body, dict) else None

    def do_GET(self):
        if self.path == "/health":
            return self.answer(200, {"ok": True})
        if self.path.split("?")[0] == "/api/devices/connect":
            return self.connect()
        return self.answer(404, {"error": "Not found"})

    def voice(self):
        refused = self.flowsynt.refuse_voice(self.headers)
        if refused:
            self.close_connection = True  # the rest of the sound is not read
            return self.answer(*refused)
        sound = self.rfile.read(int(self.headers["Content-Length"]))
        if not is_wav(sound):
            return self.answer(400, {"result": "bad_recording"})
        self.flowsynt.recordings.append((len(sound), int(self.headers["X-Recording-Age-Ms"])))
        return self.answer(*self.flowsynt.voice_answer)

    def do_POST(self):
        if self.path == "/api/devices/voice":
            return self.voice()
        body = self.body()
        if body is None:
            return self.answer(400, {"error": "Send a JSON object."})
        flowsynt = self.flowsynt
        if self.path == "/api/devices/pair":
            return self.answer(*flowsynt.pair(self.client_address[0], body, self.headers.get("Authorization", "")))
        if self.path == "/mock/code":
            return self.answer(201, {"code": flowsynt.new_code()})
        if self.path == "/mock/state":
            flowsynt.show(body["state"], body["text"])
        elif self.path == "/mock/voice":
            flowsynt.let_speak(body["max_seconds"])
        elif self.path == "/mock/answer":
            flowsynt.voice_answer = body["status"], body["body"]
        elif self.path == "/mock/notify":
            if flowsynt.connection:
                flowsynt.connection.send("notification", id=uuid.uuid4().hex, kind=body["kind"], text=body["text"])
        elif self.path == "/mock/drop":
            if flowsynt.connection:
                flowsynt.connection.cut()
        elif self.path == "/mock/remove":
            flowsynt.remove()
        else:
            return self.answer(404, {"error": "Not found"})
        return self.answer(200, {"ok": True})

    def connect(self):
        key = self.headers.get("Sec-WebSocket-Key")
        if not key or self.headers.get("Upgrade", "").lower() != "websocket":
            return self.answer(426, {"error": "Open a WebSocket here."})
        # In the header only: an address ends up in logs.
        if not self.flowsynt.owns(self.headers.get("Authorization", "")):
            return self.answer(401, {"error": "This device is not paired."})
        accept = base64.b64encode(hashlib.sha1((key + WS_GUID).encode()).digest()).decode()
        self.close_connection = True
        connection = Connection(self.connection)
        try:
            self.connection.sendall(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                     f"Sec-WebSocket-Accept: {accept}\r\n\r\n").encode())
            self.flowsynt.connected(connection)
            for payload in connection.messages():
                self.flowsynt.take(connection, payload)
        except OSError:
            pass  # the device is gone, or sent what ends a connection
        finally:
            self.flowsynt.disconnected(connection)


class Server(ThreadingHTTPServer):
    daemon_threads = True

    def handle_error(self, request, client_address):
        """A device that hangs up is not an error."""
        if not isinstance(sys.exc_info()[1], ConnectionError):
            super().handle_error(request, client_address)


def start(host="127.0.0.1", port=0, codes=("WDJBMJHT",)):
    """The server, listening. The caller serves it."""
    server = Server((host, port), Handler)
    server.flowsynt = FlowSynt(codes)
    return server


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8765)
    args = parser.parse_args()
    codes = [code.strip().upper() for code in os.environ.get("FLOWBOT_MOCK_CODES", "WDJBMJHT").split(",") if code.strip()]
    server = start(args.host, args.port, codes)
    print(f"flowbot-mock listening on http://{args.host}:{server.server_address[1]} (codes: {', '.join(codes)})", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
