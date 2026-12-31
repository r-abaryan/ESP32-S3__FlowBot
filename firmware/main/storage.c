/* What the board keeps over a restart - see storage.h. */
#include "storage.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "storage";

#define SPACE "flowbot"
/* A record is one text: "1:", the length of the first text, ":", then both
 * texts. A later layout gets another number, and this program then finds
 * nothing it knows.
 *
 * Not a blob: when the power is cut while a blob is replaced, ESP-IDF 5.3.2
 * can lose the old one and the new one. It takes the old data for a copy of
 * the new (Page::mLoadEntryTable), and the new has no index yet. */
#define LAYOUT "1:"
#define RECORD_MAX 256

bool fb_storage_open(void) {
    esp_err_t error = nvs_flash_init();
    if (error != ESP_OK) ESP_LOGE(TAG, "cannot be opened: %s", esp_err_to_name(error));
    return error == ESP_OK;
}

bool fb_storage_save(const char *name, const char *first, const char *second) {
    char record[RECORD_MAX];
    int length = snprintf(record, sizeof(record), LAYOUT "%u:%s%s",
                          (unsigned)strlen(first), first, second);
    if (length < 0 || (size_t)length >= sizeof(record)) return false;

    nvs_handle_t nvs;
    esp_err_t error = nvs_open(SPACE, NVS_READWRITE, &nvs);
    if (error == ESP_OK) {
        /* NVS writes the new text before it gives up the old one. */
        error = nvs_set_str(nvs, name, record);
        if (error == ESP_OK) error = nvs_commit(nvs);
        nvs_close(nvs);
    }
    if (error != ESP_OK) ESP_LOGE(TAG, "%s is not saved: %s", name, esp_err_to_name(error));
    return error == ESP_OK;
}

bool fb_storage_load(const char *name, char *first, size_t first_cap,
                     char *second, size_t second_cap) {
    first[0] = second[0] = '\0';
    char record[RECORD_MAX];
    size_t size = sizeof(record);
    nvs_handle_t nvs;
    if (nvs_open(SPACE, NVS_READONLY, &nvs) != ESP_OK) return false;
    esp_err_t error = nvs_get_str(nvs, name, record, &size);
    nvs_close(nvs);
    if (error != ESP_OK || strncmp(record, LAYOUT, strlen(LAYOUT)) != 0) return false;

    char *texts;
    unsigned long first_length = strtoul(record + strlen(LAYOUT), &texts, 10);
    if (*texts++ != ':' || first_length > strlen(texts) || first_length >= first_cap ||
        strlen(texts + first_length) >= second_cap)
        return false;
    memcpy(first, texts, first_length);
    first[first_length] = '\0';
    strcpy(second, texts + first_length);
    return true;
}

bool fb_storage_forget(const char *name) {
    nvs_handle_t nvs;
    if (nvs_open(SPACE, NVS_READWRITE, &nvs) != ESP_OK) return false;
    esp_err_t error = nvs_erase_key(nvs, name);
    if (error == ESP_OK) error = nvs_commit(nvs);
    nvs_close(nvs);
    return error == ESP_OK || error == ESP_ERR_NVS_NOT_FOUND;
}

bool fb_storage_erase(void) {
    /* Not nvs_erase_all(): that only marks the values as erased, and they
     * stay readable in the flash. */
    esp_err_t error = nvs_flash_deinit();
    if (error == ESP_OK) error = nvs_flash_erase();
    if (error != ESP_OK) ESP_LOGE(TAG, "cannot be erased: %s", esp_err_to_name(error));
    return error == ESP_OK;
}
