/* Does what ../../test_storage_on_chip.py types, and answers "= ...". */
#include <stdio.h>
#include <string.h>

#include "esp_efuse.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "storage.h"

static const char *const STATES[] = {"ready", "new", "failed"};

static void answer(const char *text) {
    printf("= %s\n", text);
    fflush(stdout);
}

/* As another program would that uses the slot for a purpose of its own. */
static bool take_slot(void) {
    static const uint8_t key[32] = {1, 2, 3};
    return esp_efuse_write_key(EFUSE_BLK_KEY0 + CONFIG_NVS_SEC_HMAC_EFUSE_KEY_ID,
                               ESP_EFUSE_KEY_PURPOSE_HMAC_DOWN_ALL, key, sizeof(key)) == ESP_OK;
}

static void obey(char *line) {
    char *words[4] = {0};
    int count = 0;
    for (char *word = strtok(line, " "); word && count < 4; word = strtok(NULL, " "))
        words[count++] = word;
    if (count == 0) return;
    if (strcmp(words[0], "open") == 0) {
        answer(STATES[fb_storage_open()]);
    } else if (strcmp(words[0], "make") == 0) {
        answer(fb_storage_make_key() ? "yes" : "no");
    } else if (strcmp(words[0], "take") == 0) {
        answer(take_slot() ? "yes" : "no");
    } else if (strcmp(words[0], "plain") == 0) {
        /* Another program's storage, in the same place and not encrypted. */
        answer(nvs_flash_init_partition(NVS_DEFAULT_PART_NAME) == ESP_OK ? "yes" : "no");
    } else if (strcmp(words[0], "save") == 0 && count == 4) {
        answer(fb_storage_save(words[1], "a", words[2], "b", words[3]) ? "yes" : "no");
    } else if (strcmp(words[0], "clear") == 0) {
        answer(fb_storage_clear_all() ? "yes" : "no");
    } else if (strcmp(words[0], "cut") == 0 && count == 4) {
        /* A save that runs into the power cut: the test kills the board
         * while this is in flight, at an arbitrary point. */
        printf("= saving\n");
        fflush(stdout);
        answer(fb_storage_save(words[1], "a", words[2], "b", words[3]) ? "yes" : "no");
    } else if (strcmp(words[0], "forget") == 0 && count == 2) {
        answer(fb_storage_save(words[1], "a", NULL, "b", NULL) ? "yes" : "no");
    } else if (strcmp(words[0], "load") == 0 && count == 2) {
        char a[65], b[65], both[132];
        bool found = fb_storage_load(words[1], "a", a, sizeof(a)) &&
                     fb_storage_load(words[1], "b", b, sizeof(b));
        snprintf(both, sizeof(both), "%s %s", a, b);
        answer(found ? both : "nothing");
    } else {
        answer("?");
    }
}

void app_main(void) {
    char line[200];
    size_t have = 0;
    answer("started");
    for (;;) {
        int got = getchar();
        if (got == EOF) {
            vTaskDelay(1);
        } else if (got != '\n' && got != '\r') {
            if (have < sizeof(line) - 1) line[have++] = (char)got;
        } else {
            line[have] = '\0';
            have = 0;
            obey(line);
        }
    }
}
