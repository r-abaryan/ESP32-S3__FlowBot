# Integration roadmap — from foundation to hardware voice companion

Sequenced so each step is verifiable before the next trusts it.
Exit criteria are evidence, not intentions. Full rationale and risk
register: `docs/REVIEW-2026-12-27.md`; physical steps:
`docs/HARDWARE-BRINGUP.md`.

## Phase 0 — Foundation hardening (done, this branch)
- [x] Shared face/voice/protocol/HAL core, SDL simulator, mock backend
- [x] Host suites: face 78 · voice 29 · hal 32 · protocol 63 · edge 84 ·
      mock · contract · fault-injection (77)
- [x] Mock hardening: strict validation, Bearer-only auth, atomic
      refresh rotation, revoke kills live WS, WS masking/fragmentation/
      size caps, structured errors for every method
- [x] C defects fixed: config name termination, framebuffer overflow
      guard, HAL flush bounds, LVGL NULL-img, simulator shell injection
- [x] CI: host + ASan/UBSan + pinned ESP-IDF v5.3.2 firmware compile
**Exit:** CI green on this branch (verdict = Actions run, not this file).

## Phase 1 — Physical identity + vendor baseline (board in hand)
Steps: bring-up §0–§3 (identity probe, vendor example unmodified,
codec I2C probe, battery divider measurement).
**Exit:** `BOARD.md` boxes 1–3 evidenced; codec confirmed or corrected
in `board_es3c28p.h`; vendor IDF/LVGL versions recorded.

## Phase 2 — Display path (first pixels of *our* code)
1. Skeleton flash + serial identity (bring-up §5.1)
2. ILI9341V SPI HAL driver behind `fb_display` (flush/info/backlight),
   landscape MADCTL + touch-axis mapping decided with data (§4)
3. Pin LVGL version; enable `FB_HAVE_LVGL`; face glyphs on glass;
   measure partial-flush FPS against the 30 FPS target
**Exit:** all 7 states + blink visible on glass; FPS number recorded
in `STATUS.md` (only that number may be claimed).

## Phase 3 — Input + audio path
1. FT6336G touch HAL; PTT/debounce policy; INT-driven reads
2. ES8311 + SC8002B audio HAL (I2S 16kHz mono PCM16 target);
   mic level calibration; barge-in via `fb_voice_interrupt_playback`
3. Voice machine driven by real PCM through HAL (host test ported)
**Exit:** spoken PTT turn on device produces transcript-shaped level
counters; barge-in interrupts playback <1 frame late.

## Phase 4 — Device transport against the mock
1. Wi-Fi provisioning (runtime only) + NTP; HTTPS/WSS client with
   `Authorization: Bearer` (never URL tokens)
2. Pairing → persist device_id/tokens (NVS; encryption decision) →
   capabilities/config/status round-trips
3. Refresh-on-401 with atomic rotation; reconnect with capped
   exponential backoff; revoked-device → re-pair state
4. Voice turn end-to-end: PTT → `voice.start/audio/end` → transcript →
   `agent.state` drives face; approval push → Approve/Deny tap → decision
**Exit:** 1-hour mock soak incl. kill/restore server mid-turn (bring-up §6).

## Phase 5 — Reliability
Watchdogs, heap/stack watermarks, OTA updater + rollback proof,
brownout/low-battery behaviour, cert rotation story.
**Exit:** bring-up §7 signed with logs retained.

## Phase 6 — Real FlowSynt adaptation (needs platform decisions)
Resolve `API.md` open items: base URLs/`wss://`, TLS strategy, pairing
& token lifetimes, audio format (PCM vs Opus), wake-word expectation.
Adapt mock → real contract behind `protocol.h` (version bump if names
change); re-run contract + fault suites against staging.
**Exit:** device pairs to real service; approval authority semantics
re-confirmed with platform owner (device presents, server decides).

## Phase 7 — Polish honestly labelled
Settings/pairing touch UI, idle-vs-listening distinctness pass judged
on glass, voice/barge-in tuning, power-aware dimming. Each claim lands
with its measurement (§5 FPS, §7 soak) or stays labelled simulated.
