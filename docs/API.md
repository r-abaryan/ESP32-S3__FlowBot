# Device messages, protocol v1

What a FlowBot device and FlowSynt say to each other. The exact shapes are in
`schemas/protocol-v1.schema.json`, and `schemas/examples-v1.json` holds examples
that the tests on both sides read. `tools/mock_backend.py` is a stand-in for FlowSynt.

Two addresses: one to pair, one to stay connected. Both are HTTPS on the real
service. The stand-in speaks plain HTTP and WebSocket on this computer only.

## Pair: `POST /api/devices/pair`

The owner presses "Add device" in FlowSynt and gets a code such as `WDJB-MJHT`.
They type it on the device's Wi-Fi page. The device sends it once it is online:

```json
{"code": "WDJB-MJHT", "board": "ES3C28P (ESP32-S3)", "firmware": "0.2.0"}
```

| Answer | Meaning | What the device does |
|---|---|---|
| 201 `{"device_id", "key", "name"}` | Paired. The key is given this once | Saves the key, forgets the code, connects |
| 400, 404 `{"error"}` | Incomplete, or the code is wrong, used or expired | Asks for a new code |
| 429 `{"error"}` | Too many wrong codes, or too many requests | Waits, then asks for a new code |
| Anything else, or no answer | FlowSynt could not be reached | Tries again, waiting longer each time |

**A device that is already paired** sends its present key along, in the header
`Authorization: Bearer <key>` as for connecting, and never in the body. FlowSynt
then knows which device moves, and ends its old key. A device without a key sends
no such header.

- Only the code decides. A key that is old, unknown or already removed is ignored,
  and never the reason for a refusal.
- The old key ends once the new pairing has worked. A refused code changes nothing:
  the device connects again with the key it had.
- The device ends its old connection before it pairs, so that the 4401 for the old
  key cannot reach the new one. It keeps the old key until the new one has arrived.
- If the answer is lost, the old key may have ended already. The device then gets a
  401, says that it was removed, and asks for a new code.
- The device follows no redirect with its key.

FlowSynt ignores the header until its own update is released.

Capitals, spaces and the dash in a code do not matter. It works once and for 15
minutes. If the answer is lost the code is used up: the owner makes a new one, and
pairing again replaces the device.

## Connect: WebSocket `/api/devices/connect`

The key goes in the header `Authorization: Bearer <key>`, never in the address:
addresses end up in logs.

| What happens | Meaning | What the device does |
|---|---|---|
| 401, or closed with 4401 | The owner removed the device | Deletes the key and asks to be paired |
| Closed with 4409 | Another connection took over. This device may still be paired | Nothing, if it opened that one. Otherwise tries again |
| 429 | More than 21 connections in a minute with one key, or 100 from one address. A working device makes at most 12 | Keeps the key and tries again, waiting longer each time |
| Closed with 1008 or 1009 | More than 60 messages in a minute, over all its connections, or one that was too long | Keeps the key and tries again, waiting longer each time |
| Anything else | The network, or an update of FlowSynt | Keeps the key and tries again, waiting longer each time |

The device sends the WebSocket's own ping. A connection whose pings are not
answered is dead: close it and connect again. There is no ping message.

Every message is a text frame with one JSON object, with `"v": 1` and a `type`.
**Ignore fields and types you do not know**, so either side can add some without
breaking the other.

### From FlowSynt

| `type` | Fields | When |
|---|---|---|
| `hello_ack` | `device_id`, `name` (the FlowBot's) | First, once connected |
| `voice` | `max_seconds`: how long the owner may speak into the device, at most 60. 0: speaking is off | Next, and when the owner changes it. The latest one counts, and only for this connection |
| `agent.state` | `state`, `text` | Next, and each time it changes |
| `notification` | `id`, `kind` (`finished`, `partial`, `failed`), `text` | When a task ends, after the `agent.state` that says so. The device shows it until the next state or a touch; `finished` for eight seconds at most |
| `error` | `code` (`bad_message`, `unknown_type`, `unsupported_version`) | After a message it did not take. The connection stays open |

| `state` | `text` | The FlowBot |
|---|---|---|
| `thinking` | Working | works on a task |
| `approval` | Waiting for you | waits for the owner's decision or answer |
| `idle` | Paused, Stopped or Ready | does nothing |

The texts never name a task, a file or a person: anyone in the room can read the
screen. A device that was away gets the state as it is now, not the notices it missed.

### From the device

| `type` | Fields | When |
|---|---|---|
| `hello` | `board`, `firmware`, `battery` (percent, or null) | Once connected |

`hello_ack` names the device it answers: a device that gets another's name,
or no answer within 10 seconds, closes the connection and reconnects with
its usual growing waits.

A message is at most 1,024 bytes. `board` and `firmware` have 1 to 40 characters of
printable ASCII, also when pairing.

## Speak: `POST /api/devices/voice`

The device shows its microphone button only after a `voice` message with `max_seconds`
above 0. When that gets less during a recording, the recording gets no longer than that.
Each recording is sent once, one at a time. FlowSynt takes at most 10 a minute.

| Header | |
|---|---|
| `Authorization` | `Bearer <key>` |
| `Content-Type` | `audio/wav`: 16 kHz, mono, 16 bit, with a header of exactly 44 bytes |
| `Content-Length` | At most 44 + `max_seconds` x 32,000. No chunked upload |
| `X-Recording-Age-Ms` | Whole milliseconds since the recording began, taken when the connection is open, right before the headers are sent |

FlowSynt writes the words down and gives them to the FlowBot. The device gets no text back:

| Answer | The device says |
|---|---|
| 200 `{"result": "sent"}` | Nothing: the FlowBot's state shows it |
| 200 `{"result": "not_started"}` | Look in FlowSynt |
| 200 `{"result": "nothing_heard"}` | I heard nothing |
| 400 `{"result": "bad_recording"}`, or 413 | That did not work |
| 401 `{"error"}` | Removed. It deletes the key, if that is still its key |
| 403 `{"result": "off"}` | Speaking is off in FlowSynt |
| 409 `{"result": "busy"}` | Still writing down the last one |
| 409 `{"result": "stopped"}` | The FlowBot is stopped |
| 429 `{"result": "limit"}` | Limit reached, try later |
| 502 or 503 `{"result": "failed"}`, and any other answer | That did not work. Look in FlowSynt |
| No answer within 125 seconds | Look in FlowSynt |
| No connection | Not sent. Try again |

- Only a 401 ends the key.
- The answer can come before everything is sent. The device then stops sending.
- A recording is never sent again by itself, never saved, and erased after the answer.

## What a device never does

- **It never approves.** It shows that the FlowBot waits. The owner decides on the
  website, in Telegram or in Slack: anyone can touch a device.
- **It never says by itself what the FlowBot should do.** It only passes on what someone says
  while they hold or have locked its microphone button, and only while the owner allows it.
- **It never holds a FlowSynt sign-in, or a key of a model provider.** Its own key
  only shows the state and hands in recordings, until the owner removes the device.

## Later, not in v1

Answers read aloud, and commands from the FlowBot to the device.
