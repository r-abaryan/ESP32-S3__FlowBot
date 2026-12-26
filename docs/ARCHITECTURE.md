# Architecture

Principle: **one hardware-independent core, thin platform adapters.**
The desktop simulator and the ESP32-S3 firmware compile the same
`src/face.c`, `src/render.c`, `src/protocol.c` unchanged.

```
                 fb_config_t (name/eye colour/size/blink)
                              |
  audio_level ──>  face engine (src/face.c)  ──> fb_face_params_t
  dt_ms (tick)      states: idle/listening/        |  per frame
                    thinking/speaking/             |
                    approval/success/error         v
                                   +-----------------------------+
                                   | renderer                    |
                                   |  desktop: RGB888 soft fb    |  (render.c)
                                   |  device:  LVGL view (TODO)  |
                                   +-----------------------------+
  touch/PTT ──> input adapter ──> state requests / approval decisions
  HTTPS/WS  ──> transport adapter ──> protocol.h names ──> agent.state,
                                    notifications, approvals, voice
```

## Layering rules

- `src/face.c` / `protocol.c`: pure logic, no LVGL/SDL/ESP-IDF/OS calls. Behaviour is a function of (state, elapsed time, audio level); updates take `dt_ms` so frame rate cannot change expression timing.
- `src/render.c` only knows `fb_face_params_t` + `fb_config_t`; pixel format is the renderer's business (RGB888 desktop; RGB565/LVGL on device).
- Platform code (simulator `main.c`, firmware `main.c`, future drivers) owns clocks, tasks, input, sockets, and storage.
- Networking never blocks animation: face task ticks at ~16 ms (`esp_timer`-measured `dt`, clamped after stalls); transport runs on its own task/queue and delivers state changes as messages.

## Planned device interfaces (board arriving; see BOARD.md)

Implement behind these seams once controllers/pins are verified — until then they deliberately do not exist in code:

- `fb_display`: init panel, set/flush partial framebuffer (LVGL `lv_disp` driver), backlight control
- `fb_touch`: poll/read `(x, y, pressed)` in 240x320 portrait space; map to LVGL indev
- `fb_audio`: mic capture + speaker playback (I2S/codec), expose 0..1 level for the mouth, push-to-talk gating, playback interruption (barge-in)
- `fb_power`: battery/USB state via charge IC if present; low-power face dimming later
- `fb_net`: Wi-Fi provisioning (runtime, never committed), HTTPS + `wss://` client, reconnect with backoff, token refresh
- `fb_store`: NVS/secure storage for `device_id`, tokens, identity config (`fb_config_t`); assigned-agent binding

## Tasks (firmware target)

- `face` task: tick engine, hand params to LVGL (existing skeleton, 16 ms).
- LVGL task: refresh/flush only dirty regions; target 30–60 FPS on 240x320.
- `net` task: HTTPS/WS, queues `agent.state`/approvals/notifications to the UI; never calls LVGL directly (use a queue + `lv_async_call`).
- `audio` task: streaming buffers; level callback feeds `fb_face_update`.

## Security & reliability

- Pairing → device token; refresh before expiry; store in NVS (encrypt partition if board/IDF config allows).
- TLS verification on; no secrets in repo/`sdkconfig.defaults`/logs.
- Watchdog on face/net tasks; OTA dual-bank with rollback (`firmware/partitions.csv`: 2x4 MB `ota_0/ota_1` on 16 MB flash).
- Approvals: device presents FlowSynt's decision request and returns the user's tap; FlowSynt remains the authority (409 on double-decision).

## Customisation

Bot name, eye colour/size/spacing, blink, voice/behaviour, and assigned
FlowSynt agent are runtime configuration (`fb_config_t` + device/agent
binding from the backend), never hard-coded identity in logic.

## Open decisions

1. ESP-IDF + LVGL versions (probably the board vendor's pinned pair).
2. Display/touch controllers + GPIO (BOARD.md checklist).
3. Real FlowSynt base URL, auth method, audio codec (API.md open items).
4. Wake-word in first hardware slice (assumed push-to-talk initially).
