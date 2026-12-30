/* What the board keeps over a restart - see storage.h. */
#include "storage.h"

#include <stdint.h>

#include "esp_efuse.h"
#include "esp_log.h"
#include "esp_random.h"
#include "mbedtls/platform_util.h"
#include "nvs.h"
#include "nvs_flash.h"

#if !CONFIG_NVS_ENCRYPTION || !CONFIG_NVS_SEC_KEY_PROTECT_USING_HMAC
#error "Without encryption nothing may be saved: see sdkconfig.defaults, or delete an old sdkconfig"
#endif

#define KEY_SLOT ((esp_efuse_block_t)(EFUSE_BLK_KEY0 + CONFIG_NVS_SEC_HMAC_EFUSE_KEY_ID))
#define KEY_BYTES 32

static const char *TAG = "storage";

/* Not nvs_flash_init(): that makes the key by itself, at the first start. */
static bool open_encrypted(void) {
    nvs_sec_cfg_t keys = {0};
    esp_err_t error = nvs_flash_read_security_cfg_v2(nvs_flash_get_default_security_scheme(), &keys);
    if (error == ESP_OK) error = nvs_flash_secure_init(&keys);
    mbedtls_platform_zeroize(&keys, sizeof(keys));
    if (error != ESP_OK) ESP_LOGE(TAG, "cannot be opened: %s", esp_err_to_name(error));
    return error == ESP_OK;
}

fb_storage_t fb_storage_open(void) {
    if (esp_efuse_key_block_unused(KEY_SLOT)) return FB_STORAGE_NEW;
    return open_encrypted() ? FB_STORAGE_READY : FB_STORAGE_FAILED;
}

bool fb_storage_make_key(void) {
    if (!esp_efuse_key_block_unused(KEY_SLOT)) return false;
    esp_err_t error = nvs_flash_erase();
    if (error == ESP_OK) {
        uint8_t key[KEY_BYTES];
        esp_fill_random(key, sizeof(key));
        error = esp_efuse_write_key(KEY_SLOT, ESP_EFUSE_KEY_PURPOSE_HMAC_UP, key, sizeof(key));
        mbedtls_platform_zeroize(key, sizeof(key));
    }
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "the key cannot be made: %s", esp_err_to_name(error));
        return false;
    }
    return open_encrypted();
}

bool fb_storage_load(const char *space, const char *name, char *value, size_t cap) {
    nvs_handle_t nvs;
    if (nvs_open(space, NVS_READONLY, &nvs) != ESP_OK) return false;
    bool found = nvs_get_str(nvs, name, value, &cap) == ESP_OK;
    nvs_close(nvs);
    return found;
}

bool fb_storage_save(const char *space, const char *name, const char *value,
                     const char *name2, const char *value2) {
    nvs_handle_t nvs;
    if (nvs_open(space, NVS_READWRITE, &nvs) != ESP_OK) return false;
    bool saved = nvs_erase_all(nvs) == ESP_OK;
    if (saved && value)
        saved = nvs_set_str(nvs, name, value) == ESP_OK &&
                nvs_set_str(nvs, name2, value2) == ESP_OK;
    saved = saved && nvs_commit(nvs) == ESP_OK;
    nvs_close(nvs);
    if (!saved) ESP_LOGE(TAG, "could not save %s", space);
    return saved;
}
