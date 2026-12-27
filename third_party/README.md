# Vendored third-party sources (pinned, documented-not-modified)

Only LVGL is vendored today, and only as an *optional* host-side test
dependency. It is never shipped in firmware from this directory.

## LVGL 8.3.11

- Upstream: https://github.com/lvgl/lvgl tag `v8.3.11`
- Tarball SHA-256 (must match before use):
  `83b7325a4b78cbb19a39f3ac75346c8086926d7faeab5ff2d825c20da0bbdb46`
- Also published on the ESP component registry as `lvgl/lvgl` version
  `8.3.11` (verified 2026-12-27); the firmware uses the registry copy,
  not this directory.

Why a host copy exists: CI's host job has no ESP-IDF and no LVGL
package, so the LVGL-gated suites compile the pinned sources directly.
`FetchLVGL.cmake` downloads the tarball from GitHub, verifies the hash,
and extracts `src/` + `lvgl.h` once; `CMakeLists.txt` only wires it in
when `FLOWBOT_ENABLE_LVGL=ON` (default ON when network/hash succeed, but
a failed fetch degrades to OFF rather than failing the build).

To review/refresh the pin:

```sh
sh third_party/fetch_lvgl.sh --check   # verify cached copy / re-download
```

NOTE: the 8.3.x line is EOL upstream (9.x is current). 8.3.11 is kept
deliberately: it is the newest 8.x with an ESP component-registry
release, matching what firmware CI can install, and its `lv_img`
variable-source contract and `lv_disp_drv_t.flush_cb`/`lv_obj_invalidate_area`
APIs were read directly from these sources (see session notes).
Any major-version bump is a separate, deliberate decision (see
docs/INTEGRATION-ROADMAP.md).
