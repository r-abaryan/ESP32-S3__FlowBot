/* The steps of the setup on the device's own screen. */
#include <string.h>

#include "check.h"
#include "flowbot/setup.h"

static const fb_wifi_network_t home = {.ssid = "Home"}, cafe = {.ssid = "Cafe", .open = true};

static void test_new_device(void) {
    fb_setup_t setup;
    fb_setup_open(&setup, true);
    CHECK(setup.step == FB_SETUP_NETWORKS, "first the Wi-Fi");
    CHECK(fb_setup_choose(&setup, &home) == FB_SETUP_NOTHING && setup.step == FB_SETUP_PASSWORD, "then its password");
    CHECK(fb_setup_typed(&setup, "1234567") == FB_SETUP_NOTHING && setup.step == FB_SETUP_PASSWORD && setup.problem,
          "one that is too short is not tried");
    CHECK(fb_setup_typed(&setup, "12345678") == FB_SETUP_NOTHING && setup.step == FB_SETUP_CODE && !setup.problem, "then the code");
    CHECK(fb_setup_typed(&setup, "") == FB_SETUP_NOTHING && setup.problem, "which is needed");
    CHECK(fb_setup_typed(&setup, "WDJB-MJHT") == FB_SETUP_SEND, "then it is sent");
    CHECK(strcmp(setup.ssid, "Home") == 0 && strcmp(setup.password, "12345678") == 0 &&
              strcmp(setup.code, "WDJB-MJHT") == 0, "all of it");
}

static void test_paired_device(void) {
    fb_setup_t setup;
    fb_setup_open(&setup, false);
    fb_setup_choose(&setup, &home);
    CHECK(fb_setup_typed(&setup, "12345678") == FB_SETUP_SEND && setup.code[0] == '\0', "a paired device needs no code");
    fb_setup_open(&setup, false);
    CHECK(fb_setup_choose(&setup, &cafe) == FB_SETUP_SEND && setup.password[0] == '\0', "nor an open Wi-Fi a password");
    fb_setup_open(&setup, false);
    CHECK(fb_setup_keep(&setup) == FB_SETUP_SEND && setup.ssid[0] == '\0', "the Wi-Fi it has can stay");
    fb_setup_open(&setup, true);
    CHECK(fb_setup_keep(&setup) == FB_SETUP_NOTHING && setup.step == FB_SETUP_CODE, "with a new code");
}

static void test_other_ways(void) {
    fb_setup_t setup;
    char long_name[34];
    memset(long_name, 'n', 33);
    long_name[33] = '\0';
    fb_setup_open(&setup, false);
    fb_setup_other(&setup);
    CHECK(setup.step == FB_SETUP_NAME, "a Wi-Fi that is not listed");
    fb_setup_typed(&setup, "");
    CHECK(setup.step == FB_SETUP_NAME && setup.problem, "needs a name");
    fb_setup_typed(&setup, long_name);
    CHECK(setup.step == FB_SETUP_NAME && setup.problem, "of 32 letters at most");
    fb_setup_typed(&setup, "Hidden");
    CHECK(setup.step == FB_SETUP_PASSWORD && !setup.problem, "then its password");
    CHECK(fb_setup_typed(&setup, "") == FB_SETUP_SEND, "if it has one");
    fb_setup_back(&setup);
    CHECK(setup.step == FB_SETUP_NETWORKS && setup.ssid[0] == '\0' && setup.password[0] == '\0', "back forgets what was typed");
    CHECK(fb_setup_typed(&setup, "x") == FB_SETUP_NOTHING, "nothing is typed there");
    CHECK(fb_setup_phone(&setup) == FB_SETUP_OPEN_PAGE && setup.step == FB_SETUP_PHONE, "or with a phone");
}

int main(void) {
    test_new_device();
    test_paired_device();
    test_other_ways();
    return finish("setup");
}
