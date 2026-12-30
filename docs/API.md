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
{"code": "WDJB-MJHT", "board": "ES3C28P", "firmware": "0.2.0"}
```

| Answer | Meaning | What the device does |
|---|---|---|
| 201 `{"device_id", "key", "name"}` | Paired. The key is given this once | Saves the key, forgets the code, connects |
| 400, 404 `{"error"}` | Incomplete, or the code is wrong, used or expired | Asks for a new code |
| 429 `{"error"}` | Too many wrong codes, or too many requests | Waits, then asks for a new code |
| Anything else, or no answer | FlowSynt could not be reached | Tries again, waiting longer each time |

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
| `agent.state` | `state`, `text` | Next, and each time it changes |
| `notification` | `id`, `kind` (`finished`, `partial`, `failed`), `text` | When a task ends, after the `agent.state` that says so. The device shows it until the next state or a touch |
| `button.result` | `id` of the press, `result` (below) | After a press |
| `error` | `code` (`bad_message`, `unknown_type`, `unsupported_version`) | After a message it did not take. The connection stays open |

| `state` | `text` | The FlowBot |
|---|---|---|
| `thinking` | Working | works on a task |
| `approval` | Waiting for you | waits for the owner's decision or answer |
| `idle` | Paused, Stopped or Ready | does nothing |

The texts never name a task, a file or a person: anyone in the room can read the
screen. A device that was away gets the state as it is now, not the notices it missed.

| `result` | What it means |
|---|---|
| `started` | The press started a task, now or when it was sent before |
| `busy` | A task is under way, also while it waits for the owner or is paused |
| `stopped` | The owner stopped the FlowBot |
| `wait` | Less than 30 seconds since the button last started a task |
| `limit` | A limit is reached, such as the number of starts a day |
| `no_task` | The owner has written no task for the button |
| `failed` | FlowSynt could not start it |

### From the device

| `type` | Fields | When |
|---|---|---|
| `hello` | `board`, `firmware`, `battery` (percent, or null) | Once connected |
| `button` | `id`: new for each press, the same when it is sent again | The owner's button. FlowSynt starts the task that the owner wrote for it |

**Send a press again only when no answer came**, with the same `id`. For 48 hours FlowSynt
remembers a press that started a task, and answers `started` without starting another. It
does not remember any other: every other `result` is an answer, and the same press sent
again after it may start a task. A new touch is a new press.

A message is at most 1,024 bytes. `board` and `firmware` have 1 to 40 characters of
printable ASCII, also when pairing.

## What a device never does

- **It never approves.** It shows that the FlowBot waits. The owner decides on the
  website, in Telegram or in Slack: anyone can touch a device.
- **It never says what the FlowBot should do.** The button's task is written in FlowSynt.
- **It never holds a FlowSynt sign-in, or a key of a model provider.** Its own key
  only shows the state and presses the button, until the owner removes the device.

## Later, not in v1

Voice, and commands from the FlowBot to the device.
