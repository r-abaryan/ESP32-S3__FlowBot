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
  touch     ──> app.c: a press of the button, or "open the setup page"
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

- Pairing gives the device one key. It can only show the FlowBot's state and press its button, and it works until the owner removes the device (`docs/API.md`).
- The key goes in a header, over TLS with ESP-IDF's list of certificate authorities. An address that is not encrypted is refused.
- The key and the Wi-Fi password are encrypted in flash (`firmware/main/storage.c`): ESP-IDF's NVS encryption, with a key that the chip holds and never shows (HMAC scheme). It does not need flash encryption.
  - The board makes that key once, in slot 5 of the chip's six, and only when the owner ticks the box on the setup page. ESP-IDF's `nvs_flash_init()` would make it by itself at the first start, so nothing may call that.
  - Installing firmware or erasing the flash does not touch the key. Another slot would make what is saved unreadable, so the slot never changes.
  - Without the key nothing is saved. When the slot is taken or the storage cannot be opened, the device says so and stops: it saves nothing unencrypted, erases nothing and tries no other slot.
  - It protects against a copy of the flash, not against another program on the same chip. That needs Secure Boot and flash encryption, which cannot be undone either.
- After a lost connection the device waits half a second, then twice as long each time, up to half a minute. Part of the wait is random.
- The device never approves: anyone can touch it.
- Room for two versions of the app with rollback (`firmware/partitions.csv`); nothing downloads one yet.

## Customisation

The FlowBot's name comes from FlowSynt. Eye colour, size, spacing and blinking
are in `fb_config_t`; nothing sets them from outside yet.

## Open decisions

1. ESP-IDF pinned to v5.3.2 in CI (`espressif/idf:v5.3.2`); LVGL version to pin once vendor example/IDF component is chosen.
2. Display/touch controllers + GPIO are vendor-documented for ES3C28P (ILI9341V/FT6336G, `board_es3c28p.h`) — verify on physical unit.
3. Voice: the audio format and how a turn starts. Not in protocol v1.
