# Architecture

Principle: **one hardware-independent core, thin platform adapters.**
The desktop simulator and the ESP32-S3 firmware compile the same
`src/face.c`, `src/render.c`, `src/protocol.c`, `src/voice.c` unchanged.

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
                                   |  device:  LVGL view         |  (lvgl_view.c, guarded)
                                   +-----------------------------+
  touch     ──> app.c: "open the setup page", or the key confirmation
  HTTPS/WS  ──> transport ──> device_client.c ──> app.c: face and text
```

## Layering rules

- `src/face.c` / `protocol.c`: pure logic, no LVGL/SDL/ESP-IDF/OS calls. Behaviour is a function of (state, elapsed time, audio level); updates take `dt_ms` so frame rate cannot change expression timing.
- `src/render.c` only knows `fb_face_params_t` + `fb_config_t`; pixel format is the renderer's business (RGB888 desktop; RGB565/LVGL on device).
- Platform code (simulator `main.c`, firmware `main.c`, future drivers) owns clocks, tasks, input, sockets, and storage.
- Networking never blocks animation: the display and the network are two tasks that only send each other events.
- `src/device_client.c`, `src/provisioning.c` and `src/app.c` decide; platform code only carries out. That is why a computer can test them.

## Device interfaces (`include/flowbot/hal.h`) — seams exist, mocks implemented

`fb_display`/`fb_touch`/`fb_audio`/`fb_power` are defined in
`include/flowbot/hal.h`, implemented by the in-memory mock
(`src/hal_mock.c`, host-tested) and awaiting real ES3C28P drivers behind
the same structs once pins/controllers are verified on the physical
board (`include/flowbot/board_es3c28p.h`, `docs/BOARD.md`). The LVGL view
(`src/lvgl_view.c`) is compiled only under `FB_HAVE_LVGL` and draws the
same `fb_face_params_t` glyphs into an RGB565 backing store.

- `fb_display`: init panel, set/flush partial framebuffer (LVGL `lv_disp` driver), backlight control
- `fb_touch`: poll/read `(x, y, pressed)` in logical (landscape 320x240 default) space; map to LVGL indev
- `fb_audio`: mic capture + speaker playback (I2S/codec), expose 0..1 level for the mouth, push-to-talk gating, playback interruption (barge-in)
- `fb_power`: battery/USB state via charge IC if present; low-power face dimming later

The network is not part of `hal.h`: `fb_client_platform_t` in `device_client.h` lists what the client needs from it.

## Tasks in the firmware

- `display` (`main.c`): takes events, reads touch, moves the face, draws. The only one that calls LVGL.
- `net` (`net.c`): Wi-Fi, the setup page, pairing, the connection. Callbacks of Wi-Fi, the web page and the WebSocket only post events to it.

## Security & reliability

- Pairing gives the device one key. It can only show the FlowBot's state, and it works until the owner removes the device (`docs/API.md`). The 15-minute pairing code and that persistent key are separate credentials.
- The key goes in a header, over TLS with ESP-IDF's list of certificate authorities. An address that is not encrypted is refused (a build flag exists only for the localhost stand-in).
- **Standard build (default, `firmware-standard`):** credentials in plain NVS — unencrypted at rest, disclosed in the README. This build contains no eFuse-programming code at all (`FB_STORAGE_SECURED` unset; CI checks the app for eFuse symbols), makes no slot and never downgrades an encrypted board to plaintext (it refuses storage it cannot read as its own).
- **Secured build (`firmware-secured`, opt-in):** ESP-IDF NVS encryption, HMAC scheme, slot 5 only. The key is made only after web consent on the setup page **and** a deliberate 3-second hold of the screen within a 30-second window (`firmware/main/net.c` waits; `main.c` owns the touch). No hold, no burn; the page can be sent again. The firmware never consumes another slot automatically. Read protection of the key on real silicon is **not yet verified** — that is a first-boot check (`espefuse.py summary`), and production provisioning (Secure Boot, flash encryption) stays a separate milestone.
- **Saving is recoverable in both builds** (`firmware/main/storage.c`): a pair is written to the unused generation, read back, and only then named; a power cut keeps one whole pair, never neither.
- **Setup portal isolation:** the AP is in AP-only mode while the page is open, and the page additionally refuses any request that did not arrive at the board's own address (fail-closed), so the home network cannot reach it in AP+STA.
- **Factory reset:** hold the screen ten seconds — the net task clears both saved spaces and restarts into setup. No eFuse is touched.
- The device never approves anything; it only shows that a decision waits.
## Customisation

The FlowBot's name comes from FlowSynt. Eye colour, size, spacing and blinking
are in `fb_config_t`; nothing sets them from outside yet.

## Open decisions

1. ESP-IDF pinned to v5.3.2 in CI (`espressif/idf:v5.3.2`); LVGL version to pin once vendor example/IDF component is chosen.
2. Display/touch controllers + GPIO are vendor-documented for ES3C28P (ILI9341V/FT6336G, `board_es3c28p.h`) — verify on physical unit.
3. Voice: the audio format and how a turn starts. Not in protocol v1.
