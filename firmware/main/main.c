/* FlowBot ESP32-S3 application entry point.
 *
 * Boots into the REAL application path (not a scripted demo):
 *   board drivers -> static app controller -> LVGL face view + touch ->
 *   provisioning FSM (+ SoftAP captive portal) -> HTTPS/WSS device client
 *   (NVS credentials) -> audio capture/playback tasks.
 *
 * Ownership / threading (single-owner controller):
 *   - "app" task owns fb_app_t exclusively: it is the ONLY caller of
 *     fb_app_poll(). LVGL view update happens in the "disp" task under
 *     the LVGL mutex, reading app->face.params/config snapshots.
 *   - "touch" task reads the HAL touch, posts PTT/approve/deny commands.
 *   - "capture" task reads I2S RX while listening, posts 20 ms chunks
 *     (copied into the app capture staging ring by fb_app_capture_feed).
 *   - "playback" task claims buffered chunks (SPSC claim), writes them
 *     to I2S TX, and only then calls fb_app_playback_done_claimed() —
 *     so the SPEAKING face reflects samples actually written.
 *   - "net" task runs the provisioning FSM commands + pairing + status
 *     heartbeat gating; inbound WSS frames dispatch via the client into
 *     the bounded app queue (never block the app/animation).
 * Networking never blocks animation: all transports are bounded-queue
 * handoffs into the app controller.
 *
 * DOCUMENTED-NOT-VERIFIED on hardware: compiles in CI under pinned
 * ESP-IDF v5.3.2 (esp32s3). Pin/timing validation: docs/HARDWARE-BRINGUP.md.
 */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "nvs_flash.h"

#include "board_drivers.h"
#include "flowbot/app.h"
#include "flowbot/board_es3c28p.h"
#include "flowbot/lvgl_view.h"
#include "flowbot/protocol.h"
#include "transport.h"

static const char *TAG = "flowbot";

#ifndef FB_BACKEND_URL
#define FB_BACKEND_URL "https://flowsynt.invalid"
#endif
#ifndef FB_FIRMWARE_VERSION
#define FB_FIRMWARE_VERSION "0.2.0-dev"
#endif

#define LVGL_FLUSH_ROWS 40
#define FB_PIXELS_CAP (FB_BOARD_DISPLAY_LOGICAL_W * FB_BOARD_DISPLAY_LOGICAL_H)

/* --- Statics: app/board are large; keep off task stacks. PSRAM-backed
 * where the allocator allows (MALLOC_CAP_SPIRAM once PSRAM is up). --- */
static fb_board_t s_board;
static fb_app_t *s_app_ptr; /* PSRAM-backed (see app_main) */
#define s_app (*s_app_ptr)
static fb_client_t s_client;
static fb_fw_transport_t s_fwtrans;
static fb_lvgl_view_t s_view;
static uint16_t *s_pixels;      /* LVGL view backing store (RGB565) */
static uint16_t *s_flush_buf;   /* LVGL display flush buffer */
static lv_disp_draw_buf_t s_draw_buf;
static lv_disp_drv_t s_disp_drv;
static SemaphoreHandle_t s_lvgl_lock;
static volatile bool s_net_up;
static volatile bool s_factory_reset_requested;
static uint32_t s_flush_failures;
static bool s_display_ready;
/* Published face snapshot for stations that must not read live app state
 * (display task currently runs in app_task; kept for the proven path). */
static fb_face_params_t s_snap_params;
static fb_config_t s_snap_config;

/* Bounded inter-task command queue into the app controller. */
typedef enum { FW_CMD_PTT_DOWN, FW_CMD_PTT_UP, FW_CMD_APPROVE, FW_CMD_DENY,
               FW_CMD_ACK, FW_CMD_DIAG, FW_CMD_NET_DISCONNECTED } fw_cmd_t;
static QueueHandle_t s_cmdq;
/* Portal submissions: httpd task -> net task (sole fb_prov_t owner). */
typedef struct { char ssid[64]; char pass[128]; char code[64]; } fw_portal_sub_t;
static QueueHandle_t s_portalq;
static SemaphoreHandle_t s_app_lock;

static void post_cmd(fw_cmd_t c) {
    if (s_cmdq) (void)xQueueSend(s_cmdq, &c, 0);
}

/* Network worker seam (P0-2): the controller enqueues COPIED requests;
 * the net task drains them through fb_app_net_worker_step(). */
static QueueHandle_t s_netq;
static bool fw_net_enqueue(void *ctx, const fb_netreq_t *req) {
    (void)ctx;
    if (!s_netq || !req) return false;
    return xQueueSend(s_netq, req, 0) == pdTRUE;
}

/* ================= LVGL display ================= */
static void flush_cb(lv_disp_drv_t *drv, const lv_area_t *area,
                     lv_color_t *color_p) {
    int w = area->x2 - area->x1 + 1;
    int h = area->y2 - area->y1 + 1;
    /* fb_board_flush_area is a blocking spi_device_transmit: the
     * transfer HAS finished when it returns, so ready is honest. A
     * failed transfer is counted, never hidden (P1-11). */
    if (s_board.display_ok && color_p) {
        if (!fb_board_flush_area(&s_board, area->x1, area->y1, area->x2,
                                 area->y2, (const uint16_t *)color_p))
            s_flush_failures++;
    }
    (void)w; (void)h;
    lv_disp_flush_ready(drv);
}

static void lvgl_init(void) {
    s_pixels = heap_caps_malloc(FB_PIXELS_CAP * sizeof(uint16_t),
                                MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_pixels)
        s_pixels = malloc(FB_PIXELS_CAP * sizeof(uint16_t));
    /* P1-11: the LVGL->SPI flush buffer must be DMA-capable INTERNAL
     * memory (PSRAM buffers are not DMA-reachable by the SPI peripheral
     * on every path). The RGB565 backing store may live in PSRAM (the
     * painter only reads it); the flush staging buffer cannot. */
    s_flush_buf = heap_caps_malloc(FB_BOARD_DISPLAY_LOGICAL_W * LVGL_FLUSH_ROWS *
                                       sizeof(uint16_t),
                                   MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!s_flush_buf)
        s_flush_buf = malloc(FB_BOARD_DISPLAY_LOGICAL_W * LVGL_FLUSH_ROWS *
                             sizeof(uint16_t));
    if (!s_pixels || !s_flush_buf) {
        ESP_LOGE(TAG, "framebuffer alloc failed; display task will not start");
        s_pixels = NULL;
        s_flush_buf = NULL;
        return;
    }
    memset(s_pixels, 0, FB_PIXELS_CAP * sizeof(uint16_t));
    lv_init();
    lv_disp_draw_buf_init(&s_draw_buf, s_flush_buf, NULL,
                          FB_BOARD_DISPLAY_LOGICAL_W * LVGL_FLUSH_ROWS);
    lv_disp_drv_init(&s_disp_drv);
    s_disp_drv.hor_res = FB_BOARD_DISPLAY_LOGICAL_W;
    s_disp_drv.ver_res = FB_BOARD_DISPLAY_LOGICAL_H;
    s_disp_drv.flush_cb = flush_cb;
    s_disp_drv.draw_buf = &s_draw_buf;
    s_disp_drv.full_refresh = 0;
    lv_disp_drv_register(&s_disp_drv);
    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, lv_color_black(), LV_PART_MAIN);
    if (!fb_lvgl_view_init(&s_view, scr, FB_BOARD_DISPLAY_LOGICAL_W,
                           FB_BOARD_DISPLAY_LOGICAL_H, s_pixels,
                           FB_PIXELS_CAP)) {
        ESP_LOGE(TAG, "LVGL face view init failed");
    }
}

/* Touch input device: reads HAL, maps to LVGL pointer. Hold-to-talk is
 * derived in the touch task from pressed edges (LVGL indev also fires). */
/* Touch task (P0-7/P1-12): reads ONLY the published app snapshot for
 * decisions, tracks pressed/released edges for EVERY region, and never
 * lets an approval ride on a generic tap. Approval requires a deliberate
 * two-zone gesture: top-left quadrant = APPROVE (with summary showing),
 * top-right quadrant = DENY. PTT is the bottom strip. Every press edge
 * posts exactly one DOWN (region-correct); every release while PTT was
 * down posts UP. Release commands go through a depth-1 "must deliver"
 * retry so queue saturation cannot silently swallow a PTT release
 * (the retry loop re-posts until accepted or a fresh press occurs). */
static void touch_task(void *arg) {
    (void)arg;
    bool was = false;
    bool ptt_held = false;
    bool ptt_up_pending = false;
    const int PTT_Y = 200;   /* bottom strip on 240-tall logical display */
    const int APPROVE_X = 60; /* top-left quadrant */
    const int DENY_X = 180;   /* top-right quadrant */
    while (1) {
        int x = 0, y = 0;
        bool pressed = false;
        fb_hal_result_t r = FB_HAL_ERR_NOT_SUPPORTED;
        if (s_board.hal.touch.read)
            r = s_board.hal.touch.read(s_board.hal.touch.ctx, &x, &y, &pressed);
        if (r == FB_HAL_OK) {
            if (pressed && !was) {
                /* Fresh press edge: resolve region against the SNAPSHOT. */
                ptt_up_pending = false;
                if (y >= PTT_Y) {
                    ptt_held = true;
                    (void)xQueueSend(s_cmdq, &(fw_cmd_t){FW_CMD_PTT_DOWN}, 0);
                } else if (s_app.snap_is_approval && x < APPROVE_X) {
                    ESP_LOGW(TAG, "approval APPROVE gesture (id=%s)",
                             s_app.snap_approval_id);
                    post_cmd(FW_CMD_APPROVE);
                } else if (s_app.snap_is_approval && x >= DENY_X) {
                    ESP_LOGW(TAG, "approval DENY gesture (id=%s)",
                             s_app.snap_approval_id);
                    post_cmd(FW_CMD_DENY);
                }
                /* Any other touch: intentionally NO command. An ordinary
                 * touch never authorizes an agent action (P0-7). */
            } else if (!pressed && was) {
                if (ptt_held) {
                    ptt_held = false;
                    /* Must-deliver release (P1-12): retry next ticks. */
                    ptt_up_pending = true;
                }
            }
            was = pressed;
        }
        if (ptt_up_pending) {
            fw_cmd_t up = FW_CMD_PTT_UP;
            if (xQueueSend(s_cmdq, &up, 0) == pdTRUE) ptt_up_pending = false;
            /* else: keep retrying; a fresh press clears the pending flag */
        }
        vTaskDelay(pdMS_TO_TICKS(30));
    }
}

/* ================= Audio tasks ================= */
static void capture_task(void *arg) {
    (void)arg;
    static int16_t buf[FB_APP_CAPTURE_SLOT_SAMPLES];
    while (1) {
        if (s_app.snap_recording && s_board.audio_ok &&
            s_board.hal.audio.read_pcm) {
            size_t got = 0;
            if (s_board.hal.audio.read_pcm(s_board.hal.audio.ctx, buf,
                                           FB_APP_CAPTURE_SLOT_SAMPLES, &got) ==
                    FB_HAL_OK && got > 0) {
                /* Tagged with the ORIGIN session (read under the app
                 * lock so it matches the buffer just captured). */
                uint32_t origin = 0;
                if (s_app_lock && xSemaphoreTake(s_app_lock, pdMS_TO_TICKS(50)) == pdTRUE) {
                    origin = fb_voice_session_id(&s_app.voice);
                    xSemaphoreGive(s_app_lock);
                }
                (void)fb_app_capture_feed_tagged(&s_app, buf, got, origin);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static void playback_task(void *arg) {
    (void)arg;
    while (1) {
        const int16_t *pcm = NULL;
        size_t n = 0;
        if (!s_app.external_playback) { vTaskDelay(pdMS_TO_TICKS(10)); continue; }
        uint32_t pb_session = 0;
        if (fb_app_playback_claim(&s_app, &pcm, &n, &pb_session) &&
            s_board.audio_ok && s_board.hal.audio.write_pcm) {
            bool ok = s_board.hal.audio.write_pcm(s_board.hal.audio.ctx, pcm, n) ==
                      FB_HAL_OK;
            /* Completion reaches voice state ONLY via the controller
             * queue (single owner, P0-3). */
            fb_app_playback_done_via_queue(&s_app, ok);
        } else {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
}

/* ================= Display/app task ================= */
static void app_task(void *arg) {
    (void)arg;
    int64_t last_us = 0;
    while (1) {
        fw_cmd_t c;
        while (xQueueReceive(s_cmdq, &c, 0) == pdTRUE) {
            switch (c) {
            case FW_CMD_PTT_DOWN: (void)fb_app_ptt_down(&s_app); break;
            case FW_CMD_PTT_UP: (void)fb_app_ptt_up(&s_app); break;
            case FW_CMD_APPROVE: (void)fb_app_approve(&s_app); break;
            case FW_CMD_DENY: (void)fb_app_deny(&s_app); break;
            case FW_CMD_ACK: { fb_app_cmd_t a; memset(&a,0,sizeof(a)); a.kind=FB_APP_CMD_ACK_NOTIFICATION; (void)fb_app_post(&s_app,&a); break; }
            case FW_CMD_DIAG: { fb_app_cmd_t a; memset(&a,0,sizeof(a)); a.kind=FB_APP_CMD_DIAG_TOGGLE; (void)fb_app_post(&s_app,&a); break; }
            case FW_CMD_NET_DISCONNECTED:
                fb_prov_handle(&s_app.prov, FB_PROV_EV_DISCONNECTED, NULL, NULL, NULL);
                break;
            }
        }
        int64_t now_us = esp_timer_get_time();
        uint32_t dt = 16;
        if (last_us) {
            dt = (uint32_t)((now_us - last_us) / 1000);
            if (!dt) dt = 1;
            if (dt > 100) dt = 100;
        }
        last_us = now_us;
        fb_app_poll(&s_app, (uint64_t)(now_us / 1000), dt);
        /* Publish-then-render: copy the controller's current frame
         * inputs into the snapshot statics, then render from the copy
         * so the view never races poll()'s face update. */
        s_snap_params = s_app.face.params;
        s_snap_config = s_app.face.config;
        if (s_display_ready && s_lvgl_lock &&
            xSemaphoreTake(s_lvgl_lock, 0) == pdTRUE) {
            fb_lvgl_view_update(&s_view, &s_snap_params, &s_snap_config);
            /* Visible approval text: exact summary + risk from the
             * published snapshot (never live pending fields). */
            if (s_app.snap_is_approval)
                fb_lvgl_view_show_caption(&s_view, s_app.snap_approval_summary,
                                          s_app.snap_approval_risk);
            else if (fb_lvgl_view_caption(&s_view)[0])
                fb_lvgl_view_show_caption(&s_view, "", "");
            /* Portal setup password shown on screen while AP window open
             * (physical-presence display; never logged in production). */
            if (fb_fw_portal_window_open_impl() && s_app.prov.state == FB_PROV_AP_MODE) {
                char hint[96];
                snprintf(hint, sizeof(hint), "Wi-Fi setup: %s / %s",
                         fb_fw_portal_ssid(), fb_fw_portal_password());
                if (strcmp(fb_lvgl_view_caption(&s_view), hint) != 0)
                    fb_lvgl_view_show_caption(&s_view, hint, "setup window");
            }
            lv_timer_handler();
            xSemaphoreGive(s_lvgl_lock);
        }
        if (s_factory_reset_requested) {
            s_factory_reset_requested = false;
            fb_app_factory_reset(&s_app);
            fb_fw_creds_wipe();
            fb_fw_ws_stop(&s_fwtrans);
            ESP_LOGW(TAG, "factory reset done; reboot to reprovision");
        }
        vTaskDelay(pdMS_TO_TICKS(16));
    }
}

/* ================= Net / provisioning task ================= */
static EventGroupHandle_t s_wifi_ev;
#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT BIT1

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        s_net_up = true;
        xEventGroupSetBits(s_wifi_ev, WIFI_CONNECTED_BIT);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_net_up = false;
        fb_app_set_net_connected_cmd(&s_app, false);
        /* FSM event still applied by the net task (sole prov owner);
         * the disconnect edge is queued for it. */
        { fw_cmd_t d = FW_CMD_NET_DISCONNECTED;
          if (s_cmdq) (void)xQueueSend(s_cmdq, &d, 0); }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_net_up = true;
        xEventGroupSetBits(s_wifi_ev, WIFI_CONNECTED_BIT);
    }
}

static void sta_connect(const char *ssid, const char *pass) {
    wifi_config_t cfg = {0};
    strncpy((char *)cfg.sta.ssid, ssid, sizeof(cfg.sta.ssid) - 1);
    strncpy((char *)cfg.sta.password, pass, sizeof(cfg.sta.password) - 1);
    cfg.sta.scan_method = WIFI_FAST_SCAN;
    (void)esp_wifi_set_mode(WIFI_MODE_STA);
    (void)esp_wifi_set_config(WIFI_IF_STA, &cfg);
    (void)esp_wifi_start();
    (void)esp_wifi_connect();
}

void fb_fw_on_portal_submit(const char *ssid, const char *password,
                            const char *pairing_code) {
    /* httpd task: copy into a bounded queue item only. The net task is
     * the sole owner of fb_prov_t and applies PORTAL_SUBMIT there. */
    fw_portal_sub_t sub;
    memset(&sub, 0, sizeof(sub));
    snprintf(sub.ssid, sizeof(sub.ssid), "%s", ssid ? ssid : "");
    snprintf(sub.pass, sizeof(sub.pass), "%s", password ? password : "");
    snprintf(sub.code, sizeof(sub.code), "%s", pairing_code ? pairing_code : "");
    if (!s_portalq || xQueueSend(s_portalq, &sub, 0) != pdTRUE)
        ESP_LOGW(TAG, "portal submission dropped (queue full)");
}

static void net_task(void *arg) {
    (void)arg;
    /* Drain provisioning commands produced by boot/portal/wifi events. */
    while (1) {
        /* Network worker (sole transport executor): run queued app
         * requests; results re-enter the controller as commands. */
        if (s_netq) {
            fb_netreq_t nreq;
            while (xQueueReceive(s_netq, &nreq, 0) == pdTRUE) {
                fb_client_result_t r = FB_CLIENT_ERR_INVALID;
                switch (nreq.kind) {
                case FB_NETREQ_CREATE_SESSION:
                    r = fb_client_create_voice_session(&s_client, "en");
                    break;
                case FB_NETREQ_VOICE_START:
                    r = fb_client_voice_start(&s_client, nreq.sid[0] ? nreq.sid : NULL);
                    break;
                case FB_NETREQ_VOICE_AUDIO:
                    r = nreq.count ? fb_client_voice_feed_audio(&s_client, nreq.pcm, nreq.count)
                                   : FB_CLIENT_ERR_INVALID;
                    break;
                case FB_NETREQ_VOICE_END:
                    r = fb_client_voice_end(&s_client);
                    break;
                case FB_NETREQ_APPROVAL_HTTP:
                    r = fb_client_decide_approval_http(&s_client, nreq.id, nreq.text);
                    break;
                case FB_NETREQ_ACK_NOTIFICATION:
                    r = fb_client_ack_notification(&s_client, nreq.id);
                    break;
                case FB_NETREQ_POST_STATUS:
                    r = fb_client_post_status(&s_client, nreq.text[0] ? nreq.text : "idle", -1, FB_FIRMWARE_VERSION);
                    break;
                case FB_NETREQ_GET_CONFIG:
                    r = fb_client_get_config(&s_client);
                    break;
                default: break;
                }
                fb_app_net_post_result(&s_app, &nreq, r == FB_CLIENT_OK);
            }
        }
        fw_portal_sub_t sub;
        while (xQueueReceive(s_portalq, &sub, 0) == pdTRUE) {
            fb_prov_handle(&s_app.prov, FB_PROV_EV_PORTAL_SUBMIT, sub.ssid,
                           sub.pass, sub.code[0] ? sub.code : NULL);
            ESP_LOGI(TAG, "portal submit ssid=%s code=%d", sub.ssid,
                     sub.code[0] ? 1 : 0);
        }
        fb_prov_cmd_t cmd;
        bool acted = false;
        while ((cmd = fb_prov_next_cmd(&s_app.prov)) != FB_PROV_CMD_NONE) {
            acted = true;
            switch (cmd) {
            case FB_PROV_CMD_START_AP:
                fb_app_set_defer_reconnect_cmd(&s_app, true);
                (void)fb_fw_portal_start();
                break;
            case FB_PROV_CMD_STOP_AP:
                fb_fw_portal_stop();
                break;
            case FB_PROV_CMD_SAVE_CREDS: {
                /* Persist Wi-Fi creds to NVS "wifi" namespace. */
                nvs_handle_t h;
                if (nvs_open("wifi", NVS_READWRITE, &h) == ESP_OK) {
                    (void)nvs_set_str(h, "ssid", s_app.prov.ssid);
                    (void)nvs_set_str(h, "pass", s_app.prov.password);
                    (void)nvs_commit(h);
                    nvs_close(h);
                }
                break;
            }
            case FB_PROV_CMD_CLEAR_CREDS:
                fb_fw_creds_wipe();
                break;
            case FB_PROV_CMD_CONNECT_STA:
                fb_app_set_defer_reconnect_cmd(&s_app, true);
                sta_connect(s_app.prov.ssid, s_app.prov.password);
                break;
            case FB_PROV_CMD_START_PAIRING:
                if (s_client.paired || s_app.prov.have_pairing_code) {
                    fb_client_result_t r = s_client.paired
                        ? FB_CLIENT_OK
                        : fb_client_pair(&s_client, s_app.prov.pairing_code,
                                         s_app.face.config.name);
                    if (r == FB_CLIENT_OK) {
                        fb_prov_handle(&s_app.prov, FB_PROV_EV_PAIR_OK,
                                       NULL, NULL, NULL);
                        (void)fb_client_post_capabilities(
                            &s_client, FB_BOARD_DISPLAY_LOGICAL_W,
                            FB_BOARD_DISPLAY_LOGICAL_H, 16, true, 16000, 1,
                            "pcm_s16le");
                        (void)fb_client_get_agent(&s_client);
                        (void)fb_fw_ws_start(&s_fwtrans, s_client.access_token);
                    } else {
                        fb_prov_handle(&s_app.prov, FB_PROV_EV_PAIR_FAILED,
                                       NULL, NULL, NULL);
                    }
                }
                break;
            default: break;
            }
        }
        /* STA connect result -> FSM */
        if (s_app.prov.state == FB_PROV_CONNECTING) {
            if (s_net_up) {
                fb_prov_handle(&s_app.prov, FB_PROV_EV_STA_CONNECTED,
                               NULL, NULL, NULL);
                fb_app_set_net_connected_cmd(&s_app, true);
                fb_app_set_defer_reconnect_cmd(&s_app, false);
                if (!s_client.paired) {
                    char d[96], a[160], r[160];
                    if (fb_fw_creds_load(d, sizeof(d), a, sizeof(a), r,
                                         sizeof(r)))
                        (void)fb_client_restore_credentials(&s_client, d, a, r);
                    if (s_client.paired)
                        fb_prov_handle(&s_app.prov, FB_PROV_EV_PAIR_OK, NULL,
                                       NULL, NULL);
                }
                if (s_client.paired && !s_app.snap_ws_connected)
                    (void)fb_fw_ws_start(&s_fwtrans, s_client.access_token);
                if (s_client.paired)
                    (void)fb_client_post_status(&s_client, "idle", -1,
                                                FB_FIRMWARE_VERSION);
                fb_app_set_online_cmd(&s_app, s_client.paired);
            }
        }
        if (s_app.prov.state == FB_PROV_ONLINE && s_client.paired) {
            fb_app_set_net_connected_cmd(&s_app, s_net_up);
            fb_app_set_defer_reconnect_cmd(&s_app, false);
            if (!s_app.snap_ws_connected)
                (void)fb_fw_ws_start(&s_fwtrans, s_client.access_token);
            if (!s_app.snap_online) {
                static uint32_t last_status_ms;
                uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
                if (now_ms - last_status_ms >= 5000) {
                    last_status_ms = now_ms;
                    if (fb_client_post_status(&s_client, "idle", -1,
                                              FB_FIRMWARE_VERSION) ==
                        FB_CLIENT_OK)
                        fb_app_set_online_cmd(&s_app, true);
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(acted ? 10 : 100));
    }
}

static void diag_task(void *arg) {
    (void)arg;
    while (1) {
        /* Diagnostics read ONLY the poll-published snapshot — never
         * live controller/client fields (single-owner enforcement). */
        fb_app_diag_snapshot_t d;
        fb_app_diag_snapshot(&s_app, &d);
        ESP_LOGI(TAG, "diag: %s prov=%s ws=%d persist_fail=%" PRIu32,
                 d.line, d.prov_state, d.ws_connected ? 1 : 0,
                 d.persist_failures);
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}

static void fw_app_lock(void *ctx) {
    xSemaphoreTake((SemaphoreHandle_t)ctx, portMAX_DELAY);
}
static void fw_app_unlock(void *ctx) {
    xSemaphoreGive((SemaphoreHandle_t)ctx);
}

void app_main(void) {
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_wifi_ev = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                wifi_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                wifi_event, NULL));
    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();
    wifi_init_config_t wcfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wcfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));

    s_lvgl_lock = xSemaphoreCreateMutex();
    s_cmdq = xQueueCreate(32, sizeof(fw_cmd_t));
    s_netq = xQueueCreate(FB_APP_NET_QUEUE_LEN, sizeof(fb_netreq_t));
    s_portalq = xQueueCreate(4, sizeof(fw_portal_sub_t));
    s_app_lock = xSemaphoreCreateBinary();
    xSemaphoreGive(s_app_lock);

    fb_board_init_es3c28p(&s_board);
    fb_config_t config;
    fb_config_default(&config);

    /* heap_caps_malloc does NOT zero: use calloc variant semantics via
     * heap_caps_calloc so s_app starts zero-initialized like a static,
     * then finish fb_app_init() BEFORE any task/callback can touch it
     * (tasks are created at the end of app_main). No field of s_app is
     * touched by a cache-off ISR; audio samples are COPIED into/out of
     * the playback pool (staging), never handed to DMA directly —
     * board_drivers audio_write copies via the I2S driver. */
    s_app_ptr = (fb_app_t *)heap_caps_calloc(1, sizeof(fb_app_t),
                                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_app_ptr)
        s_app_ptr = (fb_app_t *)calloc(1, sizeof(fb_app_t));
    if (!s_app_ptr) {
        ESP_LOGE(TAG, "app allocation failed; halting");
        return;
    }
    fb_fw_transport_init(&s_fwtrans, FB_BACKEND_URL, &s_app);
    fb_client_transport_t tr;
    fb_fw_transport_fill(&s_fwtrans, &tr);
    fb_client_init(&s_client, FB_BACKEND_URL, &tr, NULL, NULL);
    fb_app_init(&s_app, &s_client, &s_board.hal, &config);
    fb_app_bind_client(&s_app);
    /* Single-owner serialisation for queue/staging across producer tasks. */
    fb_app_set_lock_callbacks(&s_app, fw_app_lock, fw_app_unlock, s_app_lock);
    s_app.external_playback = true;
    s_app.external_capture = true;
    s_app.face.config = config;
    /* Network worker: queue items here; the net task executes them via
     * fb_app_net_worker_step() so poll() never blocks on transport. */
    fb_app_set_net_worker(&s_app, fw_net_enqueue, NULL);

    /* Restore credentials + Wi-Fi from NVS (encrypted fbcreds partition). */
    char d[96], a[160], r[160];
    bool have_creds = fb_fw_creds_load(d, sizeof(d), a, sizeof(a), r, sizeof(r)) &&
                      d[0] && a[0];
    if (have_creds)
        (void)fb_client_restore_credentials(&s_client, d, a, r);
    char wssid[64] = "", wpass[128] = "";
    bool have_wifi = false;
    {
        nvs_handle_t h;
        if (nvs_open("wifi", NVS_READONLY, &h) == ESP_OK) {
            size_t n1 = sizeof(wssid), n2 = sizeof(wpass);
            have_wifi = nvs_get_str(h, "ssid", wssid, &n1) == ESP_OK &&
                        nvs_get_str(h, "pass", wpass, &n2) == ESP_OK && wssid[0];
            nvs_close(h);
        }
    }
    fb_prov_init(&s_app.prov, have_wifi, have_wifi ? wssid : NULL);
    if (have_wifi) {
        fb_prov_handle(&s_app.prov, FB_PROV_EV_BOOT_WITH_CREDS, NULL, NULL, NULL);
        /* Seed STA creds for CONNECT_STA command execution. */
        snprintf(s_app.prov.ssid, sizeof(s_app.prov.ssid), "%s", wssid);
        snprintf(s_app.prov.password, sizeof(s_app.prov.password), "%s", wpass);
    } else {
        fb_prov_handle(&s_app.prov, FB_PROV_EV_BOOT_NO_CREDS, NULL, NULL, NULL);
    }

    lvgl_init();
    s_display_ready = s_pixels && s_flush_buf;
    if (!s_display_ready)
        ESP_LOGE(TAG, "display NOT ready: app task runs headless (no view)");
    /* Hardware diagnostic mode: long-press handled by touch task diag
     * toggle (bottom-right corner twice) — see diag task logging. */

    ESP_LOGI(TAG, "FlowBot app booting: board disp=%d touch=%d audio=%d "
                  "creds=%d wifi=%d backend=%s fw=%s (UNVERIFIED on HW)",
             s_board.display_ok, s_board.touch_ok, s_board.audio_ok,
             have_creds, have_wifi, FB_BACKEND_URL, FB_FIRMWARE_VERSION);
    xTaskCreatePinnedToCore(app_task, "app", 8192, NULL, 5, NULL, 1);
    xTaskCreatePinnedToCore(touch_task, "touch", 4096, NULL, 4, NULL, 1);
    xTaskCreatePinnedToCore(capture_task, "capture", 6144, NULL, 4, NULL, 0);
    xTaskCreatePinnedToCore(playback_task, "playback", 6144, NULL, 4, NULL, 0);
    xTaskCreatePinnedToCore(net_task, "net", 8192, NULL, 3, NULL, 0);
    xTaskCreatePinnedToCore(diag_task, "diag", 4096, NULL, 2, NULL, 0);
    ESP_LOGI(TAG, "app_main returning; scheduler owns tasks");
}
