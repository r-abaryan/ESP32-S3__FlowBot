#!/bin/sh
# Fetch + verify the pinned LVGL release tarball (host-side test builds).
# Usage: sh third_party/fetch_lvgl.sh [--check] [DESTDIR]
# Exits non-zero if the SHA-256 does not match.
set -eu
LVGL_VERSION="8.3.11"
LVGL_SHA256="83b7325a4b78cbb19a39f3ac75346c8086926d7faeab5ff2d825c20da0bbdb46"
LVGL_URL="https://github.com/lvgl/lvgl/archive/refs/tags/v${LVGL_VERSION}.tar.gz"
DESTDIR="${2:-${1:-third_party/lvgl-src}}"
case "${1:-}" in --check) DESTDIR="${2:-third_party/lvgl-src}";; esac
if [ -f "${DESTDIR}/lvgl.h" ]; then
  echo "LVGL already extracted at ${DESTDIR} ($(grep -m1 'LVGL_VERSION_PATCH' "${DESTDIR}/lv_version.h" || true))"
  exit 0
fi
mkdir -p "${DESTDIR}"
TMP="$(mktemp "${TMPDIR:-/tmp}/lvgl-XXXXXX.tar.gz")"
trap 'rm -f "$TMP"' EXIT INT TERM
echo "downloading LVGL ${LVGL_VERSION} ..."
curl -fsSL -o "$TMP" "$LVGL_URL"
echo "${LVGL_SHA256}  ${TMP}" | sha256sum -c -
tar xzf "$TMP" -C "${DESTDIR}" --strip-components=1
test -f "${DESTDIR}/lvgl.h" || { echo "extract failed"; exit 1; }
rm -f "$TMP"
trap - EXIT INT TERM
echo "LVGL ${LVGL_VERSION} ready at ${DESTDIR}"
