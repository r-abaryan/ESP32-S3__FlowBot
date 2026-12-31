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

/* A paired device whose owner types another Wi-Fi. */
static void try_another(fb_wifi_t *wifi) {
    fb_wifi_init(wifi, "Home", "secret");
    fb_wifi_up(wifi);
    fb_wifi_open_setup(wifi);
    commands(wifi);
    fb_wifi_submitted(wifi, "Other", "wrong");
    commands(wifi);
}
static bool has_home(const fb_wifi_t *wifi) {
    return strcmp(wifi->ssid, "Home") == 0 && strcmp(wifi->password, "secret") == 0 && wifi->proven;
}

static void test_replacing_a_wifi(void) {
    fb_wifi_t wifi;
    try_another(&wifi);
    for (int i = 0; i < 4; i++) {
        fb_wifi_down(&wifi);
        CHECK(strcmp(commands(&wifi), "J") == 0, "the new one is tried, and not saved");
    }
    fb_wifi_down(&wifi);
    CHECK(wifi.state == FB_WIFI_SETUP && wifi.refused && strcmp(commands(&wifi), "O") == 0,
          "refused, the page opens once and says why");
    CHECK(has_home(&wifi), "the Wi-Fi that worked is back");
    fb_wifi_leave_setup(&wifi);
    CHECK(strcmp(commands(&wifi), "CJ") == 0 && !wifi.refused && has_home(&wifi), "and joined when nobody uses the page");
    fb_wifi_up(&wifi);
    CHECK(commands(&wifi)[0] == '\0', "it was saved all along");

    try_another(&wifi);
    for (int i = 0; i < 5; i++) fb_wifi_down(&wifi);
    commands(&wifi);
    fb_wifi_submitted(&wifi, "Other", "still wrong");
    for (int i = 0; i < 5; i++) fb_wifi_down(&wifi);
    CHECK(wifi.refused && has_home(&wifi), "it comes back after a second wrong one too");

    try_another(&wifi);
    fb_wifi_up(&wifi);
    CHECK(strcmp(commands(&wifi), "S") == 0 && strcmp(wifi.ssid, "Other") == 0, "one that works is saved in its place");
    for (int i = 0; i < 9; i++) fb_wifi_down(&wifi);
    CHECK(strcmp(wifi.ssid, "Other") == 0 && !wifi.refused, "and the old one is forgotten");

    try_another(&wifi);
    fb_wifi_open_setup(&wifi);
    commands(&wifi);
    CHECK(fb_wifi_submitted(&wifi, "", "") && strcmp(wifi.ssid, "Other") == 0, "a code alone goes on with the new one");
    fb_wifi_open_setup(&wifi);
    fb_wifi_leave_setup(&wifi);
    CHECK(has_home(&wifi) && wifi.state == FB_WIFI_CONNECTING, "a page left while it was tried goes back to the old one");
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

static void test_networks(void) {
    fb_wifi_network_t list[FB_WIFI_NETWORKS_MAX];
    int count = 0;
    fb_wifi_add_network(list, &count, "Home", -70, false);
    fb_wifi_add_network(list, &count, "Cafe", -50, true);
    fb_wifi_add_network(list, &count, "", -10, true);
    fb_wifi_add_network(list, &count, "Caf\xc3\xa9", -10, true);
    fb_wifi_add_network(list, &count, "a\nb", -10, true);
    CHECK(count == 2 && strcmp(list[0].ssid, "Cafe") == 0 && list[0].open, "the strongest is first, and only what can be shown");
    fb_wifi_add_network(list, &count, "Home", -40, false);
    fb_wifi_add_network(list, &count, "Home", -80, false);
    CHECK(count == 2 && strcmp(list[0].ssid, "Home") == 0 && list[0].strength == -40, "each name once, as its strongest");
    for (int i = 0; i < 20; i++) {
        char name[8];
        snprintf(name, sizeof(name), "n%d", i);
        fb_wifi_add_network(list, &count, name, -60 + i, false);
    }
    CHECK(count == FB_WIFI_NETWORKS_MAX && list[0].strength == -40 &&
              list[FB_WIFI_NETWORKS_MAX - 1].strength >= -51, "a full list keeps the strongest");
    bool sorted = true;
    for (int i = 1; i < count; i++) sorted = sorted && list[i - 1].strength >= list[i].strength;
    CHECK(sorted, "in order");
}

int main(void) {
    test_new_device();
    test_wrong_password();
    test_replacing_a_wifi();
    test_known_wifi();
    test_asked_for_the_page();
    test_long_values();
    test_networks();
    return finish("provisioning");
}
