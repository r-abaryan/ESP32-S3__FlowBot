/* Does what ../../test_storage_on_chip.py types, and answers "= ...". */
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "storage.h"

static void answer(const char *text) {
    printf("= %s\n", text);
    fflush(stdout);
}
static void answer_if(bool done) { answer(done ? "yes" : "no"); }

/* Saves the two pairs in turn until the power is cut. It says so after the
 * first of each, so that no cut can come before the saving. */
static void save_for_ever(char *words[]) {
    for (unsigned turn = 0;; turn++) {
        const char *const *pair = (const char *const *)&words[2 + 2 * (turn % 2)];
        bool saved = fb_storage_save(words[1], pair[0], pair[1]);
        if (!saved) answer("not saved");
        if (turn == 1) answer("saving");
    }
}

static void obey(char *line) {
    char *words[6] = {0};
    int count = 0;
    for (char *word = strtok(line, " "); word && count < 6; word = strtok(NULL, " "))
        words[count++] = word;
    if (count == 0) return;
    if (strcmp(words[0], "open") == 0) {
        answer_if(fb_storage_open());
    } else if (strcmp(words[0], "save") == 0 && count == 4) {
        answer_if(fb_storage_save(words[1], words[2], words[3]));
    } else if (strcmp(words[0], "churn") == 0 && count == 6) {
        save_for_ever(words);
    } else if (strcmp(words[0], "forget") == 0 && count == 2) {
        answer_if(fb_storage_forget(words[1]));
    } else if (strcmp(words[0], "erase") == 0) {
        answer_if(fb_storage_erase());
    } else if (strcmp(words[0], "load") == 0 && count == 2) {
        char first[65], second[65], both[132];
        bool found = fb_storage_load(words[1], first, sizeof(first), second, sizeof(second));
        snprintf(both, sizeof(both), "%s %s", first, second);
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
