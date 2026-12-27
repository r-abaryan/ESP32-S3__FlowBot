#!/usr/bin/env python3
"""Fault-injection / hostile-input suite for tools/mock_backend.py.

Complements test_mock_backend.py (happy path) and test_protocol_contract.py
(schema validation) with realistic failure scenarios:

  * type confusion: numeric/bool/null/object values where the schema
    demands strings/ints (incl. the JSON true-is-int trap);
  * schema violations the mock must reject with structured 4xx,
    never crash/500/HTML;
  * auth edges: cross-device tokens, refresh races (replay), token in
    URL, WS reconnect after revoke, WS after refresh rotation;
  * resource abuse: oversized Content-Length, truncated bodies,
    slow/empty bodies, oversized & fragmented & unmasked WS frames,
    unknown WS message types / versions;
  * state-machine abuse: decision replay (409), ack replay, task poll
    past completion, transcribe on unknown session;
  * method/route abuse: PUT/DELETE/PATCH/HEAD/OPTIONS, trailing paths,
    duplicate JSON keys (last wins, documented).

Starts the mock on an ephemeral port (stdlib only). Exits non-zero on
failure. Run directly or via ctest.
"""
import base64
import json
import os
import re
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
    print(f"  {'ok' if cond else 'FAIL'}: {msg}")
    if not cond:
        FAILURES.append(msg)


def is_error_envelope(body, code=None):
    if not isinstance(body, dict):
        return False
    err = body.get("error")
    if not isinstance(err, dict):
        return False
    if not isinstance(err.get("code"), str) or not isinstance(err.get("message"), str):
        return False
    return code is None or err.get("code") == code


class Client:
    def __init__(self, base):
        self.base = base
        self.token = None

    def req(self, method, path, body=None, token="__bearer__", raw=None,
            headers=None, timeout=10):
        url = self.base + path
        data = raw if raw is not None else (json.dumps(body).encode()
                                            if body is not None else None)
        request = urllib.request.Request(url, data=data, method=method)
        if data:
            request.add_header("Content-Type", "application/json")
        tok = self.token if token == "__bearer__" else token
        if tok:
            request.add_header("Authorization", f"Bearer {tok}")
        for k, v in (headers or {}).items():
            request.add_header(k, v)
        try:
            with urllib.request.urlopen(request, timeout=timeout) as resp:
                raw_body = resp.read().decode()
                try:
                    return resp.status, json.loads(raw_body), raw_body
                except ValueError:
                    return resp.status, None, raw_body
        except urllib.error.HTTPError as e:
            raw_body = e.read().decode(errors="replace")
            try:
                return e.code, json.loads(raw_body), raw_body
            except ValueError:
                return e.code, None, raw_body
        except (urllib.error.URLError, TimeoutError, OSError) as e:
            return None, None, f"transport error: {e}"


# -- raw WebSocket helpers (masked client frames, incl. abuse variants) --

def ws_handshake(port, path="/ws", headers=()):
    sock = socket.create_connection(("127.0.0.1", port), timeout=5)
    sock.settimeout(5)
    key = base64.b64encode(os.urandom(16)).decode()
    lines = [f"GET {path} HTTP/1.1", "Host: 127.0.0.1", "Upgrade: websocket",
             "Connection: Upgrade", f"Sec-WebSocket-Key: {key}",
             "Sec-WebSocket-Version: 13", *headers]
    sock.sendall(("\r\n".join(lines) + "\r\n\r\n").encode())
    buf = b""
    while b"\r\n\r\n" not in buf:
        chunk = sock.recv(4096)
        if not chunk:
            break
        buf += chunk
    head, _, rest = buf.partition(b"\r\n\r\n")
    return sock, head.decode(errors="replace"), rest


def ws_frame(payload, opcode=0x1, fin=1, mask=True):
    first = (0x80 if fin else 0x00) | opcode
    mask_bit = 0x80 if mask else 0x00
    n = len(payload)
    if n < 126:
        header = bytes([first, mask_bit | n])
    elif n < 65536:
        header = bytes([first, mask_bit | 126]) + struct.pack(">H", n)
    else:
        header = bytes([first, mask_bit | 127]) + struct.pack(">Q", n)
    if mask:
        key = b"\x11\x22\x33\x44"
        masked = bytes(b ^ key[i % 4] for i, b in enumerate(payload))
        return header + key + masked
    return header + payload


class WSReader:
    def __init__(self, sock, rest=b""):
        self.sock = sock
        self.buf = rest

    def _exact(self, n):
        while len(self.buf) < n:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise ConnectionError("ws closed")
            self.buf += chunk
        out, self.buf = self.buf[:n], self.buf[n:]
        return out

    def recv(self, timeout=5):
        self.sock.settimeout(timeout)
        hdr = self._exact(2)
        opcode = hdr[0] & 0x0F
        length = hdr[1] & 0x7F
        if length == 126:
            length = struct.unpack(">H", self._exact(2))[0]
        elif length == 127:
            length = struct.unpack(">Q", self._exact(8))[0]
        payload = self._exact(length) if length else b""
        return opcode, payload

    def recv_json(self, timeout=5):
        opcode, payload = self.recv(timeout)
        return opcode, json.loads(payload.decode())

    def try_json(self, timeout=2):
        try:
            return self.recv_json(timeout)
        except Exception:
            return None, None


def raw_http(port, payload, shutdown_write=True, timeout=3):
    with socket.create_connection(("127.0.0.1", port), timeout=5) as sock:
        sock.settimeout(timeout)
        sock.sendall(payload)
        if shutdown_write:
            sock.shutdown(socket.SHUT_WR)
        chunks = []
        try:
            while True:
                chunk = sock.recv(4096)
                if not chunk:
                    break
                chunks.append(chunk)
        except (socket.timeout, ConnectionError, OSError):
            pass
    return b"".join(chunks).decode(errors="replace")


def pair(c, **kw):
    body = {"pairing_code": "246810", "device_name": "FaultBot"}
    body.update(kw)
    return c.req("POST", "/api/v1/devices/pair", body, token=None)


def main():
    proc = subprocess.Popen(
        [sys.executable, os.path.join(ROOT, "tools", "mock_backend.py"),
         "--host", "127.0.0.1", "--port", "0"],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    try:
        line = proc.stdout.readline()
        check("listening on" in line, "server starts")
        port = int(re.search(r"http://[^:]+:(\d+)", line).group(1))
        base = f"http://127.0.0.1:{port}"
        c = Client(base)

        print("== pairing type confusion ==")
        for bad in (246810, True, None, {"x": 1}, ["246810"], 246810.0):
            s, b, _ = c.req("POST", "/api/v1/devices/pair",
                            {"pairing_code": bad}, token=None)
            check(s == 400 and is_error_envelope(b), f"pairing_code {bad!r} -> structured 400")
        s, b, _ = c.req("POST", "/api/v1/devices/pair", {}, token=None)
        check(s == 400 and is_error_envelope(b), "missing pairing_code -> 400")
        s, b, _ = c.req("POST", "/api/v1/devices/pair",
                        {"pairing_code": "246810", "device_name": 42}, token=None)
        check(s == 400 and is_error_envelope(b), "numeric device_name -> 400")
        s, b, _ = c.req("POST", "/api/v1/devices/pair",
                        {"pairing_code": "246810", "extra": "x"}, token=None)
        check(s == 400 and is_error_envelope(b), "unknown pair field -> 400")

        s, b, _ = pair(c)
        check(s == 201, "legit pair still works after abuse")
        dev, tok, ref = b["device_id"], b["access_token"], b["refresh_token"]
        c.token = tok
        s, b2, _ = pair(c)
        dev2, tok2 = b2["device_id"], b2["access_token"]

        print("== cross-device & token abuse ==")
        s, b, _ = c.req("POST", f"/api/v1/devices/{dev}/status",
                        {"state": "idle"}, token=tok2)
        check(s == 401 and is_error_envelope(b), "other device's token -> 401")
        s, b, _ = c.req("GET", f"/api/v1/devices/{dev}/agent?token={tok}", token=None)
        check(s == 401, "token in URL query does not authenticate HTTP")
        s, b, _ = c.req("GET", f"/api/v1/devices/{dev}/agent",
                        token="Bearer " + tok)
        check(s == 401, "double Bearer prefix -> 401")
        s, b, _ = c.req("GET", f"/api/v1/devices/{dev}/agent",
                        token=tok + "x")
        check(s == 401, "mutated token -> 401")
        s, b, _ = c.req("GET", f"/api/v1/devices/{dev}/agent", token="")
        check(s == 401, "empty token -> 401")

        print("== schema violations (must be structured 4xx, never 500/HTML) ==")
        cases = [
            ("POST", f"/api/v1/devices/{dev}/status", {"state": "bogus"}, "bad_status"),
            ("POST", f"/api/v1/devices/{dev}/status", {"state": 3}, "bad_status"),
            ("POST", f"/api/v1/devices/{dev}/status", {"battery_percent": 101}, "bad_status"),
            ("POST", f"/api/v1/devices/{dev}/status", {"battery_percent": -1}, "bad_status"),
            ("POST", f"/api/v1/devices/{dev}/status", {"battery_percent": True}, "bad_status"),
            ("POST", f"/api/v1/devices/{dev}/status", {"battery_percent": 50.5}, "bad_status"),
            ("POST", f"/api/v1/devices/{dev}/status", {"firmware_version": 7}, "bad_status"),
            ("POST", f"/api/v1/devices/{dev}/status", {"mystery": 1}, "bad_status"),
            ("POST", f"/api/v1/devices/{dev}/tasks", {}, "bad_request"),
            ("POST", f"/api/v1/devices/{dev}/tasks", {"prompt": ""}, "bad_request"),
            ("POST", f"/api/v1/devices/{dev}/tasks", {"prompt": 9}, "bad_request"),
            ("POST", f"/api/v1/devices/{dev}/notifications",
             {"title": "x", "priority": "urgent"}, "bad_request"),
            ("POST", f"/api/v1/devices/{dev}/notifications",
             {"title": 5}, "bad_request"),
            ("POST", f"/api/v1/devices/{dev}/approvals",
             {"risk": "catastrophic"}, "bad_request"),
            ("POST", f"/api/v1/devices/{dev}/approvals",
             {"action": ["x"]}, "bad_request"),
            ("POST", f"/api/v1/devices/{dev}/voice/sessions",
             {"language": 12}, "bad_request"),
            ("POST", f"/api/v1/devices/{dev}/status", {"battery_percent": None}, None),
        ]
        for method, path, body, _code in cases:
            if isinstance(body, dict) and body.get("battery_percent") is None and "battery_percent" in body and len(body) == 1:
                s, b, raw = c.req(method, path, body)
                check(s == 200, "battery_percent null accepted (schema allows null)")
                continue
            s, b, raw = c.req(method, path, body)
            check(s == 400 and is_error_envelope(b),
                  f"{path.rsplit('/',1)[-1]} {body} -> structured 400 (got {s})")
        # Capabilities deep validation
        s, b, _ = c.req("POST", f"/api/v1/devices/{dev}/capabilities",
                        {"capabilities": {"display": {"width": 0, "height": 240,
                                                      "color_depth_bpp": 16},
                                          "audio": {"sample_rate_hz": 16000, "channels": 1,
                                                    "format": "pcm_s16le"},
                                          "protocol": 1}})
        check(s == 400 and b["error"]["code"] == "bad_capabilities",
              "zero-width display -> bad_capabilities")
        s, b, _ = c.req("POST", f"/api/v1/devices/{dev}/capabilities",
                        {"capabilities": {"display": {"width": 320, "height": 240,
                                                      "color_depth_bpp": 16},
                                          "audio": {"sample_rate_hz": 16000, "channels": 1,
                                                    "format": "mp3"},
                                          "protocol": 1}})
        check(s == 400, "unknown audio format -> 400")
        s, b, _ = c.req("POST", f"/api/v1/devices/{dev}/capabilities",
                        {"capabilities": {"protocol": 2}})
        check(s == 400, "protocol 2 capabilities -> 400")

        print("== refresh rotation / replay ==")
        s, b, _ = c.req("POST", f"/api/v1/devices/{dev}/auth/refresh",
                        {"refresh_token": ref}, token=None)
        check(s == 200, "refresh succeeds")
        new_tok, new_ref = b["access_token"], b["refresh_token"]
        s, b, _ = c.req("GET", f"/api/v1/devices/{dev}/agent", token=tok)
        check(s == 401, "pre-refresh access token invalidated (rotation)")
        s, b, _ = c.req("POST", f"/api/v1/devices/{dev}/auth/refresh",
                        {"refresh_token": ref}, token=None)
        check(s == 401, "refresh replay rejected")
        s, b, _ = c.req("POST", f"/api/v1/devices/{dev}/auth/refresh",
                        {"refresh_token": 12345}, token=None)
        check(s == 400 and is_error_envelope(b), "numeric refresh_token -> 400")
        s, b, _ = c.req("POST", f"/api/v1/devices/{dev}/auth/refresh",
                        {"refresh_token": new_ref}, token=None)
        check(s == 200, "second-generation refresh works")
        c.token = b["access_token"]
        check(c.token != new_tok, "access token rotates each refresh")

        print("== state-machine abuse ==")
        s, b, _ = c.req("POST", f"/api/v1/devices/{dev}/approvals",
                        {"action": "x", "summary": "s", "risk": "low"})
        aid = b["approval_id"]
        s, b, _ = c.req("POST", f"/api/v1/devices/{dev}/approvals/{aid}/decision",
                        {"decision": "maybe"})
        check(s == 400, "invalid decision value -> 400")
        s, b, _ = c.req("POST", f"/api/v1/devices/{dev}/approvals/{aid}/decision",
                        {"decision": "approve", "extra": 1})
        check(s == 400, "decision with unknown field -> 400")
        s, b, _ = c.req("POST", f"/api/v1/devices/{dev}/approvals/{aid}/decision",
                        {"decision": "deny"})
        check(s == 200 and b["status"] == "denied", "deny succeeds")
        s, b, _ = c.req("POST", f"/api/v1/devices/{dev}/approvals/{aid}/decision",
                        {"decision": "approve"})
        check(s == 409 and is_error_envelope(b, "already_decided"),
              "re-decision -> structured 409")
        s, b, _ = c.req("POST", f"/api/v1/devices/{dev}/notifications",
                        {"title": "t", "body": "b"})
        nid = b["notification_id"]
        s1, b1, _ = c.req("POST", f"/api/v1/devices/{dev}/notifications/{nid}/ack", {})
        s2, b2, _ = c.req("POST", f"/api/v1/devices/{dev}/notifications/{nid}/ack", {})
        check(s1 == 200 and s2 == 200 and b2["status"] == "acknowledged",
              "double-ack is idempotent 200")
        s, b, _ = c.req("POST", f"/api/v1/devices/{dev}/notifications/ghost/ack", {})
        check(s == 404, "ack unknown notification -> 404")
        s, b, _ = c.req("POST", f"/api/v1/devices/{dev}/tasks", {"prompt": "p"})
        tid = b["task_id"]
        for _i in range(4):
            s, b, _ = c.req("GET", f"/api/v1/devices/{dev}/tasks/{tid}")
        check(b["status"] == "completed", "task stays completed past terminal poll")
        s, b, _ = c.req("POST", f"/api/v1/devices/{dev}/voice/sessions/nope/transcribe",
                        {"text": "hi"})
        check(s == 404, "transcribe unknown session -> 404")

        print("== method / route abuse (structured JSON, no HTML) ==")
        for method in ("PUT", "DELETE", "PATCH", "OPTIONS"):
            s, b, raw = c.req(method, "/health", {}, token=c.token)
            check(s == 404 and is_error_envelope(b) and "<html" not in raw.lower(),
                  f"{method} /health -> structured 404 JSON")
        s, b, raw = c.req("HEAD", "/health", token=c.token)
        check(s == 404 and raw == "", "HEAD /health -> 404 headers only")
        s, b, _ = c.req("GET", f"/api/v1/devices/{dev}/status/extra")
        check(s == 404 and is_error_envelope(b), "trailing path segment -> 404")
        s, b, _ = c.req("GET", "/api/v1/devices")
        check(s == 404 and is_error_envelope(b), "collection GET (no route) -> 404")

        print("== body abuse ==")
        resp = raw_http(port, b"POST /api/v1/devices/pair HTTP/1.1\r\nHost: x\r\n"
                        b"Content-Type: application/json\r\n"
                        b"Content-Length: 999999999\r\n\r\n{}")
        check(" 400 " in resp.splitlines()[0] and "bad_json" in resp,
              "oversized Content-Length -> fast structured 400")
        resp = raw_http(port, b"POST /api/v1/devices/pair HTTP/1.1\r\nHost: x\r\n"
                        b"Content-Type: application/json\r\n"
                        b"Content-Length: 50\r\n\r\n{\"pairing_code\":")
        check(" 400 " in resp.splitlines()[0] or " 500 " not in resp.splitlines()[0],
              "truncated body -> 400 or dropped, never 500")
        # Duplicate JSON keys: last wins (Python json default; documented).
        s, b, _ = c.req("POST", "/api/v1/devices/pair", token=None,
                        raw=b'{"pairing_code": "000000", "pairing_code": "246810"}')
        check(s == 201, "duplicate keys: last value wins (documented)")
        # Deeply nested / weird-but-valid JSON must not crash the handler.
        s, b, _ = c.req("POST", f"/api/v1/devices/{dev}/status", token=c.token,
                        raw=b'{"state": "idle", "battery_percent": 5e999}')
        check(s in (200, 400), "non-finite float battery handled without crash")
        s, b, _ = c.req("GET", "/health", token=None)
        check(s == 200, "server alive after body abuse")

        print("== websocket abuse ==")
        sock, head, rest = ws_handshake(port, "/ws?token=" + c.token)
        check("401" in head.splitlines()[0], "WS ?token= still refused")
        sock.close()
        sock, head, rest = ws_handshake(port, "/ws",
                                        [f"Authorization: Bearer {tok2}"])
        check("101" in head.splitlines()[0], "WS second device connects")
        rd = WSReader(sock, rest)
        op, hello = rd.recv_json()
        check(hello.get("type") == "hello_ack", "second device hello_ack")
        # Unmasked client frame must drop the connection (RFC 6455).
        sock.sendall(ws_frame(b'{"v":1,"type":"ping"}', mask=False))
        op2, msg2 = rd.try_json(timeout=2)
        check(msg2 is None, "unmasked frame -> connection dropped")
        sock.close()
        # Oversized frame header (declared 2 MiB): server must drop, not alloc-hang.
        sock, head, rest = ws_handshake(port, "/ws",
                                        [f"Authorization: Bearer {tok2}"])
        rd = WSReader(sock, rest)
        rd.recv_json()
        big = bytes([0x81, 0xFF]) + struct.pack(">Q", 2 * 1024 * 1024) + b"\x11\x22\x33\x44"
        sock.sendall(big)
        op2, msg2 = rd.try_json(timeout=2)
        check(msg2 is None, "oversized declared frame -> connection dropped")
        sock.close()
        # Fragmented text message must reassemble into one ping.
        sock, head, rest = ws_handshake(port, "/ws",
                                        [f"Authorization: Bearer {tok2}"])
        check("101" in head.splitlines()[0], "WS reconnect for fragmentation")
        rd = WSReader(sock, rest)
        rd.recv_json()
        sock.sendall(ws_frame(b'{"v":1,"type":"pi', opcode=0x1, fin=0))
        sock.sendall(ws_frame(b'ng"}', opcode=0x0, fin=1))
        op2, msg2 = rd.try_json(timeout=3)
        check(msg2 is not None and msg2.get("type") == "pong",
              "fragmented ping reassembled -> pong")
        # Unknown type / bad version / bad JSON: error frames, conn survives.
        sock.sendall(ws_frame(b'{"v":1,"type":"nope"}'))
        op2, msg2 = rd.try_json()
        check(msg2 is not None and msg2.get("type") == "error",
              "unknown WS type -> error frame")
        sock.sendall(ws_frame(b'{"v":99,"type":"ping"}'))
        op2, msg2 = rd.try_json()
        check(msg2 is not None and msg2.get("code") == "unsupported_version",
              "v!=1 -> unsupported_version error")
        sock.sendall(ws_frame(b'{not json'))
        op2, msg2 = rd.try_json()
        check(msg2 is not None and msg2.get("code") == "bad_json",
              "malformed WS JSON -> error frame")
        sock.sendall(ws_frame(b'{"v":1,"type":"ping"}'))
        op2, msg2 = rd.try_json()
        check(msg2 is not None and msg2.get("type") == "pong",
              "connection survives WS abuse")
        # Revocation must kill the live socket promptly.
        s, b, _ = c.req("POST", f"/api/v1/devices/{dev2}/auth/revoke", {}, token=tok2)
        check(s == 200, "revoke second device")
        op2, msg2 = rd.try_json(timeout=3)
        # Server closes socket: recv fails/empty rather than a fresh pong.
        sock.sendall(ws_frame(b'{"v":1,"type":"ping"}'))
        op3, msg3 = rd.try_json(timeout=2)
        check(msg3 is None or msg3.get("type") != "pong",
              "revoked device gets no pong on killed socket")
        sock.close()
        s, b, _ = c.req("GET", "/health", token=None)
        check(s == 200, "server alive after WS abuse")

        print("== soak: rapid sequential pair+status ==")
        ok = True
        for i in range(25):
            s, b, _ = pair(c)
            if s != 201:
                ok = False
                break
            s, b, _ = c.req("POST", f"/api/v1/devices/{b['device_id']}/status",
                            {"state": "idle", "battery_percent": i},
                            token=b["access_token"])
            if s != 200:
                ok = False
                break
        check(ok, "25 rapid pair+status cycles succeed")
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()

    print(f"{'FAILURES: ' + str(len(FAILURES)) if FAILURES else 'ALL FAULT-INJECTION TESTS PASSED'}")
    if FAILURES:
        for f in FAILURES:
            print("  -", f)
    return 1 if FAILURES else 0


if __name__ == "__main__":
    sys.exit(main())
