#!/usr/bin/env python3
"""The messages of protocol v1: the examples against the schema, and the stand-in server against both (stdlib only)."""
import json
import os
import re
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
    check(state == {"v": 1, "type": "agent.state", "state": "idle", "text": "Ready"}, "the state as it is now comes next")

    for value in EXAMPLES["fromDevice"]["invalid"]:
        connection.send(value["send"])
        check(connection.message() == {"v": 1, "type": "error", "code": value["code"]}, f"{value['code']} for {json.dumps(value['send'])}")

    server.request("POST", "/mock/state", {"state": "approval", "text": "Waiting for you"})
    state = connection.message()
    check(fits(state, named("fromFlowSynt")) and state["state"] == "approval", "a change of state is told")
    connection.send({"v": 1, "type": "button", "id": "press-0"})
    check(connection.message() == {"v": 1, "type": "button.result", "id": "press-0", "result": "busy"}, "a press while the bot is not idle starts nothing")
    server.request("POST", "/mock/state", {"state": "approval", "text": "Waiting for you"})
    server.request("POST", "/mock/state", {"state": "idle", "text": "Ready"})
    check(connection.message()["state"] == "idle", "the same state is not told twice")

    results = next(one for one in named("fromFlowSynt")["oneOf"] if "result" in one["properties"])["properties"]["result"]["enum"]
    for result in (one for one in results if one != "started"):
        server.request("POST", "/mock/button", {"result": result})
        connection.send({"v": 1, "type": "button", "id": f"press-{result}"})
        answer = connection.message()
        check(fits(answer, named("fromFlowSynt")) and answer["result"] == result, f"a press is answered {result}")
    server.request("POST", "/mock/button", {"result": None})

    connection.send({"v": 1, "type": "hello", "board": "test", "firmware": "0.0.0", "battery": None})
    connection.send({"v": 1, "type": "button", "id": "press-0"})
    answers = [connection.message() for _ in range(4)]
    check([answer["type"] for answer in answers] == ["button.result", "agent.state", "agent.state", "notification"]
          and all(fits(answer, named("fromFlowSynt")) for answer in answers) and answers[0]["result"] == "started",
          "the press that was refused, sent again, starts the task, and its end is told")
    # A connection's messages are answered in order: whatever the press started would come before the ping's answer.
    server.request("POST", "/mock/button", {"result": "limit"})
    connection.send({"v": 1, "type": "button", "id": "press-0"})
    connection.frame(b"beat", opcode=0x9)
    check(connection.message() == {"v": 1, "type": "button.result", "id": "press-0", "result": "started"}
          and connection.receive() == (0xA, b"beat"),
          "a press that started the task is answered so again and starts nothing, and a ping is answered")
    server.request("POST", "/mock/button", {"result": None})
    server.request("POST", "/mock/notify", {"kind": "failed", "text": "Failed"})
    check(connection.message()["type"] == "notification", "a result is told")
    return connection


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

    replacing = server.pair_new()
    check(again.close_code() == 4401, "pairing again removes the device before")
    check(Socket(server.port, device["key"]).status == 401, "and ends its key")
    last = Socket(server.port, replacing["key"])
    last.opened()
    server.request("POST", "/mock/remove")
    check(last.close_code() == 4401, "removing closes the connection with 4401")
    check(Socket(server.port, replacing["key"]).status == 401, "and ends the key")


def attempts(server):
    server.flowsynt.attempts.clear()
    answers = [server.pair(code="BBBB-BBBB")[0] for _ in range(6)]
    check(answers == [404] * 5 + [429], "five wrong codes, then no more")
    check(server.pair(code=server.flowsynt.new_code())[0] == 429, "not even a good one")


def main():
    examples()
    with Server() as server:
        device = pairing(server)
        lifetime(server, device, messages(server, device))
        attempts(server)
    return finish("protocol_contract")


if __name__ == "__main__":
    sys.exit(main())
