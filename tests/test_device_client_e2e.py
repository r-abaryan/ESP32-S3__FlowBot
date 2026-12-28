#!/usr/bin/env python3
"""End-to-end device-client test: drives the compiled C test binary
(tests/test_device_client.c) against the live mock backend over real
HTTP, covering pairing, capability/config/agent/status, 401 refresh
rotation, voice session creation, notification ack, approval decision,
WS message dispatch shapes, and revocation wiping credentials.

The C binary is spawned by CMake (add_test) with the mock started on a
free port by this script. Stdlib only.
"""
import os
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)

checks = 0
failures = 0


def check(cond, msg):
    global checks, failures
    checks += 1
    if not cond:
        failures += 1
        print(f"FAIL: {msg}")


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def wait_health(port, proc, timeout=15):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if proc.poll() is not None:
            return False
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=1) as s:
                s.sendall(b"GET /health HTTP/1.0\r\n\r\n")
                data = s.recv(4096)
                if b"200" in data:
                    return True
        except OSError:
            pass
        time.sleep(0.1)
    return False


def main():
    binary = sys.argv[1] if len(sys.argv) > 1 else "build-test/flowbot_device_client_tests"
    check(os.path.exists(binary), f"device client test binary exists: {binary}")
    if not os.path.exists(binary):
        print(f"device_client_e2e: {checks} checks, {failures} failures")
        return 1
    port = free_port()
    env = dict(os.environ)
    env["FLOWBOT_MOCK_PAIRING_CODES"] = "246810"
    mock = subprocess.Popen(
        [sys.executable, os.path.join(ROOT, "tools/mock_backend.py"),
         "--host", "127.0.0.1", "--port", str(port)],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env, text=True)
    try:
        ok = wait_health(port, mock)
        check(ok, "mock backend healthy")
        if not ok:
            out = mock.stdout.read() if mock.stdout else ""
            print(f"mock output: {out[:500]}")
            return 1
        r = subprocess.run([binary, f"http://127.0.0.1:{port}"],
                           capture_output=True, text=True, timeout=60)
        print(r.stdout)
        if r.stderr:
            print(r.stderr[:2000])
        check(r.returncode == 0, f"C device-client e2e rc=0 (got {r.returncode})")
        # Simulator --connect scripted turn (if sim binary passed as argv[2]).
        if len(sys.argv) > 2 and os.path.exists(sys.argv[2]):
            r2 = subprocess.run([sys.argv[2], "--connect",
                                 f"http://127.0.0.1:{port}"],
                                capture_output=True, text=True, timeout=60)
            print(r2.stdout)
            check(r2.returncode == 0 and "connect: OK" in r2.stdout,
                  f"simulator --connect OK (rc={r2.returncode})")
        check("failures" in r.stdout and ", 0 failures" in r.stdout,
              "C e2e reports 0 failures")
    finally:
        mock.terminate()
        try:
            mock.wait(timeout=5)
        except subprocess.TimeoutExpired:
            mock.kill()
    print(f"device_client_e2e: {checks} checks, {failures} failures")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
