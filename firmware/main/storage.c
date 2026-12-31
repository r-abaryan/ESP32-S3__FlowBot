/* What the board keeps over a restart - see storage.h. */
#include "storage.h"

#include <stdint.h>
#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "storage";

#define SPACE "flowbot"
/* A record: this byte, then both texts with their end marks. A later layout
 * gets another number, and this program then finds nothing it knows. */
#define LAYOUT 1
#define RECORD_MAX 256

bool fb_storage_open(void) {
    esp_err_t error = nvs_flash_init();
    if (error != ESP_OK) ESP_LOGE(TAG, "cannot be opened: %s", esp_err_to_name(error));
    return error == ESP_OK;
}

bool fb_storage_save(const char *name, const char *first, const char *second) {
    uint8_t record[RECORD_MAX] = {LAYOUT};
    size_t first_size = strlen(first) + 1, second_size = strlen(second) + 1;
    if (1 + first_size + second_size > sizeof(record)) return false;
    memcpy(record + 1, first, first_size);
    memcpy(record + 1 + first_size, second, second_size);

    nvs_handle_t nvs;
    esp_err_t error = nvs_open(SPACE, NVS_READWRITE, &nvs);
    if (error == ESP_OK) {
        /* NVS writes the new record before it gives up the old one. */
        error = nvs_set_blob(nvs, name, record, 1 + first_size + second_size);
        if (error == ESP_OK) error = nvs_commit(nvs);
        nvs_close(nvs);
    }
    if (error != ESP_OK) ESP_LOGE(TAG, "%s is not saved: %s", name, esp_err_to_name(error));
    return error == ESP_OK;
}

bool fb_storage_load(const char *name, char *first, size_t first_cap,
                     char *second, size_t second_cap) {
    first[0] = second[0] = '\0';
    uint8_t record[RECORD_MAX];
    size_t size = sizeof(record);
    nvs_handle_t nvs;
    if (nvs_open(SPACE, NVS_READONLY, &nvs) != ESP_OK) return false;
    esp_err_t error = nvs_get_blob(nvs, name, record, &size);
    nvs_close(nvs);
    if (error != ESP_OK || size < 3 || record[0] != LAYOUT || record[size - 1] != '\0')
        return false;

    const char *texts = (const char *)record + 1;
    size_t first_size = strlen(texts) + 1;
    if (1 + first_size >= size) return false; /* the second is missing */
    size_t second_size = strlen(texts + first_size) + 1;
    if (1 + first_size + second_size != size || first_size > first_cap ||
        second_size > second_cap)
        return false;
    memcpy(first, texts, first_size);
    memcpy(second, texts + first_size, second_size);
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
