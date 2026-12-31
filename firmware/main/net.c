/* Wi-Fi, the setup page, pairing and the connection - see net.h. */
#include "net.h"

#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/task.h"

#include "flowbot/app.h"
#include "portal.h"
#include "storage.h"
#include "transport.h"

static const char *TAG = "net";

#ifndef FB_BACKEND_URL
#define FB_BACKEND_URL "https://api.flowsynt.com"
#endif
#ifndef FB_FIRMWARE_VERSION
#define FB_FIRMWARE_VERSION "0.2.0-dev"
#endif
#define BOARD_NAME "ES3C28P"

#define EVENTS_MAX 16
#define STEP_MS 100
/* Longer than a scan, a few tries and getting an address take together. An
 * access point that gives no address reports nothing at all. */
#define JOIN_TIMEOUT_MS 30000
/* A paired device goes back to its Wi-Fi when nobody uses the page. */
#define SETUP_OPEN_MS (5 * 60 * 1000)

static QueueHandle_t s_events;
static QueueHandle_t s_app_events;
static bool (*s_confirm_key)(void *ctx);
static void *s_confirm_ctx;
static bool s_waiting_key;   /* a touch is being waited for */
static bool s_key_agreed;    /* and it came */
static uint64_t s_key_wait_ms; /* when the wait began */
static fb_client_t s_client;
static fb_wifi_t s_wifi;
static uint64_t s_wifi_since_ms; /* when joining, or the page, began */
static fb_storage_t s_storage;
static bool s_wifi_saved = true, s_key_saved = true;

static uint64_t now_ms(void) { return (uint64_t)(esp_timer_get_time() / 1000); }

bool fb_net_post(const fb_net_event_t *event) {
    return xQueueSend(s_events, event, pdMS_TO_TICKS(STEP_MS)) == pdTRUE;
}

/* -- Telling the display -- */

static void tell_client(void *ctx, const fb_client_event_t *event) {
    (void)ctx;
    static fb_app_event_t app_event;
    app_event.kind = FB_APP_EV_CLIENT;
    app_event.client = *event;
    xQueueSend(s_app_events, &app_event, portMAX_DELAY);
}

/* The current link, told again: after a wait that ended without agreement
 * the screen must not still say that a confirmation is coming. */
static void tell_link_now(void) {
    fb_client_event_t event = {.kind = FB_CLIENT_EV_LINK, .link = s_client.link,
                               .unpaired = FB_UNPAIRED_NEW};
    tell_client(NULL, &event);
}

static void tell_wifi(void) {
    static fb_app_event_t event;
    event.kind = FB_APP_EV_WIFI;
    event.wifi = s_wifi.state;
    event.wifi_refused = s_wifi.refused;
    strlcpy(event.setup_ssid, fb_portal_ssid(), sizeof(event.setup_ssid));
    strlcpy(event.setup_password, fb_portal_password(), sizeof(event.setup_password));
    xQueueSend(s_app_events, &event, portMAX_DELAY);
}

static void tell_saving(fb_saving_t saving) {
    fb_app_event_t event = {.kind = FB_APP_EV_SAVING, .saving = saving};
    xQueueSend(s_app_events, &event, portMAX_DELAY);
}

/* -- What survives a restart -- */

static void tell_saved(void) {
    tell_saving(s_wifi_saved && s_key_saved ? FB_SAVING_WORKS : FB_SAVING_FAILED);
}

static void save_wifi(void) {
    s_wifi_saved = fb_storage_save("wifi", "ssid", s_wifi.ssid, "pass", s_wifi.password);
    tell_saved();
}

static bool save_key(void *ctx, const char *device_id, const char *key) {
    (void)ctx;
    s_key_saved = fb_storage_save("flowsynt", "device_id", device_id, "key", key);
    tell_saved();
    return s_key_saved;
}

/* The owner has agreed to the key on the page. The board now asks for a
 * touch of its own, and this task waits for it in its loop: nothing is
 * burned before the touch, or if it never comes. */
#if FB_STORAGE_SECURED
static void ask_for_the_key(void) {
    /* The secured path only: in the standard build there is no key to
     * make, and this is never entered (page_sent asks first). */
    s_waiting_key = true;
    s_key_agreed = false;
    s_key_wait_ms = now_ms();
    /* The callback puts the asking on the screen (main.c); the held
     * screen answers back here as FB_NET_CONFIRM_KEY. */
    if (s_confirm_key) s_confirm_key(s_confirm_ctx);
}
#endif

static void settle_the_key(void) {
    if (s_storage != FB_STORAGE_NEW) return;
    if (!s_key_agreed) {
        /* Cancelled: nothing was burned and nothing was saved. Stay
         * NEW so the page can be sent again; reopening it is left to
         * key_settled's caller path below. */
        return;
    }
    s_storage = fb_storage_make_key() ? FB_STORAGE_READY : FB_STORAGE_FAILED;
}

/* -- Wi-Fi -- */

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg;
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        fb_net_post(&(fb_net_event_t){.kind = FB_NET_WIFI_UP});
        return;
    }
    if (base != WIFI_EVENT || id != WIFI_EVENT_STA_DISCONNECTED) return;
    const wifi_event_sta_disconnected_t *ended = data;
    ESP_LOGW(TAG, "Wi-Fi ended, reason %d", ended->reason);
    /* Its own leaving, just before it joins again. */
    if (ended->reason == WIFI_REASON_ASSOC_LEAVE) return;
    fb_net_post(&(fb_net_event_t){.kind = FB_NET_WIFI_DOWN});
}

static void start_wifi(void) {
    ESP_ERROR_CHECK(esp_netif_init());
    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();
    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    /* It would save the password a second time, and a new board has nowhere
     * to save it. */
    config.nvs_enable = false;
    ESP_ERROR_CHECK(esp_wifi_init(&config));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
}

/* The connection cannot outlive the Wi-Fi: waiting for its pings to fail
 * would show an old face meanwhile. */
static void end_connection(void) {
    fb_transport_close(NULL);
    fb_client_closed(&s_client, 0, 0, now_ms());
}

static void join(void) {
    end_connection();
    wifi_config_t config = {0};
    /* Both may fill their field, which then has no end mark. */
    memcpy(config.sta.ssid, s_wifi.ssid, strlen(s_wifi.ssid));
    memcpy(config.sta.password, s_wifi.password, strlen(s_wifi.password));
    esp_wifi_disconnect();
    esp_err_t error = esp_wifi_set_config(WIFI_IF_STA, &config);
    if (error == ESP_OK) error = esp_wifi_connect();
    /* Tried again after JOIN_TIMEOUT_MS. */
    if (error != ESP_OK) ESP_LOGW(TAG, "cannot join: %s", esp_err_to_name(error));
}

static void carry_out(fb_wifi_command_t command) {
    switch (command) {
    case FB_WIFI_OPEN_SETUP:
        if (fb_portal_start(s_storage == FB_STORAGE_NEW)) return;
        ESP_LOGE(TAG, "the setup page cannot be opened; restarting");
        esp_restart();
        return;
    case FB_WIFI_CLOSE_SETUP:
        fb_portal_stop();
        return;
    case FB_WIFI_JOIN:
        join();
        return;
    case FB_WIFI_SAVE:
        save_wifi();
        return;
    }
}

static void follow_wifi(void) {
    fb_wifi_command_t command;
    bool changed = false;
    while (fb_wifi_next_command(&s_wifi, &command)) {
        carry_out(command);
        s_wifi_since_ms = now_ms();
        changed = true;
    }
    if (changed) tell_wifi();
}

/* -- Events -- */

/* Ends the task. The screen says why, until the board is restarted. */
static void stop_unsafe(void) {
    tell_saving(FB_SAVING_UNSAFE);
    fb_portal_stop();
    vTaskDelete(NULL);
}

static void page_sent(const fb_net_event_t *event) {
#if FB_STORAGE_SECURED
    if (s_storage == FB_STORAGE_NEW) {
        /* Not saved yet, and may never be: a page sent before the key
         * exists is answered on the board first. The Wi-Fi and the code
         * are kept for that answer (settle_the_key), and nothing is
         * joined or paired before it. */
        ask_for_the_key();
        if (!fb_wifi_submitted(&s_wifi, event->page.ssid, event->page.password)) return;
        if (event->page.code[0]) fb_client_use_code(&s_client, event->page.code);
        return;
    }
#endif
    if (!fb_wifi_submitted(&s_wifi, event->page.ssid, event->page.password)) return;
    if (s_storage == FB_STORAGE_FAILED) stop_unsafe();
    if (event->page.code[0]) fb_client_use_code(&s_client, event->page.code);
}

static void key_settled(void) {
    if (s_storage == FB_STORAGE_FAILED) {
        stop_unsafe();
        return;
    }
    if (s_storage == FB_STORAGE_NEW) {
        /* The hold never came: nothing was burned or saved, and the
         * page is still open. Clear the asking on the screen and say
         * the link state again; the owner may send the page again. */
        fb_app_event_t cancel = {.kind = FB_APP_EV_CANCEL_CONFIRM};
        xQueueSend(s_app_events, &cancel, portMAX_DELAY);
        tell_link_now();
        return;
    }
    /* The code from the page was not used while the touch was waited
     * for; it is used now, and the Wi-Fi it came with is joined. */
    follow_wifi();
    if (s_client.code[0]) fb_client_step(&s_client, now_ms());
    else tell_link_now();
}

static void handle(fb_net_event_t *event) {
    bool ended = event->connection != fb_transport_connection();
    switch (event->kind) {
    case FB_NET_WIFI_UP:
        fb_wifi_up(&s_wifi);
        tell_wifi();
        break;
    case FB_NET_WIFI_DOWN:
        fb_wifi_down(&s_wifi);
        break;
    case FB_NET_PAGE_SENT:
        page_sent(event);
        break;
    case FB_NET_WS_OPENED:
        if (!ended) fb_client_opened(&s_client, now_ms());
        break;
    case FB_NET_WS_TEXT:
        if (!ended) fb_client_received(&s_client, event->text, now_ms());
        free(event->text);
        break;
    case FB_NET_WS_CLOSED:
        if (ended) break;
        fb_transport_close(NULL);
        fb_client_closed(&s_client, event->http_status, event->close_code, now_ms());
        break;
    case FB_NET_CONFIRM_KEY:
#if FB_STORAGE_SECURED
        /* Only a hold asked for counts: a late one must not approve a
         * later request, so it is ignored unless we are waiting. */
        if (s_waiting_key) s_key_agreed = true;
#endif
        break;
    case FB_NET_FACTORY_RESET:
        /* Forget what this board saved, then start again into setup.
         * The standard build's plain NVS and the secured build's
         * encrypted NVS are both cleared here, and only here. */
        end_connection();
        fb_portal_stop();
        if (!fb_storage_clear_all()) {
            ESP_LOGE(TAG, "factory reset could not clear the saved values");
            tell_saving(FB_SAVING_FAILED);
            break;
        }
        ESP_LOGI(TAG, "factory reset: saved values cleared, restarting");
        esp_restart();
        break;
    case FB_NET_OPEN_SETUP:
        fb_wifi_open_setup(&s_wifi);
        break;
    }
}

static void watch_the_clock(void) {
    if (s_waiting_key) {
        if (!s_key_agreed && now_ms() - s_key_wait_ms < FB_NET_KEY_WAIT_MS) return;
        s_waiting_key = false;
        settle_the_key();
        key_settled();
        return;
    }
    uint64_t waited = now_ms() - s_wifi_since_ms;
    if (s_wifi.state == FB_WIFI_CONNECTING && waited >= JOIN_TIMEOUT_MS)
        fb_wifi_down(&s_wifi);
    if (s_wifi.state == FB_WIFI_SETUP && waited >= SETUP_OPEN_MS &&
        s_client.link != FB_LINK_UNPAIRED)
        fb_wifi_leave_setup(&s_wifi);
    if (s_wifi.state != FB_WIFI_CONNECTED) return;
    fb_client_step(&s_client, now_ms());
    /* A disconnect that could not be given to this task is ended here,
     * with the backoff fb_client_closed() would have given it. While the
     * queue is full this keeps being true; the close above is what makes
     * it this connection's last word, so it is not repeated. */
    if (fb_transport_lost() && s_client.connection) {
        end_connection();
        ESP_LOGW(TAG, "a lost disconnect was made good here");
    }
    if (s_client.link == FB_LINK_UNPAIRED) fb_wifi_open_setup(&s_wifi);
}

static void net_task(void *arg) {
    (void)arg;
    follow_wifi();
    for (;;) {
        fb_net_event_t event;
        if (xQueueReceive(s_events, &event, pdMS_TO_TICKS(STEP_MS)) == pdTRUE)
            handle(&event);
        follow_wifi();
        watch_the_clock();
        follow_wifi();
    }
}

static uint32_t random_number(void *ctx) {
    (void)ctx;
    return esp_random();
}

void fb_net_start(QueueHandle_t app_events,
                  bool (*confirm_key)(void *ctx), void *confirm_ctx) {
    s_app_events = app_events;
    s_confirm_key = confirm_key;
    s_confirm_ctx = confirm_ctx;
    s_events = xQueueCreate(EVENTS_MAX, sizeof(fb_net_event_t));
    ESP_ERROR_CHECK(s_events ? ESP_OK : ESP_ERR_NO_MEM);
    s_storage = fb_storage_open();
    if (s_storage == FB_STORAGE_FAILED) {
        tell_saving(FB_SAVING_UNSAFE);
        return;
    }

    static const fb_client_platform_t platform = {
        .post = fb_transport_post,
        .open = fb_transport_open,
        .close = fb_transport_close,
        .send = fb_transport_send,
        .save_key = save_key,
        .random = random_number,
    };
    /* No battery: its reading is not calibrated (board_drivers.c). */
    fb_client_init(&s_client, FB_BACKEND_URL, BOARD_NAME, FB_FIRMWARE_VERSION,
                   &platform, tell_client, NULL);
    char device_id[FB_CLIENT_ID_MAX], key[FB_CLIENT_KEY_MAX];
    if (fb_storage_load("flowsynt", "device_id", device_id, sizeof(device_id)) &&
        fb_storage_load("flowsynt", "key", key, sizeof(key)))
        fb_client_restore(&s_client, device_id, key);

    char ssid[FB_WIFI_SSID_MAX], password[FB_WIFI_PASSWORD_MAX];
    bool known = fb_storage_load("wifi", "ssid", ssid, sizeof(ssid)) &&
                 fb_storage_load("wifi", "pass", password, sizeof(password));
    fb_wifi_init(&s_wifi, known ? ssid : NULL, known ? password : NULL);

    start_wifi();
    /* TLS for pairing runs on this stack. */
    xTaskCreatePinnedToCore(net_task, "net", 12288, NULL, 3, NULL, 0);
}
