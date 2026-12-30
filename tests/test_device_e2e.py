#!/usr/bin/env python3
"""The device's client over a real connection: flowbot_device against tools/mock_backend.py.

Run: python3 tests/test_device_e2e.py PATH/TO/flowbot_device
"""
import json
import os
import queue
import shutil
import ssl
import subprocess
import sys
import tempfile
import threading
import time

from device_peer import ROOT, Server, check, finish

SETUP = "[idle] Needs a code | "


class Device:
    """flowbot_device, and the lines it writes: each change of the screen."""

    def __init__(self, binary, url, key_file=None, env=None):
        command = [binary, url] + (["--key-file", key_file] if key_file else [])
        self.process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True,
                                        stderr=subprocess.PIPE, env={**os.environ, **(env or {})})
        self.lines = queue.Queue()
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self):
        for line in self.process.stdout:
            self.lines.put(line.rstrip("\n"))

    def say(self, line):
        self.process.stdin.write(line + "\n")
        self.process.stdin.flush()

    def shows(self, line, seconds=10):
        """Waits for a line. What came before it is in `seen`."""
        self.seen = []
        until = time.monotonic() + seconds
        while time.monotonic() < until:
            try:
                got = self.lines.get(timeout=0.1)
            except queue.Empty:
                continue
            self.seen.append(got)
            if got == line:
                return True
        print(f"  waited for {line!r}, saw {self.seen}")
        return False

    def quit(self):
        self.say("quit")
        self.process.wait(timeout=5)
        return self.process.returncode, self.process.stderr.read()


def online(text, face="idle"):
    return f"[{face}] {text} | Mock FlowBot"


def received(server, type_, count):
    """The messages of a type, once `count` have arrived: a device can show its state before the server has read them."""
    until = time.monotonic() + 10
    while True:
        messages = [message for message in server.flowsynt.received if message["type"] == type_]
        if len(messages) >= count or time.monotonic() > until:
            return messages
        time.sleep(0.01)


def test_a_day(binary, folder):
    print("Pairing, the face, the button, a lost connection, a restart and the removal")
    key_file = os.path.join(folder, "device.key")
    with Server() as server:
        url, flowsynt = f"http://127.0.0.1:{server.port}", server.flowsynt
        device = Device(binary, url, key_file)
        check(device.shows(SETUP + "Press Add device in FlowSynt to get a code."), "a new device asks for a code")
        device.say("code BCDF-GHJK")
        check(device.shows(SETUP + "That code did not work. Make a new one in FlowSynt."), "a wrong code")
        device.say(f"code {flowsynt.new_code().lower()}")
        check(device.shows(online("Ready")), "paired and online")
        check(received(server, "hello", 1) == [{"v": 1, "type": "hello", "board": "simulator", "firmware": "0.2.0", "battery": None}],
              "it said what it is")
        check(os.stat(key_file).st_mode & 0o777 == 0o600, "only its owner can read the key's file")

        flowsynt.show("approval", "Waiting for you")
        check(device.shows(online("Waiting for you", "approval")), "the FlowBot waits")
        flowsynt.show("idle", "Ready")
        for _ in range(2):
            device.say("button")
            check(device.shows(online("Finished", "success")), "the button's task finished")
        presses = [message["id"] for message in received(server, "button", 2)]
        check(len(set(presses)) == 2, "each press has an ID of its own")
        for result, line in (("no_task", online("This button has no task yet")),
                             ("wait", online("Just started. Try again soon")),
                             ("limit", online("Today's limit is reached")),
                             ("failed", online("Could not start. Press again.", "error")),
                             ("stopped", online("This FlowBot is stopped"))):
            flowsynt.answer_presses_with(result)
            device.say("button")
            check(device.shows(line), f"a press answered {result}")
        flowsynt.answer_presses_with(None)

        flowsynt.show("thinking", "Working")
        check(device.shows(online("Working", "thinking")), "working")
        device.say("button")
        check(device.shows(online("Already working", "thinking")), "a press while it works")
        flowsynt.connection.cut()
        check(device.shows("[idle] Connecting to FlowSynt | Hold the screen to change the Wi-Fi."),
              "without a connection it shows nothing old")
        check(device.shows(online("Working", "thinking")), "it comes back alone, with the state as it is")
        check(device.quit()[0] == 0, "it stops")

        device = Device(binary, url, key_file)
        check(device.shows(online("Working", "thinking")), "after a restart it needs no code")
        flowsynt.remove()
        check(device.shows(SETUP + "This device was removed. Add it again in FlowSynt."), "removed")
        check(not os.path.exists(key_file), "its key is gone")
        device.quit()


def test_removed_while_away(binary, folder):
    print("Removed while it was off")
    key_file = os.path.join(folder, "away.key")
    with Server() as server:
        paired = server.pair_new()
        with open(key_file, "w") as file:
            file.write(f"{paired['device_id']}\n{paired['key']}\n")
        server.flowsynt.remove()
        device = Device(binary, f"http://127.0.0.1:{server.port}", key_file)
        check(device.shows(SETUP + "This device was removed. Add it again in FlowSynt."), "it learns it when it connects")
        check(not os.path.exists(key_file), "its key is gone")
        device.quit()


def test_pairing_again(binary):
    print("Pairing again while connected")
    with Server() as server:
        device = Device(binary, f"http://127.0.0.1:{server.port}")
        for _ in range(2):
            device.say(f"code {server.flowsynt.new_code()}")
            check(device.shows(online("Ready")), "online")
        time.sleep(1)
        check(server.flowsynt.connection is not None and device.lines.empty(), "the old key's end does not touch the new one")
        device.quit()


def test_unknown_command(binary):
    print("A line that is no command")
    with Server() as server:
        device = Device(binary, f"http://127.0.0.1:{server.port}")
        check(device.shows(SETUP + "Press Add device in FlowSynt to get a code."), "it asks for a code")
        device.say(server.flowsynt.new_code())
        said = device.quit()[1]
        check(said.count("code XXXX-XXXX") == 2, "a code alone is answered with the commands, as at the start")


def test_too_many_codes(binary):
    print("Too many codes")
    with Server() as server:
        device = Device(binary, f"http://127.0.0.1:{server.port}")
        for _ in range(5):
            device.say("code BCDF-GHJK")
            check(device.shows(SETUP + "That code did not work. Make a new one in FlowSynt."), "a wrong code")
        device.say("code BCDF-GHJK")
        check(device.shows(SETUP + "Too many codes. Wait 15 minutes, then make a new one."), "it says to wait")
        device.quit()


def test_examples(binary):
    print("Every example message, right or wrong")
    with open(os.path.join(ROOT, "schemas", "examples-v1.json"), encoding="utf-8") as file:
        examples = json.load(file)["fromFlowSynt"]
    with Server() as server:
        device = Device(binary, f"http://127.0.0.1:{server.port}")
        device.say(f"code {server.flowsynt.new_code()}")
        device.shows(online("Ready"))
        connection = server.flowsynt.connection
        for message in examples["valid"] + examples["invalid"]:
            connection.frame(0x1, json.dumps(message).encode())
        connection.frame(0x1, b"oops")
        server.flowsynt.show("thinking", "After them all")
        check(device.shows("[thinking] After them all | Weather bot"), "it goes on after all of them")
        check(server.flowsynt.connection is connection, "on the same connection")
        for text in (message["text"] for message in examples["valid"] if message["type"] == "notification"):
            check(any(f"] {text} |" in line for line in device.seen), f"and shows {text}")
        device.quit()


def test_encryption(binary, folder):
    print("Encryption")
    certificate, key = os.path.join(folder, "cert.pem"), os.path.join(folder, "key.pem")
    if not shutil.which("openssl"):
        check(False, "this test needs the openssl command")
        return
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1", "-subj", "/CN=localhost",
                    "-addext", "subjectAltName=DNS:localhost", "-keyout", key, "-out", certificate],
                   check=True, capture_output=True)
    with Server() as server:
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(certificate, key)
        server.http.socket = context.wrap_socket(server.http.socket, server_side=True, do_handshake_on_connect=False)
        server.http.handle_error = lambda *_: None  # the device refuses certificates here
        url, code = f"https://localhost:{server.port}", server.flowsynt.new_code()

        device = Device(binary, url)
        device.say(f"code {code}")
        check(not device.shows(online("Ready"), seconds=2), "a certificate that nobody vouches for is refused")
        check("certificate verify failed" in device.quit()[1], "for that reason")

        device = Device(binary, f"https://127.0.0.1:{server.port}", env={"SSL_CERT_FILE": certificate})
        device.say(f"code {code}")
        check(not device.shows(online("Ready"), seconds=2), "so is one of another address")
        check("certificate verify failed" in device.quit()[1], "for that reason")
        check(code in server.flowsynt.codes, "the code was not given away")

        device = Device(binary, url, env={"SSL_CERT_FILE": certificate})
        device.say(f"code {code}")
        check(device.shows(online("Ready")), "a good one works, for pairing and for the connection")
        server.flowsynt.show("thinking", "Working")
        check(device.shows(online("Working", "thinking")), "messages come through")
        device.quit()


def main():
    binary = os.path.abspath(sys.argv[1])
    with tempfile.TemporaryDirectory() as folder:
        test_a_day(binary, folder)
        test_removed_while_away(binary, folder)
        test_pairing_again(binary)
        test_unknown_command(binary)
        test_too_many_codes(binary)
        test_examples(binary)
        test_encryption(binary, folder)
    return finish("device_e2e")


if __name__ == "__main__":
    sys.exit(main())
