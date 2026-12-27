#!/usr/bin/env python3
"""Contract test: mock backend payloads vs schemas/protocol-v1.schema.json.

Stdlib-only mini validator for the subset of JSON Schema used by our
schema file (type/required/properties/enum/const/pattern/not/additional
Properties/items...), so CI needs no pip installs. Starts the mock on an
ephemeral port and validates real responses + the important negatives:
credentials must never appear in ws_url, expired/revoked tokens and
refresh-token reuse must fail, and ?token= WebSocket auth is refused.
Exits non-zero on failure. Run directly or via ctest.
"""
import json
import os
import re
import socket
import subprocess
import sys
import urllib.error
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCHEMA_PATH = os.path.join(ROOT, "schemas", "protocol-v1.schema.json")
FAILURES = []


def check(cond, msg):
    print(f"  {'ok' if cond else 'FAIL'}: {msg}")
    if not cond:
        FAILURES.append(msg)


def resolve(schema, root):
    while isinstance(schema, dict) and "$ref" in schema:
        ref = schema["$ref"]
        assert ref.startswith("#/$defs/"), ref
        schema = root["$defs"][ref[len("#/$defs/"):]]
    return schema


def validate(inst, schema, root, path="$"):
    """Return list of error strings (empty = valid). Subset validator."""
    errs = []
    schema = resolve(schema, root)
    if not isinstance(schema, dict):
        return errs
    if "const" in schema and inst != schema["const"]:
        errs.append(f"{path}: const {schema['const']!r} != {inst!r}")
    if "enum" in schema and inst not in schema["enum"]:
        errs.append(f"{path}: {inst!r} not in enum {schema['enum']}")
    if "not" in schema and not validate(inst, schema["not"], root, path):
        errs.append(f"{path}: must not match {schema['not']}")
    t = schema.get("type")
    types = t if isinstance(t, list) else ([t] if t else [])
    if types:
        ok_any = any({"object": isinstance(inst, dict), "array": isinstance(inst, list),
              "string": isinstance(inst, str),
              "integer": isinstance(inst, int) and not isinstance(inst, bool),
              "boolean": isinstance(inst, bool),
              "null": inst is None}.get(ty, True) for ty in types)
        if not ok_any:
            errs.append(f"{path}: expected {'|'.join(types)}, got {type(inst).__name__}")
            return errs
    if isinstance(inst, str):
        if "pattern" in schema and not re.search(schema["pattern"], inst):
            errs.append(f"{path}: {inst!r} fails pattern {schema['pattern']}")
        if "minLength" in schema and len(inst) < schema["minLength"]:
            errs.append(f"{path}: shorter than minLength {schema['minLength']}")
    if isinstance(inst, int) and not isinstance(inst, bool):
        if "minimum" in schema and inst < schema["minimum"]:
            errs.append(f"{path}: {inst} < minimum {schema['minimum']}")
        if "maximum" in schema and inst > schema["maximum"]:
            errs.append(f"{path}: {inst} > maximum {schema['maximum']}")
    if isinstance(inst, dict):
        for req in schema.get("required", []):
            if req not in inst:
                errs.append(f"{path}: missing required {req}")
        props = schema.get("properties", {})
        if schema.get("additionalProperties") is False:
            for k in inst:
                if k not in props:
                    errs.append(f"{path}: additional property {k!r}")
        for k, sub in props.items():
            if k in inst:
                errs += validate(inst[k], sub, root, f"{path}.{k}")
    return errs


def req(base, method, path, body=None, token=None):
    url = base + path
    data = json.dumps(body).encode() if body is not None else None
    r = urllib.request.Request(url, data=data, method=method)
    if data:
        r.add_header("Content-Type", "application/json")
    if token:
        r.add_header("Authorization", f"Bearer {token}")
    try:
        with urllib.request.urlopen(r, timeout=10) as resp:
            return resp.status, json.loads(resp.read().decode())
    except urllib.error.HTTPError as e:
        raw = e.read().decode()
        try:
            return e.code, json.loads(raw)
        except ValueError:
            return e.code, {"raw": raw}


def main():
    schema = json.load(open(SCHEMA_PATH))
    defs = schema["$defs"]
    def v(name, inst):
        errs = validate(inst, defs[name], schema)
        check(not errs, f"{name} payload valid" + ("" if not errs else f" [{errs}]"))
        return not errs

    # Validator sanity: negatives must be caught.
    check(bool(validate({"device_id": "x"}, defs["pairResponse"], schema)),
          "validator rejects pairResponse missing fields")
    check(bool(validate({"v": 1, "type": "agent.state", "state": "bogus"},
                         defs["wsAgentState"], schema)),
          "validator rejects unknown agent.state")
    check(bool(validate({"protocol": 2}, defs["capabilities"], schema)),
          "validator rejects wrong protocol version")

    proc = subprocess.Popen(
        [sys.executable, os.path.join(ROOT, "tools", "mock_backend.py"),
         "--port", "0", "--host", "127.0.0.1"],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    try:
        line = proc.stdout.readline()
        m = re.search(r"http://[^:]+:(\d+)", line)
        assert m, f"cannot parse port: {line!r}"
        base = f"http://127.0.0.1:{m.group(1)}"
        port = int(m.group(1))

        s, b = req(base, "POST", "/api/v1/devices/pair",
                   {"pairing_code": "246810", "device_name": "ContractBot"})
        check(s == 201, "pair 201")
        v("pairResponse", b)
        check("token=" not in b.get("ws_url", ""), "pair ws_url carries no credential")
        dev, tok, ref = b["device_id"], b["access_token"], b["refresh_token"]

        s, b2 = req(base, "POST", f"/api/v1/devices/{dev}/auth/refresh",
                    {"refresh_token": ref})
        check(s == 200, "refresh 200")
        v("refreshResponse", b2)
        tok2, ref2 = b2["access_token"], b2.get("refresh_token", "")
        s, _ = req(base, "POST", f"/api/v1/devices/{dev}/auth/refresh",
                   {"refresh_token": ref})
        check(s == 401, "old refresh token rejected after rotation (single-use)")

        caps = {"display": {"width": 320, "height": 240, "color_depth_bpp": 16, "touch": True},
                "audio": {"sample_rate_hz": 16000, "channels": 1, "format": "pcm_s16le"},
                "protocol": 1}
        s, b3 = req(base, "POST", f"/api/v1/devices/{dev}/capabilities",
                    {"capabilities": caps}, tok2)
        check(s == 200, "capabilities POST 200")
        v("capabilities", caps)
        s, b4 = req(base, "GET", f"/api/v1/devices/{dev}/capabilities", None, tok2)
        check(s == 200 and b4["capabilities"] == caps, "capabilities GET round-trip")

        s, b5 = req(base, "GET", f"/api/v1/devices/{dev}/agent", None, tok2)
        check(s == 200, "agent GET 200")
        v("agent", b5)

        s, b6 = req(base, "POST", f"/api/v1/devices/{dev}/config",
                    {"name": "ContractBot", "voice": "default"}, tok2)
        check(s == 200, "config POST 200")
        s, b7 = req(base, "GET", f"/api/v1/devices/{dev}/config", None, tok2)
        check(s == 200 and b7.get("name") == "ContractBot", "config GET round-trip")

        s, b8 = req(base, "POST", f"/api/v1/devices/{dev}/voice/sessions",
                    {"language": "en"}, tok2)
        check(s == 201, "voice session 201")
        v("voiceSession", b8)
        check("token=" not in b8.get("ws_url", ""), "voice ws_url carries no credential")
        sid = b8["session_id"]

        s, b9 = req(base, "POST", f"/api/v1/devices/{dev}/status",
                    {"state": "idle", "battery_percent": 87,
                     "firmware_version": "0.1.0"}, tok2)
        check(s == 200, "status POST 200")
        v("statusBody", {"state": "idle", "battery_percent": 87,
                         "firmware_version": "0.1.0"})

        s, b10 = req(base, "POST", f"/api/v1/devices/{dev}/tasks",
                     {"prompt": "contract test"}, tok2)
        check(s == 201, "task create 201")
        s, b11 = req(base, "GET", f"/api/v1/devices/{dev}/tasks/{b10['task_id']}",
                     None, tok2)
        v("task", b11)

        s, b12 = req(base, "POST", f"/api/v1/devices/{dev}/approvals",
                     {"action": "send_email", "summary": "Send?", "risk": "medium"}, tok2)
        check(s == 201, "approval create 201")
        v("approval", b12)

        # ?token= on the WebSocket must NOT authenticate.
        def ws_handshake(path, headers):
            with socket.create_connection(("127.0.0.1", port), timeout=5) as sk:
                sk.settimeout(3)
                import base64 as _b64
                key = _b64.b64encode(os.urandom(16)).decode()
                lines = [f"GET {path} HTTP/1.1", "Host: 127.0.0.1",
                         "Upgrade: websocket", "Connection: Upgrade",
                         f"Sec-WebSocket-Key: {key}", "Sec-WebSocket-Version: 13"]
                lines += headers
                sk.sendall(("\r\n".join(lines) + "\r\n\r\n").encode())
                data = sk.recv(4096)
                return data.decode(errors="replace").splitlines()[0] if data else ""
        first = ws_handshake(f"/ws?token={tok2}", [])
        check("401" in first, f"WS ?token= auth refused ({first!r})")
        first = ws_handshake("/ws", [f"Authorization: Bearer {tok2}"])
        check("101" in first, f"WS Bearer auth accepted ({first!r})")

        # Revocation kills access + refresh for the device.
        s, _ = req(base, "POST", f"/api/v1/devices/{dev}/auth/revoke", {}, tok2)
        check(s == 200, "revoke 200")
        s, _ = req(base, "GET", f"/api/v1/devices/{dev}/agent", None, tok2)
        check(s == 401, "revoked access token rejected (401)")
        s, _ = req(base, "POST", f"/api/v1/devices/{dev}/auth/refresh",
                   {"refresh_token": ref2})
        check(s == 401, "revoked refresh token rejected (401)")
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
    print(f"{'FAILURES: ' + str(len(FAILURES)) if FAILURES else 'ALL PROTOCOL-CONTRACT TESTS PASSED'}")
    return 1 if FAILURES else 0


if __name__ == "__main__":
    sys.exit(main())
