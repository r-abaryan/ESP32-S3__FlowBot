#!/usr/bin/env python3
"""FlowSynt FlowBot mock backend (stdlib only, no dependencies).

This is a *mock* implementing the proposed API contract in docs/API.md.
It is NOT FlowSynt's real backend and must never be pointed at real
credentials or production data. Its job is to let the simulator/device
state machine be developed and tested end-to-end before the real
service exists.

Run:  python3 tools/mock_backend.py [--port 8765] [--host 127.0.0.1]
Pairing codes accepted by default: 246810 (override with
FLOWBOT_MOCK_PAIRING_CODES=comma,sep,list).

Transports:
  * HTTPS-style JSON over HTTP (safe to terminate TLS in front of it)
  * WebSocket (RFC 6455) at /ws for realtime voice/agent events
"""
import argparse
import base64
import hashlib
import json
import os
import secrets
import socket
import struct
import threading
import time
import uuid
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

PROTOCOL_VERSION = 1
SERVICE_NAME = "flowbot-mock-backend"
GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"

DEFAULT_PAIRING_CODES = {"246810"}


def pairing_codes():
    env = os.environ.get("FLOWBOT_MOCK_PAIRING_CODES", "")
    codes = {c.strip() for c in env.split(",") if c.strip()}
    return codes or set(DEFAULT_PAIRING_CODES)


class Store:
    """In-memory mock state (deliberately not persisted)."""

    def __init__(self):
        self.lock = threading.Lock()
        self.devices = {}          # device_id -> dict
        self.access_tokens = {}    # token -> device_id
        self.refresh_tokens = {}   # token -> device_id
        self.sessions = {}         # session_id -> dict
        self.tasks = {}            # task_id -> dict
        self.notifications = {}    # notif_id -> dict
        self.approvals = {}        # approval_id -> dict
        self.ws_by_device = {}     # device_id -> (sock, send_lock)
        self.revoked_devices = set()  # device_ids whose tokens are revoked

    def new_tokens(self, device_id):
        access = "mock-access-" + secrets.token_urlsafe(18)
        refresh = "mock-refresh-" + secrets.token_urlsafe(18)
        with self.lock:
            self.access_tokens[access] = device_id
            self.refresh_tokens[refresh] = device_id
        return access, refresh

    def device_for_token(self, token):
        if not token:
            return None
        with self.lock:
            dev = self.access_tokens.get(token)
            if dev is not None and dev in self.revoked_devices:
                return None
            return dev

    def revoke_device(self, device_id):
        with self.lock:
            self.revoked_devices.add(device_id)
            self.access_tokens = {t: d for t, d in self.access_tokens.items()
                                  if d != device_id}
            self.refresh_tokens = {t: d for t, d in self.refresh_tokens.items()
                                   if d != device_id}

    def ws_send(self, device_id, obj):
        with self.lock:
            entry = self.ws_by_device.get(device_id)
        if not entry:
            return False
        sock, send_lock = entry
        try:
            with send_lock:
                ws_send_frame(sock, 0x1, json.dumps(obj).encode())
            return True
        except OSError:
            with self.lock:
                self.ws_by_device.pop(device_id, None)
            return False


STORE = Store()


def now_iso():
    return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())


def err_body(code, message):
    return {"error": {"code": code, "message": message}}


# --------------------------------------------------------------------------
# Minimal RFC 6455 helpers (server side)
# --------------------------------------------------------------------------

def ws_accept_key(key):
    digest = hashlib.sha1((key + GUID).encode()).digest()
    return base64.b64encode(digest).decode()


def ws_send_frame(sock, opcode, payload):
    header = bytearray([0x80 | opcode])
    n = len(payload)
    if n < 126:
        header.append(n)
    elif n < 65536:
        header.append(126)
        header.extend(struct.pack(">H", n))
    else:
        header.append(127)
        header.extend(struct.pack(">Q", n))
    sock.sendall(bytes(header) + payload)


def _recv_exact(sock, n):
    buf = b""
    while len(buf) < n:
        chunk = sock.recv(n - len(buf))
        if not chunk:
            raise ConnectionError("client closed")
        buf += chunk
    return buf


def ws_read_frame(sock):
    b0, b1 = _recv_exact(sock, 2)
    opcode = b0 & 0x0F
    masked = bool(b1 & 0x80)
    length = b1 & 0x7F
    if length == 126:
        length = struct.unpack(">H", _recv_exact(sock, 2))[0]
    elif length == 127:
        length = struct.unpack(">Q", _recv_exact(sock, 8))[0]
    mask = _recv_exact(sock, 4) if masked else None
    payload = _recv_exact(sock, length) if length else b""
    if mask:
        payload = bytes(b ^ mask[i % 4] for i, b in enumerate(payload))
    return opcode, payload


# --------------------------------------------------------------------------
# HTTP handler
# --------------------------------------------------------------------------

class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "FlowBotMock/1.0"

    # -- plumbing --------------------------------------------------------
    def log_message(self, fmt, *args):  # keep test output clean
        pass

    def handle_error(self, request, client_address):
        pass  # suppress noisy traces on abrupt WS closes

    def _send_json(self, status, obj):
        body = json.dumps(obj).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("X-FlowBot-Protocol", str(PROTOCOL_VERSION))
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _read_json(self):
        try:
            length = int(self.headers.get("Content-Length") or 0)
        except ValueError:
            return None
        if length < 0:
            return None
        if length == 0:
            return {}
        raw = self.rfile.read(length)
        try:
            return json.loads(raw.decode())
        except (ValueError, UnicodeDecodeError):
            return None

    def _bearer_device(self):
        auth = self.headers.get("Authorization", "")
        if auth.startswith("Bearer "):
            return STORE.device_for_token(auth[7:].strip())
        return None

    def _require_device(self, device_id):
        """Returns True if bearer token matches device_id, else sends 401."""
        dev = self._bearer_device()
        if dev != device_id:
            self._send_json(401, err_body("unauthorized",
                                         "missing/invalid access token for device"))
            return False
        return True

    # -- routing ---------------------------------------------------------
    def do_GET(self):
        parsed = urlparse(self.path)
        parts = [p for p in parsed.path.split("/") if p]
        query = parse_qs(parsed.query)

        if parsed.path == "/ws":
            return self._handle_ws(query)
        if parts == ["health"]:
            return self._send_json(200, {
                "ok": True, "service": SERVICE_NAME,
                "protocol": PROTOCOL_VERSION, "time": now_iso()})
        if len(parts) >= 4 and parts[:2] == ["api", "v1"] and parts[2] == "devices":
            device_id = parts[3]
            rest = parts[4:]
            if rest == ["status"]:
                return self._get_status(device_id)
            if rest == ["agent"]:
                return self._get_agent(device_id)
            if rest == ["config"]:
                return self._get_config(device_id)
            if rest == ["capabilities"]:
                return self._get_capabilities(device_id)
            if rest == ["notifications"]:
                return self._list_notifications(device_id)
            if len(rest) == 2 and rest[0] == "tasks":
                return self._get_task(device_id, rest[1])
            if len(rest) == 2 and rest[0] == "approvals":
                return self._get_approval(device_id, rest[1])
        self._send_json(404, err_body("not_found", f"no route GET {self.path}"))

    def do_POST(self):
        parsed = urlparse(self.path)
        parts = [p for p in parsed.path.split("/") if p]
        body = self._read_json()
        if body is None:
            return self._send_json(400, err_body("bad_json", "request body is not valid JSON"))
        if not isinstance(body, dict):
            return self._send_json(400, err_body("bad_json", "request body must be a JSON object"))

        if parts == ["api", "v1", "devices", "pair"]:
            return self._pair(body)

        if len(parts) >= 4 and parts[:2] == ["api", "v1"] and parts[2] == "devices":
            device_id = parts[3]
            rest = parts[4:]
            if rest == ["auth", "refresh"]:
                return self._refresh(device_id, body)
            if rest == ["auth", "revoke"]:
                return self._revoke(device_id)
            if rest == ["config"]:
                return self._post_config(device_id, body)
            if rest == ["capabilities"]:
                return self._post_capabilities(device_id, body)
            if rest == ["status"]:
                return self._post_status(device_id, body)
            if rest == ["voice", "sessions"]:
                return self._create_voice_session(device_id, body)
            if len(rest) == 4 and rest[0] == "voice" and rest[1] == "sessions" and rest[3] == "transcribe":
                return self._transcribe(device_id, rest[2], body)
            if rest == ["tasks"]:
                return self._create_task(device_id, body)
            if rest == ["notifications"]:
                return self._create_notification(device_id, body)
            if len(rest) == 3 and rest[0] == "notifications" and rest[2] == "ack":
                return self._ack_notification(device_id, rest[1])
            if rest == ["approvals"]:
                return self._create_approval(device_id, body)
            if len(rest) == 3 and rest[0] == "approvals" and rest[2] == "decision":
                return self._decide_approval(device_id, rest[1], body)
        self._send_json(404, err_body("not_found", f"no route POST {self.path}"))

    # -- endpoints -------------------------------------------------------
    def _pair(self, body):
        code = str(body.get("pairing_code", ""))
        if code not in pairing_codes():
            return self._send_json(401, err_body("invalid_pairing_code",
                                                 "pairing code not recognised (mock)"))
        device_id = "dev-" + secrets.token_hex(4)
        name = str(body.get("device_name") or "FlowBot")
        with STORE.lock:
            STORE.devices[device_id] = {
                "device_id": device_id, "name": name, "paired_at": now_iso(),
                "status": None,
                "agent": {"agent_id": "flowbot-primary",
                          "agent_name": "FlowBot primary agent"},
            }
        access, refresh = STORE.new_tokens(device_id)
        self._send_json(201, {
            "device_id": device_id, "access_token": access,
            "refresh_token": refresh, "token_type": "Bearer",
            "protocol": PROTOCOL_VERSION,
            "ws_url": "/ws",
        })

    def _refresh(self, device_id, body):
        refresh = str(body.get("refresh_token", ""))
        with STORE.lock:
            owner = STORE.refresh_tokens.get(refresh)
        if owner != device_id:
            return self._send_json(401, err_body("unauthorized", "invalid refresh token"))
        # Rotate BOTH tokens: the presented refresh token is single-use.
        access = "mock-access-" + secrets.token_urlsafe(18)
        new_refresh = "mock-refresh-" + secrets.token_urlsafe(18)
        with STORE.lock:
            STORE.refresh_tokens.pop(refresh, None)
            STORE.access_tokens[access] = device_id
            STORE.refresh_tokens[new_refresh] = device_id
        self._send_json(200, {"device_id": device_id, "access_token": access,
                              "refresh_token": new_refresh,
                              "token_type": "Bearer"})

    def _get_status(self, device_id):
        if not self._require_device(device_id):
            return
        with STORE.lock:
            dev = STORE.devices.get(device_id)
            status = dict(dev["status"]) if dev and dev["status"] else None
        if status is None:
            return self._send_json(404, err_body("no_status", "device has not posted status"))
        self._send_json(200, status)

    def _post_status(self, device_id, body):
        if not self._require_device(device_id):
            return
        status = {
            "device_id": device_id,
            "state": body.get("state"),
            "battery_percent": body.get("battery_percent"),
            "firmware_version": body.get("firmware_version"),
            "updated_at": now_iso(),
        }
        with STORE.lock:
            if device_id in STORE.devices:
                STORE.devices[device_id]["status"] = status
        self._send_json(200, {"accepted": True, "status": status})

    def _get_agent(self, device_id):
        if not self._require_device(device_id):
            return
        with STORE.lock:
            dev = STORE.devices.get(device_id)
            agent = dict(dev["agent"]) if dev else None
        if agent is None:
            return self._send_json(404, err_body("not_found", "unknown device"))
        self._send_json(200, {"device_id": device_id, **agent})

    def _revoke(self, device_id):
        if not self._require_device(device_id):
            return
        STORE.revoke_device(device_id)
        self._send_json(200, {"device_id": device_id, "revoked": True})

    def _get_config(self, device_id):
        if not self._require_device(device_id):
            return
        with STORE.lock:
            dev = STORE.devices.get(device_id)
            cfg = dict(dev.get("config") or {}) if dev else None
        if cfg is None:
            return self._send_json(404, err_body("not_found", "unknown device"))
        self._send_json(200, {"device_id": device_id, **cfg})

    def _post_config(self, device_id, body):
        # Device-reported config snapshot (name/avatar/voice prefs). The
        # server stays authoritative for agent assignment (see _get_agent);
        # this endpoint only records what the device reports.
        if not self._require_device(device_id):
            return
        allowed = {"name", "eye_color", "voice", "agent_id"}
        cfg = {k: body[k] for k in allowed if k in body}
        with STORE.lock:
            dev = STORE.devices.get(device_id)
            if dev is None:
                return self._send_json(404, err_body("not_found", "unknown device"))
            dev.setdefault("config", {}).update(cfg)
            out = dict(dev["config"])
        self._send_json(200, {"device_id": device_id, **out})

    def _post_capabilities(self, device_id, body):
        if not self._require_device(device_id):
            return
        caps = body.get("capabilities")
        if not isinstance(caps, dict):
            return self._send_json(400, err_body("bad_capabilities",
                                                 "body.capabilities must be an object"))
        with STORE.lock:
            dev = STORE.devices.get(device_id)
            if dev is None:
                return self._send_json(404, err_body("not_found", "unknown device"))
            dev["capabilities"] = caps
        self._send_json(200, {"device_id": device_id, "capabilities": caps,
                              "protocol": PROTOCOL_VERSION})

    def _get_capabilities(self, device_id):
        if not self._require_device(device_id):
            return
        with STORE.lock:
            dev = STORE.devices.get(device_id)
            caps = dict(dev.get("capabilities") or {}) if dev else None
        if caps is None:
            return self._send_json(404, err_body("not_found", "unknown device"))
        self._send_json(200, {"device_id": device_id, "capabilities": caps,
                              "protocol": PROTOCOL_VERSION})

    def _create_voice_session(self, device_id, body):
        if not self._require_device(device_id):
            return
        sid = "voc-" + uuid.uuid4().hex[:12]
        with STORE.lock:
            STORE.sessions[sid] = {"device_id": device_id,
                                   "language": body.get("language", "en"),
                                   "created_at": now_iso()}
        self._send_json(201, {"session_id": sid, "device_id": device_id,
                              "language": body.get("language", "en"),
                              "protocol": PROTOCOL_VERSION,
                              "ws_url": "/ws"})

    def _transcribe(self, device_id, session_id, body):
        if not self._require_device(device_id):
            return
        with STORE.lock:
            sess = STORE.sessions.get(session_id)
        if not sess or sess["device_id"] != device_id:
            return self._send_json(404, err_body("not_found", "unknown voice session"))
        # Mock ASR: the simulator sends recognised text; a real backend
        # would decode audio_b64 here instead.
        text = str(body.get("text", ""))
        self._send_json(200, {"session_id": session_id, "transcript": text,
                              "language": body.get("language", sess["language"]),
                              "confidence": 0.99, "mock": True})

    def _create_task(self, device_id, body):
        if not self._require_device(device_id):
            return
        tid = "tsk-" + uuid.uuid4().hex[:12]
        with STORE.lock:
            STORE.tasks[tid] = {"task_id": tid, "device_id": device_id,
                                "prompt": str(body.get("prompt", "")),
                                "status": "queued", "polls": 0,
                                "created_at": now_iso()}
        self._send_json(201, {"task_id": tid, "status": "queued"})

    def _get_task(self, device_id, task_id):
        if not self._require_device(device_id):
            return
        with STORE.lock:
            task = STORE.tasks.get(task_id)
            if not task or task["device_id"] != device_id:
                return self._send_json(404, err_body("not_found", "unknown task"))
            task["polls"] += 1
            if task["polls"] == 1:
                task["status"] = "running"
            elif task["polls"] >= 2:
                task["status"] = "completed"
            out = {"task_id": task_id, "status": task["status"],
                   "prompt": task["prompt"]}
            if task["status"] == "completed":
                out["result"] = {
                    "speak": "Done — mock task completed.",
                    "suggested_state": "success",
                }
        self._send_json(200, out)

    def _create_notification(self, device_id, body):
        if not self._require_device(device_id):
            return
        nid = "ntf-" + uuid.uuid4().hex[:12]
        note = {"notification_id": nid, "device_id": device_id,
                "title": str(body.get("title", "")), "body": str(body.get("body", "")),
                "priority": body.get("priority", "normal"),
                "status": "pending", "created_at": now_iso()}
        with STORE.lock:
            STORE.notifications[nid] = note
        STORE.ws_send(device_id, {"v": PROTOCOL_VERSION, "type": "notification",
                                  "notification": note})
        self._send_json(201, note)

    def _list_notifications(self, device_id):
        if not self._require_device(device_id):
            return
        with STORE.lock:
            items = [dict(n) for n in STORE.notifications.values()
                     if n["device_id"] == device_id]
        self._send_json(200, {"notifications": items})

    def _ack_notification(self, device_id, notif_id):
        if not self._require_device(device_id):
            return
        with STORE.lock:
            note = STORE.notifications.get(notif_id)
            if not note or note["device_id"] != device_id:
                return self._send_json(404, err_body("not_found", "unknown notification"))
            note["status"] = "acknowledged"
        self._send_json(200, dict(note))

    def _create_approval(self, device_id, body):
        if not self._require_device(device_id):
            return
        aid = "apr-" + uuid.uuid4().hex[:12]
        approval = {"approval_id": aid, "device_id": device_id,
                    "action": str(body.get("action", "")),
                    "summary": str(body.get("summary", "")),
                    "risk": body.get("risk", "low"),
                    "status": "pending", "created_at": now_iso()}
        with STORE.lock:
            STORE.approvals[aid] = approval
        # Push to a connected device so it can show the approval face/UI.
        STORE.ws_send(device_id, {"v": PROTOCOL_VERSION, "type": "approval.request",
                                  "approval": approval})
        self._send_json(201, approval)

    def _get_approval(self, device_id, approval_id):
        if not self._require_device(device_id):
            return
        with STORE.lock:
            ap = STORE.approvals.get(approval_id)
            if not ap or ap["device_id"] != device_id:
                return self._send_json(404, err_body("not_found", "unknown approval"))
            out = dict(ap)
        self._send_json(200, out)

    def _decide_approval(self, device_id, approval_id, body):
        # NOTE (mock simplification): a real deployment must take this
        # decision from the authenticated owner on the FlowSynt platform,
        # never from the device token alone. See docs/API.md.
        if not self._require_device(device_id):
            return
        decision = str(body.get("decision", ""))
        if decision not in ("approve", "deny"):
            return self._send_json(400, err_body("bad_decision",
                                                 "decision must be approve|deny"))
        with STORE.lock:
            ap = STORE.approvals.get(approval_id)
            if not ap or ap["device_id"] != device_id:
                return self._send_json(404, err_body("not_found", "unknown approval"))
            if ap["status"] != "pending":
                return self._send_json(409, err_body("already_decided",
                                                     "approval already decided"))
            ap["status"] = "approved" if decision == "approve" else "denied"
            ap["decided_at"] = now_iso()
            out = dict(ap)
        STORE.ws_send(device_id, {"v": PROTOCOL_VERSION, "type": "approval.decided",
                                  "approval": out})
        self._send_json(200, out)

    # -- WebSocket ---------------------------------------------------------
    def _handle_ws(self, query):
        # Bearer header ONLY. Credentials in URL query strings leak into
        # logs/proxies/history, so ?token= is deliberately not accepted
        # (rejected even if present alongside a valid header is fine --
        # the header alone decides). See schemas/protocol-v1.schema.json.
        token = None
        auth = self.headers.get("Authorization", "")
        if auth.startswith("Bearer "):
            token = auth[7:].strip()
        device_id = STORE.device_for_token(token)
        key = self.headers.get("Sec-WebSocket-Key")
        if not device_id or not key:
            return self._send_json(401, err_body("unauthorized",
                                                 "valid token and WS handshake required"))
        accept = ws_accept_key(key)
        response = (
            "HTTP/1.1 101 Switching Protocols\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            f"Sec-WebSocket-Accept: {accept}\r\n"
            f"X-FlowBot-Protocol: {PROTOCOL_VERSION}\r\n"
            "\r\n"
        )
        self.close_connection = True
        sock = self.connection
        send_lock = threading.Lock()
        with STORE.lock:
            STORE.ws_by_device[device_id] = (sock, send_lock)

        def send(obj):
            with send_lock:
                ws_send_frame(sock, 0x1, json.dumps(obj).encode())

        try:
            sock.sendall(response.encode())
            send({"v": PROTOCOL_VERSION, "type": "hello_ack",
                  "device_id": device_id, "protocol": PROTOCOL_VERSION})
            audio_frames = {}
            while True:
                opcode, payload = ws_read_frame(sock)
                if opcode == 0x8:   # close
                    break
                if opcode == 0x9:   # ping -> pong
                    with send_lock:
                        ws_send_frame(sock, 0xA, payload)
                    continue
                if opcode != 0x1:
                    continue
                try:
                    msg = json.loads(payload.decode())
                except (ValueError, UnicodeDecodeError):
                    send({"v": PROTOCOL_VERSION, "type": "error",
                          "code": "bad_json"})
                    continue
                if not isinstance(msg, dict):
                    send({"v": PROTOCOL_VERSION, "type": "error",
                          "code": "bad_json"})
                    continue
                mtype = msg.get("type")
                sid = msg.get("session_id", "")
                if mtype == "ping":
                    send({"v": PROTOCOL_VERSION, "type": "pong"})
                elif mtype == "voice.start":
                    audio_frames[sid] = 0
                    send({"v": PROTOCOL_VERSION, "type": "voice.ready",
                          "session_id": sid})
                elif mtype == "voice.audio":
                    audio_frames[sid] = audio_frames.get(sid, 0) + 1
                elif mtype == "voice.end":
                    frames = audio_frames.get(sid, 0)
                    text = ("hello FlowBot, this is a mock transcript"
                            if frames else "")
                    send({"v": PROTOCOL_VERSION, "type": "voice.transcript",
                          "session_id": sid, "text": text, "mock": True})
                    send({"v": PROTOCOL_VERSION, "type": "agent.state",
                          "state": "thinking"})
                    time.sleep(0.3)
                    send({"v": PROTOCOL_VERSION, "type": "agent.state",
                          "state": "speaking",
                          "text": "Mock reply: I heard you."})
                    time.sleep(0.3)
                    send({"v": PROTOCOL_VERSION, "type": "agent.state",
                          "state": "success"})
                    time.sleep(0.2)
                    send({"v": PROTOCOL_VERSION, "type": "agent.state",
                          "state": "idle"})
                elif mtype == "approval.decision":
                    # Device relays the owner's tap; the platform (mock:
                    # HTTP endpoint) is the source of truth for decisions.
                    send({"v": PROTOCOL_VERSION, "type": "approval.decision_received",
                          "approval_id": msg.get("approval_id"),
                          "decision": msg.get("decision")})
                else:
                    send({"v": PROTOCOL_VERSION, "type": "error",
                          "code": "unknown_type", "got": mtype})
        except (ConnectionError, OSError):
            pass
        finally:
            with STORE.lock:
                current = STORE.ws_by_device.get(device_id)
                if current and current[0] is sock:
                    STORE.ws_by_device.pop(device_id, None)
            try:
                sock.close()
            except OSError:
                pass


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8765)
    args = parser.parse_args()

    server = ThreadingHTTPServer((args.host, args.port), Handler)
    server.daemon_threads = True
    host, port = server.server_address[:2]
    print(f"flowbot-mock listening on http://{host}:{port} "
          f"(protocol v{PROTOCOL_VERSION}, pairing codes: "
          f"{','.join(sorted(pairing_codes()))})", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        server.shutdown()


if __name__ == "__main__":
    main()
