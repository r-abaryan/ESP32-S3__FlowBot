#!/usr/bin/env python3
"""End-to-end screenshot tests for the shared-presentation SDL adapter.

Drives the built `flowbot_sim` binary (headless mode, no display needed)
through its canonical stills and checks the pixels, not just exit codes:

  * every state still exists at the requested size (320x240 landscape by
    default, 240x320 portrait, 480x480 square) plus `idle_blink`;
  * each still is non-blank and contains its state's accent colour
    (src/face.c target_for() values) in a sensible proportion;
  * the shared-painter stills and the legacy-reference stills agree to
    within the RGB565 quantisation budget (foreground MAE <= 8/255,
    matching tests/test_lvgl_paint.c / tests/test_sdl_adapter.c) -- this
    is the parity gate that lets CI stills be trusted as device previews;
  * deterministic: two runs of the same command produce byte-identical
    PPMs (the headless mic level and settle steps are fixed);
  * CLI guards: bad --renderer / negative --frames exit 2 with a message;
    `--perf` prints a dirty-pixel line for the shared renderer;
  * background agreement: pixels OUTSIDE the legacy foreground (the
    reference glyph mask) must also agree (background MAE gate), so
    stray/wrong pixels anywhere in the frame fail -- a foreground-only
    metric cannot catch them;
  * interactive smoke via SDL dummy driver: `--frames 5` must exit 0
    with a success line; rendering errors (SDL_UpdateTexture /
    SDL_RenderCopy) fail the run. Skipped ONLY when the dummy driver
    demonstrably cannot init (the binary says so on stderr).

Usage: test_screenshots.py [path-to-flowbot_sim]
Defaults to ./build/flowbot_sim, then ./build-verify/flowbot_sim.
Stdlib only. Exits 0 on pass, 1 on any failure.
"""

import math
import os
import subprocess
import sys
import tempfile

STATES = ["idle", "listening", "thinking", "speaking", "approval",
          "success", "error"]
# Accent RGBs from src/face.c target_for() (settled stills are smoothed
# fully to these; RGB565 quantisation shifts them by <=4 per channel).
ACCENTS = {
    "idle": (33, 212, 237),        # cyan
    "listening": (74, 222, 128),    # green
    "thinking": (166, 140, 250),    # lilac
    "speaking": (33, 212, 237),     # cyan
    "approval": (250, 191, 36),     # amber
    "success": (74, 222, 128),      # green
    "error": (247, 112, 112),       # red
}

checks = 0
failures = 0


def check(cond, msg):
    global checks, failures
    checks += 1
    if not cond:
        failures += 1
        print(f"FAIL: {msg}")


def read_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    # Parse the 4 header tokens (magic, w, h, maxval) tolerating comments,
    # then the payload starts after the single whitespace following maxval.
    tokens = []
    i = 0
    n = len(data)
    while len(tokens) < 4:
        # Skip whitespace and comments.
        while i < n and chr(data[i]) in " \t\r\n":
            i += 1
        if i < n and data[i] == 0x23:  # '#'
            while i < n and data[i] != 0x0A:
                i += 1
            continue
        j = i
        while j < n and chr(data[j]) not in " \t\r\n":
            j += 1
        tokens.append(data[i:j].decode("ascii"))
        i = j
    i += 1  # single whitespace after maxval
    magic, w, h, maxval = tokens[0], int(tokens[1]), int(tokens[2]), int(tokens[3])
    assert magic == "P6", f"{path}: bad magic {magic!r}"
    assert maxval == 255, f"{path}: bad maxval {maxval}"
    raw = data[i:i + w * h * 3]
    assert len(raw) == w * h * 3, f"{path}: truncated payload"
    return w, h, raw


def frac_close(raw, w, h, rgb, tol=48):
    r, g, b = rgb
    tol2 = tol * tol
    hit = 0
    for i in range(0, w * h * 3, 3):
        dr = raw[i] - r
        dg = raw[i + 1] - g
        db = raw[i + 2] - b
        if dr * dr + dg * dg + db * db <= tol2:
            hit += 1
    return hit / (w * h)


def bg_mae(a, b, npix):
    """MAE over pixels where the legacy reference is background
    (dark: channel-mean <= 40, the same mask fg_mae's complement uses).
    Catches unexpected foreground-coloured pixels appearing anywhere
    outside the reference glyphs, which fg_mae alone cannot see."""
    se = 0.0
    n = 0
    worst = 0
    for i in range(0, npix * 3, 3):
        if (b[i] + b[i + 1] + b[i + 2]) // 3 <= 40:
            for c in range(3):
                d = abs(a[i + c] - b[i + c])
                if d > worst:
                    worst = d
                se += d * d
                n += 1
    if n == 0:
        return 0.0, 0
    return math.sqrt(se / n), worst


def fg_mae(a, b, npix):
    se = 0.0
    n = 0
    for i in range(0, npix * 3, 3):
        if (b[i] + b[i + 1] + b[i + 2]) // 3 > 40:
            for c in range(3):
                se += (a[i + c] - b[i + c]) ** 2
                n += 1
    return math.sqrt(se / n) if n else 0.0


def run_sim(sim, args, env_extra=None, timeout=60):
    env = dict(os.environ)
    if env_extra:
        env.update(env_extra)
    return subprocess.run([sim] + args, capture_output=True, text=True,
                          env=env, timeout=timeout)


def find_sim(argv):
    if len(argv) > 1:
        return argv[1]
    for cand in ("build/flowbot_sim", "build-verify/flowbot_sim",
                 "flowbot_sim"):
        if os.path.exists(cand):
            return cand
    return "build/flowbot_sim"


def check_still_set(sim, out_dir, extra_args, exp_w, exp_h, label):
    os.makedirs(out_dir, exist_ok=True)
    r = run_sim(sim, ["--headless", "--out", out_dir] + extra_args)
    check(r.returncode == 0,
          f"{label}: headless rc=0 (got {r.returncode}: {r.stderr.strip()[:200]})")
    check("renderer=shared" in r.stdout, f"{label}: shared renderer reported")
    stills = {}
    for name in STATES + ["idle_blink"]:
        path = os.path.join(out_dir, f"{name}.ppm")
        check(os.path.exists(path), f"{label}: {name}.ppm exists")
        if not os.path.exists(path):
            continue
        w, h, raw = read_ppm(path)
        check((w, h) == (exp_w, exp_h),
              f"{label}: {name} is {exp_w}x{exp_h} (got {w}x{h})")
        stills[name] = raw
        # Non-blank: at least two distinct colours.
        check(len(set(raw[i:i + 3] for i in range(0, len(raw), 3000))) > 1,
              f"{label}: {name} not blank")
        if name in ACCENTS:
            frac = frac_close(raw, w, h, ACCENTS[name])
            check(frac >= 0.004,
                  f"{label}: {name} accent frac {frac:.4f} >= 0.004")
    if "idle" in stills and "idle_blink" in stills:
        exp_w2, exp_h2 = exp_w, exp_h
        diff = sum(1 for i in range(exp_w2 * exp_h2)
                   if stills["idle"][i * 3:i * 3 + 3] !=
                   stills["idle_blink"][i * 3:i * 3 + 3])
        check(diff > 50, f"{label}: idle_blink differs from idle ({diff} px)")
    return stills


def main():
    sim = find_sim(sys.argv)
    check(os.path.exists(sim), f"simulator binary exists: {sim}")
    if not os.path.exists(sim):
        print(f"screenshots: {checks} checks, {failures} failures")
        return 1

    with tempfile.TemporaryDirectory(prefix="flowbot-shots-") as td:
        # --- landscape 320x240 (default), shared vs legacy parity ---
        shared = check_still_set(sim, os.path.join(td, "shared"),
                                 [], 320, 240, "landscape")
        legacy_dir = os.path.join(td, "legacy")
        os.makedirs(legacy_dir, exist_ok=True)
        r = run_sim(sim, ["--headless", "--out", legacy_dir,
                          "--renderer", "legacy"])
        check(r.returncode == 0, "legacy: headless rc=0")
        check("renderer=legacy" in r.stdout, "legacy: renderer reported")
        for name in STATES:
            path = os.path.join(legacy_dir, f"{name}.ppm")
            check(os.path.exists(path), f"legacy: {name}.ppm exists")
            if not (os.path.exists(path) and name in shared):
                continue
            w, h, raw = read_ppm(path)
            check((w, h) == (320, 240), f"legacy: {name} 320x240")
            mae = fg_mae(shared[name], raw, 320 * 240)
            check(mae <= 8.0,
                  f"parity {name}: shared-vs-legacy fg-MAE {mae:.2f} <= 8")
            bmae, bworst = bg_mae(shared[name], raw, 320 * 240)
            check(bmae <= 8.0,
                  f"parity {name}: background MAE {bmae:.2f} <= 8 "
                  f"(no unexpected pixels outside reference foreground)")
            check(bworst <= 48,
                  f"parity {name}: worst background pixel delta {bworst} <= 48")

        # --- portrait 240x320 ---
        check_still_set(sim, os.path.join(td, "portrait"), ["--portrait"],
                        240, 320, "portrait")
        # --- square 480 ---
        check_still_set(sim, os.path.join(td, "square"), ["--size", "480"],
                        480, 480, "square")

        # --- determinism: same command twice -> identical bytes ---
        d1, d2 = os.path.join(td, "det1"), os.path.join(td, "det2")
        for d in (d1, d2):
            os.makedirs(d, exist_ok=True)
            run_sim(sim, ["--headless", "--out", d])
        for name in ("idle", "speaking", "idle_blink"):
            with open(os.path.join(d1, f"{name}.ppm"), "rb") as f:
                a = f.read()
            with open(os.path.join(d2, f"{name}.ppm"), "rb") as f:
                b = f.read()
            check(a == b, f"determinism: {name} byte-identical across runs")

        # --- --perf reports dirty pixels for the shared renderer ---
        r = run_sim(sim, ["--headless", "--out", os.path.join(td, "perf"),
                          "--perf"])
        check(r.returncode == 0, "perf: rc=0")
        check("perf[renderer=shared]" in r.stdout and "dirty" in r.stdout,
              "perf: dirty-pixel line printed")

        # --- CLI guards ---
        r = run_sim(sim, ["--headless", "--renderer", "bogus"])
        check(r.returncode == 2 and "shared|legacy" in r.stderr,
              "guard: --renderer bogus exits 2")
        r = run_sim(sim, ["--frames", "-3"])
        check(r.returncode == 2 and "--frames" in r.stderr,
              "guard: --frames -3 exits 2")
        r = run_sim(sim, ["--nope"])
        check(r.returncode == 2, "guard: unknown arg exits 2")

        # --- interactive smoke via dummy video driver (strict) ---
        # Genuine rendering errors MUST fail: a nonzero exit from the
        # simulator, or an SDL error on stderr, is a failure. The only
        # skip is a demonstrably unavailable dummy driver (init failure
        # reported by SDL itself), logged explicitly.
        r = run_sim(sim, ["--frames", "5"], {"SDL_VIDEODRIVER": "dummy"},
                    timeout=30)
        sdl_err = ("SDL_" in r.stderr and "failed" in r.stderr)
        if r.returncode == 0 and "smoke:" in r.stdout and not sdl_err:
            check(True, "interactive smoke: 5 frames via SDL dummy driver")
        elif sdl_err and ("Init failed" in r.stderr or
                          "Video initialization" in r.stderr or
                          "No available video device" in r.stderr):
            print(f"  note: interactive smoke SKIPPED: dummy video "
                  f"driver demonstrably unavailable ({r.stderr.strip()[:160]})")
        else:
            check(False,
                  f"interactive smoke FAILED rc={r.returncode} "
                  f"stderr={r.stderr.strip()[:200]!r} "
                  f"stdout={r.stdout.strip()[:120]!r}")

    print(f"screenshots: {checks} checks, {failures} failures")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
