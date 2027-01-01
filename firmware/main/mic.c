/* The microphone's task - see mic.h. */
#include "mic.h"

#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/task.h"

#include "flowbot/app.h"
#include "flowbot/protocol.h"
#include "flowbot/recording.h"
#include "net.h"
#include "transport.h"

static const char *TAG = "mic";

#define COMMANDS_MAX 4
#define PIECE_SAMPLES 256 /* 16 ms */
/* A read waits up to 100 ms. */
#define FAILED_READS_MAX 3
/* Above the network's: sound that is not fetched within 90 ms is lost. Below it
 * while sending, which must not hold up the FlowBot's state. */
#define RECORDING_PRIORITY 6
#define SENDING_PRIORITY 2
/* The TLS handshake runs on this stack. */
#define STACK_BYTES 10240

typedef struct {
    fb_talk_command_t what;
    uint32_t seconds;
    int64_t at_us; /* when the button was pressed */
} command_t;

static fb_board_t *s_board;
static QueueHandle_t s_commands, s_app_events;
/* The microphone's task alone uses these. */
static fb_recording_t s_recording;
static int64_t s_started_us;
static int s_failed_reads;
static volatile float s_level;

static void tell(fb_app_event_kind_t kind, fb_sent_t sent) {
    static fb_app_event_t event;
    event.kind = kind;
    event.sent = sent;
    xQueueSend(s_app_events, &event, portMAX_DELAY);
}

static void stop(void) {
    fb_board_mic_stop(s_board);
    s_level = 0.0f;
}

/* Ends the recording, however it went. */
static void erase(void) {
    void *memory = s_recording.wav;
    fb_recording_erase(&s_recording);
    free(memory);
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
}

static void fail(void) {
    stop();
    erase();
    tell(FB_APP_EV_MIC_FAILED, 0);
}

static void begin(uint32_t seconds, int64_t at_us) {
    stop();
    erase();
    /* Saving power, the Wi-Fi answers late: sending took three times as long. */
    esp_wifi_set_ps(WIFI_PS_NONE);
    void *memory = heap_caps_malloc(fb_recording_bytes(seconds), MALLOC_CAP_SPIRAM);
    if (memory) fb_recording_begin(&s_recording, memory, seconds);
    s_started_us = at_us;
    s_failed_reads = 0;
    if (!memory || !fb_board_mic_start(s_board)) fail();
}

static fb_sent_t upload(void) {
    char key[FB_CLIENT_KEY_MAX];
    uint32_t number = fb_net_key(key);
    if (!number || !s_recording.wav) return FB_SENT_NOT_CONNECTED;
    size_t length = fb_recording_finish(&s_recording);
    fb_sent_t sent = fb_transport_voice(FB_BACKEND_URL FB_PATH_VOICE, key,
                                        s_recording.wav, length, s_started_us);
    memset(key, 0, sizeof(key));
    if (sent == FB_SENT_NOT_PAIRED)
        fb_net_post(&(fb_net_event_t){.kind = FB_NET_KEY_REFUSED, .key_number = number});
    return sent;
}

/* Once, and never again by itself: FlowSynt may have it although no answer came. */
static void send(void) {
    stop();
    vTaskPrioritySet(NULL, SENDING_PRIORITY);
    fb_sent_t sent = upload();
    vTaskPrioritySet(NULL, RECORDING_PRIORITY);
    erase();
    tell(FB_APP_EV_SENT, sent);
}

static void carry_out(const command_t *command) {
    switch (command->what) {
    case FB_TALK_START:
        begin(command->seconds, command->at_us);
        break;
    case FB_TALK_SHORTEN:
        fb_recording_shorten(&s_recording, command->seconds);
        break;
    case FB_TALK_SEND:
        fb_recording_shorten(&s_recording, command->seconds);
        send();
        break;
    case FB_TALK_CANCEL:
        stop();
        erase();
        break;
    case FB_TALK_NOTHING:
        break;
    }
}

static void record(void) {
    size_t room, got = 0;
    int16_t *to = fb_recording_room(&s_recording, &room);
    fb_audio_t *audio = &s_board->hal.audio;
    fb_hal_result_t result = FB_HAL_OK;
    if (room) /* none when the time was shortened to less than there is already */
        result = audio->read_pcm(audio->ctx, to, room < PIECE_SAMPLES ? room : PIECE_SAMPLES, &got);
    s_failed_reads = result == FB_HAL_OK ? 0 : s_failed_reads + 1;
    if (s_failed_reads >= FAILED_READS_MAX) {
        ESP_LOGW(TAG, "no sound arrives");
        fail();
        return;
    }
    if (got) s_level = fb_recording_level(to, got);
    fb_recording_add(&s_recording, got);
    if (got < room) return;
    stop();
    tell(FB_APP_EV_MIC_FULL, 0); /* the app answers with what to do with it */
}

static void mic_task(void *arg) {
    (void)arg;
    for (;;) {
        command_t command;
        if (xQueueReceive(s_commands, &command, s_board->mic_on ? 0 : portMAX_DELAY) == pdTRUE)
            carry_out(&command);
        else if (s_board->mic_on)
            record();
    }
}

bool fb_mic_start(fb_board_t *board, QueueHandle_t app_events) {
    s_board = board;
    s_app_events = app_events;
    s_commands = xQueueCreate(COMMANDS_MAX, sizeof(command_t));
    return s_commands && xTaskCreatePinnedToCore(mic_task, "mic", STACK_BYTES, NULL,
                                                 RECORDING_PRIORITY, NULL, 0) == pdPASS;
}

void fb_mic_do(fb_talk_command_t command, uint32_t seconds) {
    if (command == FB_TALK_NOTHING) return;
    const command_t sent = {command, seconds, esp_timer_get_time()};
    xQueueSend(s_commands, &sent, portMAX_DELAY);
}

float fb_mic_level(void) { return s_level; }
