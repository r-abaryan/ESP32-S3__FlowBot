/*
 * A device without a screen: pairs with FlowSynt, or with
 * tools/mock_backend.py, and writes down what the screen would show. It
 * runs the same client and app as the firmware.
 *
 *   flowbot_device https://api.flowsynt.com --key-file device.key
 *
 * What it reads is in show_commands().
 */
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "flowbot/app.h"
#include "flowbot/device_client.h"
#include "host_transport.h"

static fb_client_t s_client;
static fb_host_t s_host;
static fb_app_t s_app;

/* Each change of the screen, on a line of its own. */
static void show(void) {
    static char last[512];
    char now[512];
    const char *text = s_app.wifi == FB_WIFI_SETUP ? "Needs a code" : fb_app_caption(&s_app);
    snprintf(now, sizeof(now), "[%s] %s | %s", fb_state_name(fb_face_state(&s_app.face)),
             text, fb_app_detail(&s_app));
    if (strcmp(now, last) == 0) return;
    strcpy(last, now);
    puts(now);
    fflush(stdout);
}

static void handle(const fb_app_event_t *event) {
    fb_app_handle(&s_app, event);
    show();
}

/* This computer has its network. Without a key, the device asks for a code
 * as the board does on its page. */
static void set_wifi(void) {
    handle(&(fb_app_event_t){
        .kind = FB_APP_EV_WIFI,
        .wifi = s_client.link == FB_LINK_UNPAIRED ? FB_WIFI_SETUP : FB_WIFI_CONNECTED,
    });
}

static void on_client(void *ctx, const fb_client_event_t *event) {
    (void)ctx;
    fb_app_event_t app_event = {.kind = FB_APP_EV_CLIENT, .client = *event};
    if (event->kind == FB_CLIENT_EV_LINK) {
        fb_app_handle(&s_app, &app_event);
        set_wifi();
    } else {
        handle(&app_event);
    }
}

/* On stderr: stdout has only the screen. */
static void show_commands(void) {
    fputs("Type a command and press Enter:\n"
          "  code XXXX-XXXX  pair, with the code from Add device in FlowSynt\n"
          "  button          press the device's button\n"
          "  quit            stop\n", stderr);
}

/* False: stop. */
static bool obey(char *line) {
    line[strcspn(line, "\r\n")] = '\0';
    if (strcmp(line, "quit") == 0) return false;
    if (strncmp(line, "code ", 5) == 0) {
        fb_client_use_code(&s_client, line + 5);
    } else if (strcmp(line, "button") == 0) {
        if (!fb_client_press(&s_client))
            handle(&(fb_app_event_t){.kind = FB_APP_EV_PRESS_FAILED});
    } else {
        show_commands();
    }
    return true;
}

static bool read_commands(void) {
    static char input[256];
    static size_t have;
    struct pollfd waiting = {.fd = STDIN_FILENO, .events = POLLIN};
    if (poll(&waiting, 1, 0) <= 0) return true;
    ssize_t got = read(STDIN_FILENO, input + have, sizeof(input) - 1 - have);
    if (got <= 0) return false;
    have += (size_t)got;
    input[have] = '\0';
    for (char *end; (end = strchr(input, '\n')); have = strlen(input)) {
        *end = '\0';
        if (!obey(input)) return false;
        memmove(input, end + 1, strlen(end + 1) + 1);
    }
    if (have == sizeof(input) - 1) have = 0; /* no command is that long */
    return true;
}

int main(int argc, char **argv) {
    const char *url = NULL, *key_file = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--key-file") == 0 && i + 1 < argc) key_file = argv[++i];
        else if (argv[i][0] != '-' && !url) url = argv[i];
        else url = NULL, i = argc;
    }
    if (!url || strncmp(url, "http", 4) != 0) {
        fprintf(stderr, "Usage: %s https://api.flowsynt.com [--key-file FILE]\n", argv[0]);
        return 2;
    }
    fb_host_init(&s_host, &s_client, key_file);
    fb_client_platform_t platform = fb_host_platform(&s_host);
    fb_app_init(&s_app, NULL);
    fb_client_init(&s_client, url, "simulator", "0.2.0", &platform, on_client, NULL);
    fb_host_restore(&s_host);
    show_commands();
    set_wifi();
    while (read_commands()) {
        fb_client_step(&s_client, fb_host_now_ms());
        fb_host_poll(&s_host, 50);
    }
    return 0;
}
