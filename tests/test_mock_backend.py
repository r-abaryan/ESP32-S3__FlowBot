#!/usr/bin/env python3
"""Integration test for tools/mock_backend.py (stdlib only).

Starts the mock on an ephemeral port, then exercises pairing/auth,
status, voice sessions, task lifecycle, approvals, notifications and
the WebSocket voice flow with a raw-socket RFC 6455 client.
Exits non-zero on failure. Run directly or via ctest.
"""
import base64
import hashlib
import json
import os
import socket
import struct
import subprocess
import sys
import time
import urllib.error
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FAILURES = []


def check(cond, msg):
    if cond:
        print(f"  ok: {msg}")
    else:
        FAILURES.append(msg)
        print(f"  FAIL: {msg}")


class Client:
    def __init__(self, base):
        self.base = base
        self.token = None

    def req(self, method, path, body=None, token="__bearer__", headers=None):
        url = self.base + path
        data = json.dumps(body).encode() if body is not None else None
        request = urllib.request.Request(url, data=data, method=method)
        if data:
            request.add_header("Content-Type", "application/json")
        tok = self.token if token == "__bearer__" else token
        if tok:
            request.add_header("Authorization", f"Bearer {tok}")
        for k, v in (headers or {}).items():
            request.add_header(k, v)
        try:
            with urllib.request.urlopen(request, timeout=10) as resp:
                return resp.status, json.loads(resp.read().decode())
        except urllib.error.HTTPError as e:
            raw = e.read().decode()
            try:
                return e.code, json.loads(raw)
            except ValueError:
                return e.code, {"raw": raw}


# -- tiny raw WebSocket client -------------------------------------------

def ws_connect(port, token):
    sock = socket.create_connection(("127.0.0.1", port), timeout=10)
    key = base64.b64encode(os.urandom(16)).decode()
    req = (
        "GET /ws HTTP/1.1\r\n"
        "Host: 127.0.0.1\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        f"Sec-WebSocket-Key: {key}\r\n"
        "Sec-WebSocket-Version: 13\r\n"
        f"Authorization: Bearer {token}\r\n"
        "\r\n"
    )
    sock.sendall(req.encode())
    buf = b""
    while b"\r\n\r\n" not in buf:
        chunk = sock.recv(4096)
        if not chunk:
            raise ConnectionError("handshake closed")
        buf += chunk
    head, _, rest = buf.partition(b"\r\n\r\n")
    assert b"101" in head.splitlines()[0], head
    accept = hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode())
    expected = base64.b64encode(accept.digest()).decode()
    assert expected.encode() in head, (expected, head)
    f = sock.makefile("rb")
    if rest:
        # Prepend any bytes that arrived with the handshake response.
        class Prepended:
            def __init__(self, prefix, f):
                self.prefix, self.f = prefix, f
            def read(self, n):
                out = b""
                if self.prefix:
                    take = self.prefix[:n]
                    out += take
                    self.prefix = self.prefix[len(take):]
                if len(out) < n:
                    out += self.f.read(n - len(out))
                return out
        f = Prepended(rest, f)
    return sock, f


def ws_send(sock, obj):
    payload = json.dumps(obj).encode()
    mask = os.urandom(4)
    masked = bytes(b ^ mask[i % 4] for i, b in enumerate(payload))
    header = bytearray([0x81])
    n = len(payload)
    if n < 126:
        header.append(0x80 | n)
    elif n < 65536:
        header.append(0x80 | 126)
        header.extend(struct.pack(">H", n))
    else:
        header.append(0x80 | 127)
        header.extend(struct.pack(">Q", n))
    sock.sendall(bytes(header) + mask + masked)


def _read_exact(f, n):
    buf = b""
    while len(buf) < n:
        chunk = f.read(n - len(buf))
        if not chunk:
            raise ConnectionError("ws closed")
        buf += chunk
    return buf


def ws_recv(f, timeout=10):
    hdr = _read_exact(f, 2)
    b0, b1 = hdr[0], hdr[1]
    opcode = b0 & 0x0F
    length = b1 & 0x7F
    if length == 126:
        length = struct.unpack(">H", _read_exact(f, 2))[0]
    elif length == 127:
        length = struct.unpack(">Q", _read_exact(f, 8))[0]
    # Server frames are unmasked per RFC6455.
    payload = _read_exact(f, length) if length else b""
    return opcode, payload



def ws_recv_json(f):
    opcode, payload = ws_recv(f)
    assert opcode == 0x1, f"expected text frame, got opcode {opcode}"
    return json.loads(payload.decode())


def main():
    proc = subprocess.Popen(
        [sys.executable, os.path.join(ROOT, "tools", "mock_backend.py"),
         "--host", "127.0.0.1", "--port", "0"],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    try:
        line = proc.stdout.readline()
        check("listening on" in line, f"server starts ({line.strip()[:80]})")
        import re as _re
        _m = _re.search(r"http://[^:]+:(\d+)", line)
        assert _m, f"cannot parse port from server banner: {line!r}"
        port = int(_m.group(1))
        base = f"http://127.0.0.1:{port}"
        c = Client(base)

        s, b = c.req("GET", "/health", token=None)
        check(s == 200 and b.get("ok") is True and b.get("protocol") == 1,
              "GET /health")

        s, b = c.req("POST", "/api/v1/devices/pair",
                     {"pairing_code": "000000", "device_name": "Nope"}, token=None)
        check(s == 401, "pairing with wrong code rejected (401)")

        s, b = c.req("POST", "/api/v1/devices/pair",
                     {"pairing_code": "246810", "device_name": "TestBot"}, token=None)
        check(s == 201 and "access_token" in b and "device_id" in b, "pairing succeeds")
        device_id = b["device_id"]
        c.token = b["access_token"]
        refresh = b["refresh_token"]

        s, b = c.req("POST", f"/api/v1/devices/{device_id}/status",
                     {"state": "idle"}, token=None)
        check(s == 401, "unauthenticated status post rejected")

        s, b = c.req("POST", f"/api/v1/devices/{device_id}/status",
                     {"state": "idle", "battery_percent": 87,
                      "firmware_version": "0.1.0-mock"})
        check(s == 200 and b["status"]["battery_percent"] == 87, "status post accepted")
        s, b = c.req("GET", f"/api/v1/devices/{device_id}/status")
        check(s == 200 and b["state"] == "idle", "status read back")

        s, b = c.req("POST", f"/api/v1/devices/{device_id}/auth/refresh",
                     {"refresh_token": refresh}, token=None)
        check(s == 200 and "access_token" in b, "token refresh")
        if s == 200:
            c.token = b["access_token"]

        s, b = c.req("GET", f"/api/v1/devices/{device_id}/agent")
        check(s == 200 and b.get("agent_id") == "flowbot-primary",
              "assigned agent reported")

        s, b = c.req("POST", f"/api/v1/devices/{device_id}/voice/sessions",
                     {"language": "en"})
        check(s == 201 and "session_id" in b, "voice session created")
        sid = b["session_id"]
        s, b = c.req("POST",
                     f"/api/v1/devices/{device_id}/voice/sessions/{sid}/transcribe",
                     {"text": "hello flowbot", "language": "en"})
        check(s == 200 and b["transcript"] == "hello flowbot" and b["mock"] is True,
              "mock transcribe echoes with mock flag")

        s, b = c.req("POST", f"/api/v1/devices/{device_id}/tasks",
                     {"prompt": "water the plants"})
        check(s == 201 and b["status"] == "queued", "task created queued")
        tid = b["task_id"]
        s1, b1 = c.req("GET", f"/api/v1/devices/{device_id}/tasks/{tid}")
        s2, b2 = c.req("GET", f"/api/v1/devices/{device_id}/tasks/{tid}")
        check(b1["status"] == "running" and b2["status"] == "completed"
              and b2["result"]["suggested_state"] == "success",
              "task lifecycle queued->running->completed")

        # WebSocket: connect, expect hello_ack, ping/pong, voice flow,
        # and a pushed approval.request created over HTTP.
        sock, f = ws_connect(port, c.token)
        hello = ws_recv_json(f)
        check(hello["type"] == "hello_ack" and hello["device_id"] == device_id,
              "ws hello_ack")

        ws_send(sock, {"v": 1, "type": "ping"})
        pong = ws_recv_json(f)
        check(pong["type"] == "pong", "ws ping->pong")

        ws_send(sock, {"v": 1, "type": "voice.start", "session_id": sid})
        check(ws_recv_json(f)["type"] == "voice.ready", "ws voice.ready")
        ws_send(sock, {"v": 1, "type": "voice.audio", "session_id": sid, "seq": 0})
        ws_send(sock, {"v": 1, "type": "voice.end", "session_id": sid})
        seen = []
        for _ in range(6):
            m = ws_recv_json(f)
            seen.append(m["type"] + (":" + m["state"] if m["type"] == "agent.state" else ""))
            if m["type"] == "agent.state" and m["state"] == "idle":
                break
        check("voice.transcript" in seen and "agent.state:thinking" in seen
              and "agent.state:speaking" in seen and "agent.state:success" in seen,
              f"ws voice flow thinking->speaking->success ({seen})")

        s, b = c.req("POST", f"/api/v1/devices/{device_id}/approvals",
                     {"action": "send_email", "summary": "Send the draft?",
                      "risk": "medium"})
        check(s == 201 and b["status"] == "pending", "approval created pending")
        aid = b["approval_id"]
        pushed = ws_recv_json(f)
        check(pushed["type"] == "approval.request"
              and pushed["approval"]["approval_id"] == aid,
              "approval.request pushed over ws")

        s, b = c.req("POST",
                     f"/api/v1/devices/{device_id}/approvals/{aid}/decision",
                     {"decision": "approve"})
        check(s == 200 and b["status"] == "approved", "approval approved")
        decided = ws_recv_json(f)
        check(decided["type"] == "approval.decided", "approval.decided pushed over ws")
        s, b = c.req("POST",
                     f"/api/v1/devices/{device_id}/approvals/{aid}/decision",
                     {"decision": "deny"})
        check(s == 409, "second decision rejected (409)")

        s, b = c.req("POST", f"/api/v1/devices/{device_id}/notifications",
                     {"title": "Hi", "body": "Mock notification"})
        check(s == 201, "notification created")
        nid = b["notification_id"]
        ws_recv_json(f)  # pushed notification frame
        s, b = c.req("POST", f"/api/v1/devices/{device_id}/notifications/{nid}/ack", {})
        check(s == 200 and b["status"] == "acknowledged", "notification acked")
        sock.close()

        s, b = c.req("GET", "/nope", token=None)
        check(s == 404 and "error" in b, "unknown route -> structured 404")

        # Malformed-body robustness: structured 400 `bad_json`, never a crash/500.
        def raw_request(payload):
            with socket.create_connection(("127.0.0.1", port), timeout=5) as sock:
                sock.settimeout(3)
                sock.sendall(payload)
                sock.shutdown(socket.SHUT_WR)
                chunks = []
                try:
                    while True:
                        chunk = sock.recv(4096)
                        if not chunk:
                            break
                        chunks.append(chunk)
                except socket.timeout:
                    pass
            return b"".join(chunks).decode(errors="replace")

        s, b = c.req("POST", "/api/v1/devices/pair", [1, 2, 3], token=None)
        check(s == 400 and b.get("error", {}).get("code") == "bad_json",
              "non-object JSON body -> structured 400 bad_json")

        resp = raw_request(
            b"POST /api/v1/devices/pair HTTP/1.1\r\nHost: 127.0.0.1\r\n"
            b"Content-Type: application/json\r\nContent-Length: nope\r\n\r\n{}")
        check(" 400 " in resp.splitlines()[0] and "bad_json" in resp,
              "malformed Content-Length -> structured 400 bad_json")

        resp = raw_request(
            b"POST /api/v1/devices/pair HTTP/1.1\r\nHost: 127.0.0.1\r\n"
            b"Content-Type: application/json\r\nContent-Length: 9\r\n\r\n{not json")
        check(" 400 " in resp.splitlines()[0] and "bad_json" in resp,
              "invalid JSON body -> structured 400 bad_json")
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()

    print(f"{'FAILURES: ' + str(len(FAILURES)) if FAILURES else 'ALL MOCK-BACKEND TESTS PASSED'}")
    return 1 if FAILURES else 0


if __name__ == "__main__":
    sys.exit(main())
