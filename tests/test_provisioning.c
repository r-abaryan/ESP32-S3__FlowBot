/* When the Wi-Fi page opens, and which Wi-Fi is joined. */
#include <string.h>

#include "check.h"
#include "flowbot/provisioning.h"

/* The commands given since the last call, as letters: Open, Close, Join, Save. */
static const char *commands(fb_wifi_t *wifi) {
    static const char letters[] = "?OCJS";
    static char given[8];
    size_t count = 0;
    fb_wifi_command_t command;
    while (fb_wifi_next_command(wifi, &command)) given[count++] = letters[command];
    given[count] = '\0';
    return given;
}

static void test_new_device(void) {
    fb_wifi_t wifi;
    fb_wifi_init(&wifi, NULL, NULL);
    CHECK(wifi.state == FB_WIFI_SETUP && strcmp(commands(&wifi), "O") == 0, "a new device opens its page");
    fb_wifi_leave_setup(&wifi);
    CHECK(wifi.state == FB_WIFI_SETUP && commands(&wifi)[0] == '\0', "and keeps it open");
    CHECK(!fb_wifi_submitted(&wifi, "", ""), "it has no Wi-Fi to keep");

    CHECK(fb_wifi_submitted(&wifi, "Home", "secret"), "the page is sent");
    CHECK(wifi.state == FB_WIFI_CONNECTING && strcmp(commands(&wifi), "CJ") == 0, "it closes and joins");
    fb_wifi_down(&wifi);
    CHECK(strcmp(commands(&wifi), "J") == 0, "one failure is tried again");
    fb_wifi_up(&wifi);
    CHECK(wifi.state == FB_WIFI_CONNECTED && strcmp(commands(&wifi), "S") == 0, "a Wi-Fi that works is saved");
}

static void test_wrong_password(void) {
    fb_wifi_t wifi;
    fb_wifi_init(&wifi, NULL, NULL);
    fb_wifi_submitted(&wifi, "Home", "wrong");
    commands(&wifi);
    for (int i = 0; i < 4; i++) fb_wifi_down(&wifi);
    CHECK(wifi.state == FB_WIFI_CONNECTING, "it tries a few times");
    commands(&wifi);
    fb_wifi_down(&wifi);
    CHECK(wifi.state == FB_WIFI_SETUP && wifi.refused && strcmp(commands(&wifi), "O") == 0,
          "then it opens the page again and says why");
    fb_wifi_submitted(&wifi, "Home", "right");
    CHECK(!wifi.refused, "until the next try");
}

static void test_known_wifi(void) {
    fb_wifi_t wifi;
    fb_wifi_init(&wifi, "Home", "secret");
    CHECK(strcmp(commands(&wifi), "J") == 0, "a known Wi-Fi is joined");
    for (int i = 0; i < 100; i++) {
        fb_wifi_down(&wifi);
        CHECK(strcmp(commands(&wifi), "J") == 0, "and waited for, however long it is away");
    }
    fb_wifi_up(&wifi);
    CHECK(commands(&wifi)[0] == '\0', "it is not saved again");
    fb_wifi_down(&wifi);
    CHECK(wifi.state == FB_WIFI_CONNECTING && strcmp(commands(&wifi), "J") == 0, "lost, it is joined again");
}

static void test_asked_for_the_page(void) {
    fb_wifi_t wifi;
    fb_wifi_init(&wifi, "Home", "secret");
    fb_wifi_up(&wifi);
    commands(&wifi);
    fb_wifi_open_setup(&wifi);
    fb_wifi_open_setup(&wifi);
    CHECK(wifi.state == FB_WIFI_SETUP && strcmp(commands(&wifi), "O") == 0, "the owner opens it");
    fb_wifi_down(&wifi);
    fb_wifi_up(&wifi);
    CHECK(wifi.state == FB_WIFI_SETUP && commands(&wifi)[0] == '\0', "the Wi-Fi does not close it");
    fb_wifi_leave_setup(&wifi);
    CHECK(wifi.state == FB_WIFI_CONNECTING && strcmp(commands(&wifi), "CJ") == 0, "unused, it closes");

    fb_wifi_open_setup(&wifi);
    commands(&wifi);
    CHECK(fb_wifi_submitted(&wifi, "", "") && strcmp(wifi.ssid, "Home") == 0 &&
              strcmp(wifi.password, "secret") == 0 && wifi.proven,
          "a code alone keeps the Wi-Fi");
    CHECK(!fb_wifi_submitted(&wifi, "Other", ""), "the page is sent only while it is open");
}

static void test_long_values(void) {
    char name[34], password[66];
    memset(name, 'n', sizeof(name));
    memset(password, 'p', sizeof(password));
    name[33] = password[65] = '\0';
    fb_wifi_t wifi;
    fb_wifi_init(&wifi, NULL, NULL);
    CHECK(!fb_wifi_submitted(&wifi, name, "secret") && !fb_wifi_submitted(&wifi, "Home", password),
          "what is too long is refused, not cut");
    CHECK(fb_wifi_submitted(&wifi, name + 1, password + 1) && strlen(wifi.ssid) == 32 &&
              strlen(wifi.password) == 64,
          "the longest that Wi-Fi allows fit");
}

int main(void) {
    test_new_device();
    test_wrong_password();
    test_known_wifi();
    test_asked_for_the_page();
    test_long_values();
    return finish("provisioning");
}
