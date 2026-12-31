/* Wi-Fi, the setup page, pairing and the connection - see net.h. */
#include "net.h"

#include <stdatomic.h>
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
#include "flowbot/board_es3c28p.h"
#include "portal.h"
#include "storage.h"
#include "transport.h"

static const char *TAG = "net";

#ifndef FB_FIRMWARE_VERSION
#define FB_FIRMWARE_VERSION "0.2.0-dev"
#endif
_Static_assert(sizeof(FB_BOARD_NAME) <= FB_CLIENT_LABEL_MAX, "the board's name is too long");

#define EVENTS_MAX 16
#define STEP_MS 100
/* Longer than a scan, a few tries and getting an address take together. An
 * access point that gives no address reports nothing at all. */
#define JOIN_TIMEOUT_MS 30000
/* A paired device goes back to its Wi-Fi when nobody uses the page. */
#define SETUP_OPEN_MS (5 * 60 * 1000)

static QueueHandle_t s_events;
static QueueHandle_t s_app_events;
static fb_client_t s_client;
static fb_wifi_t s_wifi;
static uint64_t s_wifi_since_ms; /* when joining, or the page, began */
static atomic_bool s_wifi_event_lost;
static bool s_on_screen;
static bool s_page_open;
static bool s_search; /* as soon as the radio is free */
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

static void tell_wifi(void) {
    static fb_app_event_t event;
    event.kind = FB_APP_EV_WIFI;
    event.wifi = s_wifi.state;
    event.wifi_refused = s_wifi.refused;
    strlcpy(event.wifi_name, s_wifi.proven ? s_wifi.ssid : "", sizeof(event.wifi_name));
    strlcpy(event.setup_ssid, fb_portal_ssid(), sizeof(event.setup_ssid));
    strlcpy(event.setup_password, fb_portal_password(), sizeof(event.setup_password));
    xQueueSend(s_app_events, &event, portMAX_DELAY);
}

static void tell_saving(fb_saving_t saving) {
    static fb_app_event_t event;
    event.kind = FB_APP_EV_SAVING;
    event.saving = saving;
    xQueueSend(s_app_events, &event, portMAX_DELAY);
}

/* -- What survives a restart -- */

static void tell_saved(void) {
    tell_saving(s_wifi_saved && s_key_saved ? FB_SAVING_WORKS : FB_SAVING_FAILED);
}

static void save_wifi(void) {
    s_wifi_saved = fb_storage_save(FB_STORAGE_WIFI, s_wifi.ssid, s_wifi.password);
    tell_saved();
}

/* The client's key belongs to the network's task. This is a copy for others. */
static portMUX_TYPE s_key_lock = portMUX_INITIALIZER_UNLOCKED;
static char s_key[FB_CLIENT_KEY_MAX];
static uint32_t s_key_number;

static void share_key(const char *key) {
    taskENTER_CRITICAL(&s_key_lock);
    memset(s_key, 0, sizeof(s_key));
    if (key) strlcpy(s_key, key, sizeof(s_key));
    s_key_number++;
    taskEXIT_CRITICAL(&s_key_lock);
}

uint32_t fb_net_key(char key[FB_CLIENT_KEY_MAX]) {
    taskENTER_CRITICAL(&s_key_lock);
    memcpy(key, s_key, sizeof(s_key));
    uint32_t number = s_key[0] ? s_key_number : 0;
    taskEXIT_CRITICAL(&s_key_lock);
    return number;
}

static bool save_key(void *ctx, const char *device_id, const char *key) {
    (void)ctx;
    share_key(key);
    s_key_saved = key ? fb_storage_save(FB_STORAGE_FLOWSYNT, device_id, key)
                      : fb_storage_forget(FB_STORAGE_FLOWSYNT);
    tell_saved();
    return s_key_saved;
}

/* -- Wi-Fi -- */

static void post_wifi(fb_net_event_kind_t kind) {
    if (!fb_net_post(&(fb_net_event_t){.kind = kind})) s_wifi_event_lost = true;
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg;
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        post_wifi(FB_NET_WIFI_UP);
        return;
    }
    if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE)
        fb_net_post(&(fb_net_event_t){.kind = FB_NET_SEARCHED});
    if (base != WIFI_EVENT || id != WIFI_EVENT_STA_DISCONNECTED) return;
    const wifi_event_sta_disconnected_t *ended = data;
    ESP_LOGW(TAG, "Wi-Fi ended, reason %d", ended->reason);
    /* Its own leaving, just before it joins again. */
    if (ended->reason == WIFI_REASON_ASSOC_LEAVE) return;
    post_wifi(FB_NET_WIFI_DOWN);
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

/* -- Setting it up -- */

/* The radio cannot look for others while it is joining one. */
static void search(void) {
    esp_wifi_disconnect();
    s_search = true;
}

static void searched(void) {
    static wifi_ap_record_t records[24];
    static fb_app_event_t event;
    uint16_t found = sizeof(records) / sizeof(records[0]);
    if (esp_wifi_scan_get_ap_records(&found, records) != ESP_OK) found = 0;
    if (s_wifi.state != FB_WIFI_SETUP || s_page_open) return;
    event.kind = FB_APP_EV_NETWORKS;
    event.network_count = 0;
    for (int i = 0; i < found; i++)
        fb_wifi_add_network(event.networks, &event.network_count, (const char *)records[i].ssid,
                            records[i].rssi, records[i].authmode == WIFI_AUTH_OPEN);
    ESP_LOGI(TAG, "%d Wi-Fi in reach", event.network_count);
    xQueueSend(s_app_events, &event, portMAX_DELAY);
}

static void open_page(void) {
    s_search = false;
    esp_wifi_scan_stop();
    s_page_open = fb_portal_start();
    if (s_page_open) return;
    ESP_LOGE(TAG, "the setup page cannot be opened; restarting");
    esp_restart();
}

static void close_page(void) {
    s_search = false;
    esp_wifi_scan_stop();
    if (s_page_open) fb_portal_stop();
    s_page_open = false;
}

static void open_setup(void) {
    if (s_wifi.state != FB_WIFI_SETUP) {
        fb_wifi_open_setup(&s_wifi);
    } else if (s_on_screen && s_page_open) { /* back from the phone */
        close_page();
        search();
        tell_wifi();
    }
}

static void carry_out(fb_wifi_command_t command) {
    switch (command) {
    case FB_WIFI_OPEN_SETUP:
        end_connection(); /* the radio is needed for the setup */
        if (s_on_screen) search();
        else open_page();
        return;
    case FB_WIFI_CLOSE_SETUP:
        close_page();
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
    close_page();
    vTaskDelete(NULL);
}

static void page_sent(const fb_net_event_t *event) {
    if (!fb_wifi_submitted(&s_wifi, event->page.ssid, event->page.password)) return;
    if (event->page.code[0]) fb_client_use_code(&s_client, event->page.code);
}

static void handle(fb_net_event_t *event) {
    bool ended = event->connection != fb_transport_connection();
    bool on_screen = s_wifi.state == FB_WIFI_SETUP && !s_page_open;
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
    case FB_NET_KEY_REFUSED:
        /* Not when it was paired again meanwhile. */
        if (event->key_number == s_key_number) fb_client_key_refused(&s_client);
        break;
    case FB_NET_FACTORY_RESET:
        end_connection();
        if (!fb_storage_erase()) stop_unsafe();
        ESP_LOGI(TAG, "everything saved is erased; restarting");
        esp_restart();
        break;
    case FB_NET_OPEN_SETUP:
        open_setup();
        break;
    case FB_NET_IN_USE:
        if (on_screen) s_wifi_since_ms = now_ms();
        break;
    case FB_NET_SEARCH:
        if (on_screen) search();
        break;
    case FB_NET_SEARCHED:
        searched();
        break;
    case FB_NET_OPEN_PAGE:
        if (!on_screen) break;
        open_page();
        s_wifi_since_ms = now_ms();
        tell_wifi();
        break;
    }
}

static void watch_the_clock(void) {
    /* What did not fit in the queue. Treated as ended, whatever it was: a
     * connection that is made again is right, an old one may not be. */
    if (atomic_exchange(&s_wifi_event_lost, false)) fb_wifi_down(&s_wifi);
    if (s_client.connection && fb_transport_lost()) end_connection();
    if (s_search && esp_wifi_scan_start(NULL, false) == ESP_OK) s_search = false;
    uint64_t waited = now_ms() - s_wifi_since_ms;
    if (s_wifi.state == FB_WIFI_CONNECTING && waited >= JOIN_TIMEOUT_MS)
        fb_wifi_down(&s_wifi);
    if (s_wifi.state == FB_WIFI_SETUP && waited >= SETUP_OPEN_MS &&
        s_client.link != FB_LINK_UNPAIRED)
        fb_wifi_leave_setup(&s_wifi);
    if (s_wifi.state != FB_WIFI_CONNECTED) return;
    fb_client_step(&s_client, now_ms());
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

void fb_net_start(QueueHandle_t app_events, bool on_screen) {
    s_on_screen = on_screen;
    s_app_events = app_events;
    s_events = xQueueCreate(EVENTS_MAX, sizeof(fb_net_event_t));
    ESP_ERROR_CHECK(s_events ? ESP_OK : ESP_ERR_NO_MEM);
    if (!fb_storage_open()) {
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
    fb_client_init(&s_client, FB_BACKEND_URL, FB_BOARD_NAME, FB_FIRMWARE_VERSION,
                   &platform, tell_client, NULL);
    char device_id[FB_CLIENT_ID_MAX], key[FB_CLIENT_KEY_MAX];
    if (fb_storage_load(FB_STORAGE_FLOWSYNT, device_id, sizeof(device_id), key, sizeof(key))) {
        fb_client_restore(&s_client, device_id, key);
        share_key(key);
    }

    char ssid[FB_WIFI_SSID_MAX], password[FB_WIFI_PASSWORD_MAX];
    bool known = fb_storage_load(FB_STORAGE_WIFI, ssid, sizeof(ssid), password, sizeof(password));
    fb_wifi_init(&s_wifi, known ? ssid : NULL, known ? password : NULL);

    start_wifi();
    /* TLS for pairing runs on this stack. */
    xTaskCreatePinnedToCore(net_task, "net", 12288, NULL, 3, NULL, 0);
}
