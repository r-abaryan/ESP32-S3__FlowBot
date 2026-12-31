#!/usr/bin/env python3
"""Broken and hostile input to the stand-in server: it refuses, ends the connection, and goes on serving (stdlib only)."""
import json
import socket
import sys

from device_peer import Server, Socket, check, finish

BUTTON = json.dumps({"v": 1, "type": "hello", "board": "test", "firmware": "0.0.0", "battery": None}).encode()


def bodies(server):
    for name, body in (("no JSON", b"{oops"), ("a list", b"[]"), ("text", b'"hi"'), ("bytes that are no text", b"\xff\xfe")):
        status, answer = server.request("POST", "/api/devices/pair", body)
        check(status == 400 and "error" in answer, f"400 for a body with {name}")
    # Refused by its announced size: the body is neither sent nor waited for.
    check(server.request("POST", "/api/devices/pair", headers={"Content-Length": "5000"})[0] == 400, "400 for a body that is too large")
    for method, path in (("GET", "/"), ("GET", "/api/devices/pair"), ("POST", "/api/devices/connect")):
        check(server.request(method, path, b"{}" if method == "POST" else None)[0] == 404, f"404 for {method} {path}")
    with socket.create_connection(("127.0.0.1", server.port), timeout=5) as half:
        half.sendall(b"POST /api/devices/pair HTTP/1.1\r\nHost: x\r\nContent-Length: 50\r\n\r\n{")
    check(server.request("GET", "/health")[0] == 200, "serving after a request that broke off")


def frames(server, key):
    def opened():
        connection = Socket(server.port, key)
        connection.opened()
        return connection

    for name, abuse in (
        ("a frame without a mask", lambda device: device.frame(BUTTON, masked=False)),
        ("a frame that claims to be huge", lambda device: device.frame(b"", size=1 << 40)),
        ("fragments that add up to too much", lambda device: [device.frame(b"x" * 1000, opcode=0x1 if first else 0, final=False) for first in (True, False)]),
        ("a fragment without a beginning", lambda device: device.frame(b"x", opcode=0)),
        ("a new message inside another", lambda device: [device.frame(b"x", final=False), device.frame(BUTTON)]),
    ):
        device = opened()
        abuse(device)
        check(device.receive() == (None, None), f"{name} ends the connection")

    device = opened()
    device.frame(BUTTON[:10], final=False)
    device.frame(b"beat", opcode=0x9)
    device.frame(BUTTON[10:], opcode=0)
    check(device.receive() == (0xA, b"beat"), "a ping between fragments is answered")
    check(server.flowsynt.received and server.flowsynt.received[-1]["type"] == "hello",
          "the fragmented hello reached the server whole")
    for name, payload, opcode in (("no JSON", b"{oops", 0x1), ("bytes that are no text", b"\xff", 0x1), ("a binary message", BUTTON, 0x2)):
        device.frame(payload, opcode=opcode)
        check(device.message() == {"v": 1, "type": "error", "code": "bad_message"}, f"bad_message for {name}")
    device.close()
    check(Socket(server.port, key).status == 101, "a device whose connection broke off can come back")


def main():
    with Server() as server:
        bodies(server)
        frames(server, server.pair_new()["key"])
        check(server.request("GET", "/health")[0] == 200, "serving after all of it")
    return finish("fault_injection")


if __name__ == "__main__":
    sys.exit(main())
