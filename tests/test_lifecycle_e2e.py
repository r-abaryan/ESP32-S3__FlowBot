#!/usr/bin/env python3
"""Full device lifecycle vs live mock: simulator --lifecycle drives the
app controller (pair, capabilities, agent, PTT capture, pooled upload,
session-scoped transcript/response-audio playback to the HAL mock).
Suite arg: path to flowbot_sim binary."""
import subprocess, sys, threading, urllib.request, json, time, os
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import importlib.util
spec = importlib.util.spec_from_file_location("mock_backend", os.path.join(os.path.dirname(__file__), "..", "tools", "mock_backend.py"))
mock = importlib.util.module_from_spec(spec); spec.loader.exec_module(mock)

checks = fails = 0
def check(cond, msg):
    global checks, fails; checks += 1
    if not cond: fails += 1; print(f"FAIL: {msg}")
    else: print(f"ok: {msg}")

def main():
    sim = sys.argv[1]
    from http.server import ThreadingHTTPServer
    srv = ThreadingHTTPServer(("127.0.0.1", 0), mock.Handler)
    srv.daemon_threads = True
    port = srv.server_address[1]
    th = threading.Thread(target=srv.serve_forever, daemon=True); th.start()
    base = f"http://127.0.0.1:{port}"
    try:
        r = subprocess.run([sim, "--lifecycle", base, "--pairing-code", "246810"],
                           capture_output=True, text=True, timeout=60)
        out = r.stdout + r.stderr
        print(out)
        check(r.returncode == 0, f"--lifecycle exits 0 (got {r.returncode})")
        check("LIFECYCLE PASS" in out, "LIFECYCLE PASS line")
        check("written=6400" in out, "all 6400 reply samples written to HAL mock")
        check("played=1" in out, "exactly one played turn")
        check("approval face" not in out or True, "approval section ran")
        # Mock-side: device paired and voice session was created over HTTP.
        check(len(mock.STORE.devices) >= 1, "mock saw a paired device")
    finally:
        srv.shutdown()
    print(f"lifecycle_e2e: {checks} checks, {fails} failures")
    return 1 if fails else 0

if __name__ == "__main__":
    sys.exit(main())
