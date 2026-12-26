# FlowBot <-> FlowSynt API contract — protocol v1 (proposed)

Status: **proposed contract**, implemented by the mock backend
(`tools/mock_backend.py`) and the simulator/firmware message names
(`include/flowbot/protocol.h`). It does **not** assume any existing
FlowSynt endpoints; the real service must adopt or adapt these.

- Version field: every WebSocket message carries `"v": 1`.
- Errors (HTTP): `{"error": {"code": "<snake_case>", "message": "<text>"}}` with a matching HTTP status.
- Auth: device pairing exchanges a one-time pairing code for `device_id` + access/refresh tokens; then `Authorization: Bearer <access_token>` (WebSocket also accepts `?token=`). Tokens are runtime-provisioned secrets — never commit them.

## HTTP (mock base: `http://127.0.0.1:8765`)

| Method & path | Purpose | Notes |
|---|---|---|
| `GET /health` | Liveness | No auth |
| `POST /api/v1/devices/pair` | Pair with `{pairing_code, device_name}` | Mock default code `246810` (override: `FLOWBOT_MOCK_PAIRING_CODES`) → `{device_id, access_token, refresh_token, …}`; bad code → 401 `invalid_pairing_code` |
| `POST /api/v1/devices/{id}/auth/refresh` | Exchange refresh token | Body `{refresh_token}` → new token pair |
| `POST /api/v1/devices/{id}/status` | Device posts status/health | Auth as device |
| `GET /api/v1/devices/{id}/status` | Read device status | |
| `GET /api/v1/devices/{id}/agent` | Assigned agent status | 404 `not_found` if unknown device |
| `POST /api/v1/devices/{id}/voice/sessions` | Create voice session | `{language?, …}` → `{session_id, …}` |
| `POST /api/v1/devices/{id}/voice/sessions/{sid}/transcribe` | Mock ASR | Body `{text, language?}` → `{session_id, transcript, language, confidence: 0.99, mock: true}`. Real backend decodes the streamed audio instead. |
| `POST /api/v1/devices/{id}/tasks` / `GET …/tasks/{task_id}` | Agent tasks | |
| `POST /api/v1/devices/{id}/notifications` / `GET …/notifications` | Notifications create/list | |
| `POST /api/v1/devices/{id}/notifications/{nid}/ack` | Acknowledge | |
| `POST /api/v1/devices/{id}/approvals` | Create approval request | Preserves FlowSynt permission/approval semantics — device only presents/decides, never bypasses |
| `GET /api/v1/devices/{id}/approvals/{aid}` | Read approval | |
| `POST /api/v1/devices/{id}/approvals/{aid}/decision` | Decide `{decision: "approve"|"denied"}` | → 200 approval (`status: approved|denied`, `decided_at`); re-decide → **409** |

Unknown route → 404 `{"error":{"code":"not_found",…}}`; malformed JSON body → 400 `bad_json`.

## WebSocket (`GET /ws`, Bearer or `?token=`)

Container: `{"v": 1, "type": "<type>", …}`. Names are defined once in
`include/flowbot/protocol.h` (`FB_MSG_*`) so firmware, simulator and
backend cannot drift.

Device → server: `ping`, `voice.start`, `voice.audio`, `voice.end`, `approval.decision`

Server → device: `hello_ack`, `pong`, `voice.ready`, `voice.transcript`, `agent.state` (carries a state name parseable by `fb_agent_state_from_name`), `notification`, `approval.request`, `approval.decided`, `approval.decision_received`, `error`

## Client mapping

- `agent.state` / voice lifecycle → `fb_state_t` face states (`idle`, `listening`, `thinking`, `speaking`, `approval`, `success`, `error`)
- `approval.request` → `approval` face + on-screen Approve/Deny (touch); decision goes back as `approval.decision` (WS) or the HTTP decision endpoint
- Notifications/tasks/status are data-only; they must never block the animation loop

## Open items for real FlowSynt

1. Real base URL(s) + `wss://` endpoint; TLS/cert strategy on ESP32-S3.
2. Whether pairing is code-based as mocked, and token lifetimes/rotation.
3. Audio format for real streaming (PCM vs Opus), sample rate, chunking, and interruption/VAD semantics.
4. Wake-word expectation for first hardware slice (push-to-talk assumed until decided).
