/*
 * FlowBot ESP32-S3 firmware entry point (foundation skeleton).
 *
 * Status: COMPILES in CI under pinned ESP-IDF v5.3.2 (esp32s3), NOT YET
 * RUN ON HARDWARE. Real display/touch/audio drivers and the LVGL version
 * still need the physical board; see docs/BOARD.md and firmware/README.md.
 *
 * What this file does today:
 *   - boots, logs identity/config,
 *   - runs the shared hardware-independent face engine on a FreeRTOS
 *     task ticking from esp_timer (same code as the desktop simulator),
 *   - cycles a few expression states as a smoke test.
 *
 * What intentionally does NOT exist yet (board-dependent):
 *   - LVGL display/touch drivers and the LVGL face view,
 *   - Wi-Fi provisioning, HTTPS/WebSocket client, credential storage,
 *   - microphone/speaker (I2S) paths, power management, OTA.
 * Those get added behind the interfaces in docs/ARCHITECTURE.md once
 * the board is confirmed. Nothing here guesses at pin assignments.
 */
#include <stdio.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "flowbot/face.h"
#include "flowbot/protocol.h"

static const char *TAG = "flowbot";

#define FACE_TASK_STACK 4096
#define FACE_TASK_PRIO 5
#define FACE_TICK_MS 16 /* ~60 FPS target; LVGL/flush will pace real frames */

/* Smoke-test script: proves state transitions without any hardware. */
static const struct {
    fb_state_t state;
    uint32_t ms;
} DEMO_SCRIPT[] = {
    {FB_STATE_IDLE, 3000},
    {FB_STATE_LISTENING, 3000},
    {FB_STATE_THINKING, 2500},
    {FB_STATE_SPEAKING, 4000},
    {FB_STATE_SUCCESS, 2200},
    {FB_STATE_APPROVAL, 3000},
    {FB_STATE_ERROR, 2200},
};

static void face_task(void *arg) {
    fb_face_t *face = (fb_face_t *)arg;
    size_t idx = 0;
    uint32_t elapsed_in_state = 0;
    int64_t last_us = 0; /* local: a function-static would leak the
                            previous boot's timestamp if the task were
                            ever recreated, and be shared state */

    ESP_LOGI(TAG, "face task running (protocol v%d)", FB_PROTOCOL_VERSION);
    while (1) {
        int64_t now_us = esp_timer_get_time();
        uint32_t dt_ms = FACE_TICK_MS;
        if (last_us != 0) {
            dt_ms = (uint32_t)((now_us - last_us) / 1000);
            if (dt_ms == 0) dt_ms = 1;
            if (dt_ms > 100) dt_ms = 100; /* clamp after stalls */
        }
        last_us = now_us;

        /* Display flush of face->params via the LVGL view goes here once
         * the real panel driver lands (docs/BOARD.md checklist). Until
         * then params are computed (and periodically logged) exactly as
         * on desktop, so the timing path is exercised but nothing is
         * shown and frame rate on device remains UNVERIFIED. */
        fb_face_update(face, dt_ms, 0.0f);

        elapsed_in_state += dt_ms;
        if (elapsed_in_state >= DEMO_SCRIPT[idx].ms) {
            elapsed_in_state = 0;
            idx = (idx + 1) % (sizeof(DEMO_SCRIPT) / sizeof(DEMO_SCRIPT[0]));
            fb_face_set_state(face, DEMO_SCRIPT[idx].state);
            ESP_LOGI(TAG, "state -> %s (openness=%.2f mouth=%.2f)",
                     fb_state_name(face->state),
                     face->params.eye_open_effective,
                     face->params.mouth_open);
        }
        vTaskDelay(pdMS_TO_TICKS(FACE_TICK_MS));
    }
}

void app_main(void) {
    fb_config_t config;
    fb_config_default(&config);
    ESP_LOGI(TAG, "FlowBot firmware foundation booting (name=%s, protocol v%d)",
             config.name, FB_PROTOCOL_VERSION);
    if (!fb_config_validate(&config)) {
        ESP_LOGE(TAG, "invalid default config; falling back in face init");
    }

    static fb_face_t face; /* static: keep the task init off the stack */
    fb_face_init(&face, &config);

    BaseType_t ok = xTaskCreate(face_task, "face", FACE_TASK_STACK, &face,
                                FACE_TASK_PRIO, NULL);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "failed to create face task");
        return;
    }
    /* app_main returns; the scheduler keeps face_task running. */
}
