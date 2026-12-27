# Host-side LVGL wiring (tests + simulator adapter only; never firmware).
# Provides target `lvgl_host` when the pinned sources are available.
# A failed download/hash degrades to FLOWBOT_ENABLE_LVGL=OFF, never a
# configure error: CI without network still builds the LVGL-free core.
set(FLOWBOT_LVGL_VERSION "8.3.11" CACHE STRING "Pinned LVGL version (host + firmware registry)")
set(FLOWBOT_LVGL_SHA256 "83b7325a4b78cbb19a39f3ac75346c8086926d7faeab5ff2d825c20da0bbdb46"
    CACHE STRING "Pinned LVGL tarball SHA-256")
option(FLOWBOT_ENABLE_LVGL "Build host suites against pinned LVGL 8.3.11" ON)

set(FLOWBOT_LVGL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lvgl-src")
if(FLOWBOT_ENABLE_LVGL AND NOT EXISTS "${FLOWBOT_LVGL_DIR}/lvgl.h")
  find_program(CURL_EXE curl)
  if(CURL_EXE)
    message(STATUS "Fetching LVGL ${FLOWBOT_LVGL_VERSION} (pinned, hash-verified)...")
    execute_process(
      COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fetch_lvgl.sh" "${FLOWBOT_LVGL_DIR}"
      RESULT_VARIABLE _lvgl_fetch_rc
      OUTPUT_VARIABLE _lvgl_fetch_out ERROR_VARIABLE _lvgl_fetch_err)
    if(NOT _lvgl_fetch_rc EQUAL 0)
      message(WARNING "LVGL fetch failed, host LVGL suites disabled:\n${_lvgl_fetch_err}")
      set(FLOWBOT_ENABLE_LVGL OFF)
    endif()
  else()
    message(WARNING "curl missing: host LVGL suites disabled")
    set(FLOWBOT_ENABLE_LVGL OFF)
  endif()
endif()

if(FLOWBOT_ENABLE_LVGL AND EXISTS "${FLOWBOT_LVGL_DIR}/lvgl.h")
  file(GLOB_RECURSE FLOWBOT_LVGL_SRCS "${FLOWBOT_LVGL_DIR}/src/*.c")
  add_library(lvgl_host STATIC ${FLOWBOT_LVGL_SRCS})
  target_include_directories(lvgl_host SYSTEM PUBLIC
    "${FLOWBOT_LVGL_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lv_conf_host")
  target_compile_definitions(lvgl_host PUBLIC LV_CONF_INCLUDE_SIMPLE)
  # LVGL 8.3.11 is warning-dense under -Wall -Wextra -Wpedantic; keep our
  # own code strict but do not fail the vendored build on its warnings.
  target_compile_options(lvgl_host PRIVATE -w)
  message(STATUS "Host LVGL ${FLOWBOT_LVGL_VERSION} enabled (${FLOWBOT_LVGL_DIR})")
else()
  set(FLOWBOT_ENABLE_LVGL OFF)
  message(STATUS "Host LVGL disabled: LVGL-free core build only")
endif()
