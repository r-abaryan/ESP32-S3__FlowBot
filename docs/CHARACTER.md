# FlowBot character — eyes and mouth only

Canonical face design, adopted from the owner's character sheet
(`flowbot_character_states.png`, not committed) and simplified per owner
feedback: **eyes and mouth only — no head plate, rim or corners.**
Glyphs are flat neon shapes directly on the plain dark background.

| State | Accent | Eyes | Mouth |
|---|---|---|---|
| idle | cyan | vertical pill | smile |
| listening | green | taller pill | small smile |
| thinking | lilac/purple | pill (narrowed) | three dots |
| speaking | cyan | happy arc | waveform bars (audio-driven) |
| approval | amber | pill | "?" |
| success | green | happy arc | check tick |
| error | red | × (cross) | frown *(added in same family; not on original sheet)* |

Implementation: `fb_face_params_t` in `include/flowbot/face.h` carries
`accent_r/g/b`, `eye_pill/eye_arc/eye_x` and `mouth_*_w` weights plus
legacy openness/curve fields. `src/face.c` smooths (cross-fades) these
on state change; `src/render.c` draws them (software framebuffer here,
LVGL view planned on device — same params contract). Blink squashes
pill height / flattens arcs where the glyph allows. Colours are
configurable in principle via `fb_config_t`; per-state accents are
built-in defaults.

Visual check: 320×240 headless stills + montage inspected 2026-12-26
— distinct per state, no head. Physical display not yet verified.
