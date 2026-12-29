# STATUS — FlowBot (v0.1.0-alpha baseline, frozen 2026-12-29)

**Branch:** `flowbot/ca3634df/foundation` · **PR:** [#2 owner-approved for merge 2026-12-29](https://github.com/r-abaryan/ESP32-S3__FlowBot/pull/2) ·
**Baseline commit:** `b9a93f2` · **State:** feature development **frozen**;
this commit is the working baseline pending final review + physical
hardware validation. Documentation-only follow-ups (this file,
`docs/FIRST-BOOT-HARDWARE-VALIDATION.md`, README/ROADMAP corrections)
must not change firmware behaviour.

## CI (verified at `b9a93f2`)

Runs [52530969308](https://github.com/r-abaryan/ESP32-S3__FlowBot/actions/runs/52530969308)
(PR) and 52530959700 (push) — **all three jobs pass**:

| Job | Result | Notes |
|---|---|---|
| `build-test` | PASS | host Release build, ctest 19/19 (SDL simulator on), headless stills |
| `sanitizers` | PASS | ASan/UBSan: shared core, LVGL view, SDL adapter, mock/contract/fault suites |
| `firmware` | PASS | ESP-IDF **v5.3.2**, target **esp32s3**; uploads `firmware-esp32s3` artifact (kept until 2027-03-29) + `face-stills` |

The firmware failure chain that led here (each step diagnosed from the
actual CI job log; fixes reviewed with the attached GPT code analyser
before pushing, per owner instruction): duplicated transport block
(`ec487c7` → dedup `80e6033`) → DRAM link overflow 254,400 B (WS
reassembly storage + `fb_app_t` moved to PSRAM, `d5db465`) → `wifi_init.c`
BA_WIN `#error` (`TRY_ALLOCATE_WIFI_LWIP` raises the default to 16;
pinned `ESP_WIFI_RX_BA_WIN=6` + static TX buffers = 8, `45486ce`) →
flash-bundle paths matched to `flash_args` (`b9a93f2`).

Host ctest local (previous pass, same code): **19/19 suites pass**,
including `voice` (66+ checks), `json_client` (30), `app_controller`
(48), `device_client_e2e`, `lifecycle_e2e`, `screenshots`.
Compiling in CI is **not** hardware verification — nothing below claims
a physical run.

## Flash bundle (verified locally from the CI artifact)

Downloaded artifact `firmware-esp32s3` (6.3 MiB, saved locally as
`/workspace/flowbot-artifacts/fw-b9a93f2.zip`), unzipped and checked
file-by-file, including parsing the partition-table binary:

```
flash-bundle/
  FLASHING.md
  flash_args                      --flash_mode dio --flash_freq 80m --flash_size 16MB
                                  0x0      bootloader/bootloader.bin
                                  0x8000   partition_table/partition-table.bin
                                  0x14000  ota_data_initial.bin
                                  0x20000  flowbot_firmware.bin
  bootloader/bootloader.bin       21,648 B
  partition_table/partition-table.bin  3,072 B
  ota_data_initial.bin            8,192 B
  flowbot_firmware.bin            1,304,816 B (1,274.2 KiB / 1.244 MiB)
```

- Bundle copies are byte-identical to the `firmware/build/` originals
  (SHA-256 checked for bootloader, app, partition table). The duplicate
  top-level `bootloader.bin` in the bundle is harmless; `flash_args`
  references `bootloader/bootloader.bin`.
- Partition table parsed from the shipped binary (8 entries, ends
  exactly at `0x1000000` = 16 MiB flash): `nvs` 0x9000/24 KiB,
  `fbcreds_cfg` 0xF000/12 KiB (flagged encrypted — see Security),
  `nvs_keys` 0x12000/4 KiB, `phy_init` 0x13000/4 KiB, `otadata` 0x14000/8 KiB,
  `ota_0` 0x20000/4 MiB, `ota_1` 0x420000/4 MiB, `storage` 0x820000/8064 KiB.
  All `flash_args` offsets match the table; bootloader (21,648 B) fits
  before the 0x8000 partition table; table (3,072 B) fits its 0x3000 region.
- `dependencies.lock` in the artifact pins ESP-IDF 5.3.2,
  `lvgl/lvgl` **8.3.11**, `espressif/esp_websocket_client` **1.9.0**,
  target `esp32s3`.
- First flash: `esptool.py --chip esp32s3 erase_flash` then
  `esptool.py --chip esp32s3 write_flash @flash_args` **from inside
  `flash-bundle/`**. Full procedure + expected boot log:
  `docs/FIRST-BOOT-HARDWARE-VALIDATION.md`.

## Firmware memory usage & headroom (static/link-time, from the shipped ELF)

Measured from the CI-built `flowbot_firmware.elf` section headers and
symbol table (not estimated). Runtime heap free is **not** printed by
this build beyond the 5 s diag line; on-device figures must be recorded
per the first-boot checklist §9.

| Region | Used | Headroom / notes |
|---|---|---|
| App image in flash | 1,304,816 B | OTA slot 4 MiB → **2,889,488 B free (69%)**; dual banks fit 16 MB with 8,064 KiB `storage` |
| Internal DRAM static (`.dram0.data` 21,268 B + `.dram0.bss` 144,888 B) | 162.3 KiB occupied (0x3FC9D900–0x3FCC6210) | `_heap_start` 0x3FCC6210; span to 0x40000000 is 3,303.5 KiB — an **upper bound only** (stacks/reserved regions and the PSRAM caps split reduce usable heap; measure on device) |
| Internal IRAM (`.iram0` text+vectors) | 102.2 KiB (0x40374000–0x4038D900) | ~25.8 KiB static headroom vs the 128 KiB IRAM region — tightest static budget; watch new ISR-path code |
| PSRAM (target module 8 MB OPI — **mode unverified**, see Risks) | `fb_app_t` 255,440 B (249.5 KiB, `heap_caps_calloc` before tasks start) + WS reassembly storage 98,304 B (96 KiB, caller-owned) + RGB565 backing store 320×240×2 = 153,600 B | ≥ ~487 KiB fixed PSRAM residence plus task/network/audio pools; remainder measured on device. Fallback `calloc` paths exist if PSRAM allocation fails |

## Security status (honest)

- **Production credential encryption: OUTSTANDING.** `fbcreds_cfg` is a
  dedicated partition flagged `encrypted`, opened via
  `nvs_open_from_partition()`, save-then-verify over device ID + access
  token + refresh token, no plaintext fallback. But
  `CONFIG_NVS_ENCRYPTION` is **not enabled** (IDF 5.3.2 requires
  `SECURE_FLASH_ENC_ENABLED || SOC_HMAC_SUPPORTED` eFuse keys), so until
  per-unit eFuse/flash-encryption provisioning is done and verified,
  credentials at rest are **not** production-encrypted. Do not claim
  otherwise. (`docs/ARCHITECTURE.md`, checklist §10.)
- TLS verification stays enabled (CA bundle on; production transport
  rejects plain HTTP outside the explicit development flag); Bearer
  header only — `?token=` is rejected (401) by the mock and must be by
  the real service too.
- Provisioning: per-device WPA2 AP, RNG password (`esp_fill_random`,
  32-char alphabet, ~40 bits) shown on the device display and never
  logged (masked hint only), 5-minute window enforced (410 after
  expiry), AP actually disabled after provisioning. SSID suffix from
  the public MAC is acceptable (not a secret).
- Approvals: deliberate top-left approve / top-right deny only, exact
  summary + risk shown on screen, bound to the exact approval ID,
  idempotent. Ordinary touches never approve.

## What is implemented (host-verified + CI-compiled, not hardware-run)

- Shared face/engine core + RGB565 painter; LVGL 8.3.11 view
  (lifetime-safe, dirty-region invalidation) host-tested against the
  painter and compiled into firmware; SDL2 desktop adapter sharing the
  same painter, strict rendering errors, persistent buffers,
  `SDL_PIXELFORMAT_RGBA32`, background-gated screenshot tests.
- Voice state machine: copied PCM ownership, strict nonzero session
  IDs, retired IDs never reused, bounded frames/queues, session-scoped
  cancel/interrupt, explicit end-of-stream (EOS) gating playback
  completion, origin-session-tagged capture/playback buffers.
- `src/app.c` single-owner controller: bounded command/net queues,
  network execution off the controller thread, synchronized published
  snapshots for display/touch/diag (the diag task reads
  `fb_app_diag_snapshot()` only).
- Device client (protocol v1 over HTTPS/WSS): pairing, refresh
  rotation (401 → one refresh + retry), revoke wipes credentials,
  capabilities/config/agent/status, voice sessions + base64 PCM,
  approvals, notifications; bounded fragment reassembly in shared
  `src/ws_reasm.c` validating transport `payload_offset`/`payload_len`
  **and** protocol FIN/continuation (gaps/overlaps/interleaves rejected
  and counted). E2E vs the mock backend (36 checks) + simulator
  `--connect` lifecycle demo.
- Wi-Fi provisioning FSM + portal (bounded exact form decoder,
  full-body collection, host-tested special-character passwords).
- Firmware `main.c`: real application path (not a scripted demo) —
  LVGL display, touch PTT/approval gestures, provisioning, NVS
  credential store, HTTPS/WSS transport, device-client lifecycle with
  reconnect backoff + device jitter, mic capture task, playback task,
  diag task, factory-reset path in the FSM. Provisional ES3C28P
  drivers (ILI9341V SPI / FT6336G I2C / ES8311 probe+I2S / battery ADC)
  behind `hal.h` — **compile-only, never run on hardware**.

## Explicitly NOT verified / outstanding

- **Physical ES3C28P:** panel/touch orientation, codec, battery, FPS,
  flush timing, TLS, portal display — nothing has run on the board.
  Follow `docs/FIRST-BOOT-HARDWARE-VALIDATION.md` (vendor example
  first), then `docs/HARDWARE-BRINGUP.md`.
- **PSRAM mode:** `sdkconfig.defaults` enables octal PSRAM
  (`CONFIG_SPIRAM_MODE_OCT=y`) per the target board class. If the
  physical module is quad-mode, PSRAM init fails before app code runs —
  first thing to check on arrival (checklist §1).
- **Production credential encryption** (eFuse/flash-enc provisioning):
  outstanding, see Security above.
- **Real FlowSynt API:** mock protocol v1 only (`docs/API.md` is a
  proposal). Base URL/auth/audio format with the platform team TBD;
  firmware default `https://flowsynt.invalid` is a placeholder.
- OTA updater + rollback proof on device: partitions exist; updater
  not yet proven on hardware.

## Risks / watch items

1. IRAM static headroom (~25.8 KiB) — new interrupt-path code can break
   the link without any host-test signal; keep ISR code lean.
2. DRAM static occupancy grew enough to overflow once already
   (254,400 B at `80e6033`); further growth must be PSRAM-resident and
   checked against the linker output, not assumed.
3. Octal-vs-quad PSRAM (§1 of the checklist) is a boot-or-nothing
   config fork; resolve before first flash.
4. No on-device heap telemetry beyond the diag line — memory headroom
   claims in this file are link-time only until checklist §9 readings
   exist.

## Next steps (no new features until hardware pass)

1. Physical ES3C28P arrives → `docs/FIRST-BOOT-HARDWARE-VALIDATION.md`
   §1–§2 (identity + vendor example), then flash the frozen bundle.
2. Record boot block, FPS, flush failures, counter behaviour in this
   file's "Verified" additions; fix board-dependent issues
   (PSRAM mode, pin deltas, codec rates) as a separate reviewed commit.
3. Production eFuse/flash-encryption provisioning milestone for
   `fbcreds_cfg`; then update the Security section with evidence.
4. Real FlowSynt contract when the platform team confirms endpoints;
   adapt `docs/API.md`/client, keep mock as the regression oracle.
