#!/usr/bin/env python3
"""The messages of protocol v1: the examples against the schema, and the stand-in server against both (stdlib only)."""
import json
import os
import re
import struct
import sys

from device_peer import CONNECT, ROOT, Server, Socket, check, finish

SCHEMA = json.load(open(os.path.join(ROOT, "schemas", "protocol-v1.schema.json"), encoding="utf-8"))
EXAMPLES = json.load(open(os.path.join(ROOT, "schemas", "examples-v1.json"), encoding="utf-8"))
TYPES = {"object": dict, "string": str, "null": type(None)}
KNOWN = {"description", "type", "const", "enum", "pattern", "minLength", "maxLength", "minimum", "maximum", "required", "properties", "oneOf", "$ref"}


def fits(value, schema):
    """Whether the value fits, for the part of JSON Schema that our file uses."""
    unknown = set(schema) - KNOWN
    assert not unknown, f"the validator does not know {unknown}"
    if "$ref" in schema:
        return fits(value, SCHEMA["$defs"][schema["$ref"].removeprefix("#/$defs/")])
    if "oneOf" in schema:
        return sum(fits(value, one) for one in schema["oneOf"]) == 1
    if "type" in schema:
        names = schema["type"] if isinstance(schema["type"], list) else [schema["type"]]
        if not any(type(value) is int if name == "integer" else isinstance(value, TYPES[name]) for name in names):
            return False
    if "const" in schema and (value != schema["const"] or type(value) is not type(schema["const"])):
        return False
    if "enum" in schema and value not in schema["enum"]:
        return False
    if isinstance(value, str):
        return schema.get("minLength", 0) <= len(value) <= schema.get("maxLength", len(value)) \
            and ("pattern" not in schema or re.search(schema["pattern"], value) is not None)
    if type(value) is int:
        return schema.get("minimum", value) <= value <= schema.get("maximum", value)
    if isinstance(value, dict):
        return all(name in value for name in schema.get("required", [])) \
            and all(fits(value[name], one) for name, one in schema.get("properties", {}).items() if name in value)
    return True


def named(name):
    return SCHEMA["$defs"][name]


def types_of(name):
    return {one["properties"]["type"]["const"] for one in named(name)["oneOf"]}


def examples():
    for name in ("pairRequest", "pairResponse", "fromFlowSynt", "fromDevice"):
        for value in EXAMPLES[name]["valid"]:
            check(fits(value, named(name)), f"{name} takes {json.dumps(value)}")
        for value in EXAMPLES[name]["invalid"]:
            value = value["send"] if name == "fromDevice" else value
            check(not fits(value, named(name)), f"{name} refuses {json.dumps(value)}")
    for value in EXAMPLES["voiceResponse"]["valid"]:
        check(fits(value, named("voiceResponse")), f"voiceResponse takes {json.dumps(value)}")
    for name in ("fromFlowSynt", "fromDevice"):
        shown = {value["type"] for value in EXAMPLES[name]["valid"]}
        check(shown == types_of(name), f"every message of {name} has an example")


def pairing(server):
    for value in EXAMPLES["pairRequest"]["invalid"]:
        status, answer = server.request("POST", "/api/devices/pair", value)
        check(status == 400 and fits(answer, named("refusal")), f"pairing refuses {json.dumps(value)}")
    status, answer = server.pair(code=" wdjb-mjht ")
    check(status == 201 and fits(answer, named("pairResponse")), "a code works in small letters, with a dash")
    status, refused = server.pair()
    check(status == 404 and fits(refused, named("refusal")), "a code works once")
    return answer


def messages(server, device):
    connection = Socket(server.port, device["key"])
    check(connection.status == 101, "the key opens a connection")
    hello, state = connection.opened()
    check(fits(hello, named("fromFlowSynt")) and hello["device_id"] == device["device_id"], "hello_ack comes first and names the device")
    check(connection.voice == {"v": 1, "type": "voice", "max_seconds": 0}, "then whether one may speak")
    check(state == {"v": 1, "type": "agent.state", "state": "idle", "text": "Ready"}, "the state as it is now comes next")

    for value in EXAMPLES["fromDevice"]["invalid"]:
        connection.send(value["send"])
        check(connection.message() == {"v": 1, "type": "error", "code": value["code"]}, f"{value['code']} for {json.dumps(value['send'])}")

    server.request("POST", "/mock/state", {"state": "approval", "text": "Waiting for you"})
    state = connection.message()
    check(fits(state, named("fromFlowSynt")) and state["state"] == "approval", "a change of state is told")
    server.request("POST", "/mock/state", {"state": "approval", "text": "Waiting for you"})
    server.request("POST", "/mock/state", {"state": "idle", "text": "Ready"})
    check(connection.message()["state"] == "idle", "the same state is not told twice")

    connection.send({"v": 1, "type": "button", "id": "press-0"})
    check(connection.message() == {"v": 1, "type": "error", "code": "unknown_type"}, "the button is gone: it is an unknown type now")
    server.request("POST", "/mock/notify", {"kind": "failed", "text": "Failed"})
    check(connection.message()["type"] == "notification", "a result is told")
    return connection


def recording(size):
    return b"RIFF" + struct.pack("<I", size + 36) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, 16000, 32000, 2, 16) \
        + b"data" + struct.pack("<I", size) + bytes(size)


def speaking(server, device, connection):
    def say(body=recording(3200), key=device["key"], **changes):
        headers = {"Authorization": f"Bearer {key}", "Content-Type": "audio/wav", "X-Recording-Age-Ms": "1200", **changes}
        return server.request("POST", "/api/devices/voice", body, {name: value for name, value in headers.items() if value})

    bad = (400, {"result": "bad_recording"})
    check(say() == (403, {"result": "off"}), "speaking is off until the owner switches it on")
    server.request("POST", "/mock/voice", {"max_seconds": 2})
    check(connection.message() == {"v": 1, "type": "voice", "max_seconds": 2}, "a change is told on the open connection")
    check(say() == (200, {"result": "sent"}) and server.flowsynt.recordings == [(3244, 1200)], "a recording is taken")
    check(say(recording(64000))[0] == 200, "as long as allowed")
    check(say(recording(64002)) == bad, "but no longer")
    check(say(**{"X-Recording-Age-Ms": None}) == bad and say(**{"X-Recording-Age-Ms": "-1"}) == bad, "not without its age")
    check(say(recording(3200)[:-2]) == bad and say(b"RIFF") == bad, "nor with a header that is not true")
    check(say(key="wrong")[0] == 401, "nor from a device that is not paired")
    for value in EXAMPLES["voiceResponse"]["valid"]:
        server.request("POST", "/mock/answer", value)
        check(say() == (value["status"], value["body"]), f"the stand-in can answer {json.dumps(value)}")


def lifetime(server, device, connection):
    for headers in ({}, {"key": "wrong"}, {"key": device["key"] + "x"}):
        refused = Socket(server.port, **headers)
        check(refused.status == 401, f"401 for {headers or 'no key'}")
    check(Socket(server.port, path=f"{CONNECT}?key={device['key']}").status == 401, "a key in the address does not count")
    check(server.request("GET", CONNECT)[0] == 426, "a plain request is told to open a WebSocket")

    newer = Socket(server.port, device["key"])
    newer.opened()
    check(connection.close_code() == 4409, "a new connection closes the one before, which is not a removal")
    server.request("POST", "/mock/drop")
    check(newer.close_code() is None, "a broken connection has no close code")
    again = Socket(server.port, device["key"])
    check(again.status == 101, "the key still works after it")
    again.opened()

    check(server.pair(key=device["key"])[0] == 404, "a used code is refused, whatever key comes with it")
    check(server.flowsynt.owns(f"Bearer {device['key']}"), "and the key it came with still works")
    replacing = server.pair(key=device["key"], code=server.flowsynt.new_code())[1]
    check(server.flowsynt.moved[-1], "a device that pairs again says which one it was")
    check(again.close_code() == 4401, "pairing again removes the device before")
    check(Socket(server.port, device["key"]).status == 401, "and ends its key")
    last = Socket(server.port, replacing["key"])
    last.opened()
    server.request("POST", "/mock/remove")
    check(last.close_code() == 4401, "removing closes the connection with 4401")
    check(Socket(server.port, replacing["key"]).status == 401, "and ends the key")
    check(server.pair(key=replacing["key"], code=server.flowsynt.new_code())[0] == 201, "an ended key does not stand in the way of a good code")


def attempts(server):
    server.flowsynt.attempts.clear()
    answers = [server.pair(code="BBBB-BBBB")[0] for _ in range(6)]
    check(answers == [404] * 5 + [429], "five wrong codes, then no more")
    check(server.pair(code=server.flowsynt.new_code())[0] == 429, "not even a good one")


def main():
    examples()
    with Server() as server:
        device = pairing(server)
        connection = messages(server, device)
        speaking(server, device, connection)
        lifetime(server, device, connection)
        attempts(server)
    return finish("protocol_contract")


if __name__ == "__main__":
    sys.exit(main())
