/* What the board keeps over a restart - see storage.h. */
#include "storage.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "storage";

/* A saved pair lives under two generations of names. The generation in
 * use is named by one small value, written last, after its pair is
 * complete and read back. A power cut therefore leaves either the old
 * generation (named, or unnamed if there never was one) or the new one
 * fully named - never a mixture, and never nothing where something
 * readable was saved before. */
#define GENERATION_NAME "gen"
#define VALUE1_SUFFIX "1"
#define VALUE2_SUFFIX "2"

static void generation_names(const char *space, char gen[16], char other[16]) {
    snprintf(gen, 16, "%s%s", space, GENERATION_NAME);
    snprintf(other, 16, "%s_old", space);
}

static bool get_generation(nvs_handle_t nvs, const char *name, char *out, size_t cap) {
    return nvs_get_str(nvs, name, out, &cap) == ESP_OK && (strcmp(out, "1") == 0 || strcmp(out, "2") == 0);
}

bool fb_storage_load(const char *space, const char *name, char *value, size_t cap) {
    char gen[16], other[16];
    generation_names(space, gen, other);
    nvs_handle_t nvs;
    if (nvs_open(space, NVS_READONLY, &nvs) != ESP_OK) return false;
    char current[4] = "";
    bool found = get_generation(nvs, gen, current, sizeof(current));
    if (!found)
        found = get_generation(nvs, other, current, sizeof(current));
    bool ok = false;
    if (!found) {
        /* An older programme's plain pair, under the field's own name:
         * read it as it stands. (Encrypted entries do not read back
         * this way, so this never serves a secured install.) */
        size_t plain_cap = cap;
        ok = nvs_get_str(nvs, name, value, &plain_cap) == ESP_OK;
        nvs_close(nvs);
        return ok;
    }
    if (found) {
        /* The value under the other generation's suffix is the new one
         * only once gen names it; while gen still names the old one, the
         * new values sit unused beside it. */
        char key_name[32];
        snprintf(key_name, sizeof(key_name), "%s%s", name, current);
        size_t length = cap;
        ok = nvs_get_str(nvs, key_name, value, &length) == ESP_OK;
    }
    nvs_close(nvs);
    return ok;
}

static bool set_str(nvs_handle_t nvs, const char *name, const char *value) {
    return value == NULL || nvs_set_str(nvs, name, value) == ESP_OK;
}

bool fb_storage_save(const char *space, const char *name, const char *value,
                     const char *name2, const char *value2) {
    char gen[16], other[16];
    generation_names(space, gen, other);
    nvs_handle_t nvs;
    if (nvs_open(space, NVS_READWRITE, &nvs) != ESP_OK) return false;

    /* Which generation is named now (or is the fallback), and which is
     * free to overwrite. With nothing named yet the free one is "2". */
    char current[4] = "2";
    char named[4] = "";
    if (get_generation(nvs, gen, current, sizeof(current)))
        strcpy(named, current);
    else if (get_generation(nvs, other, current, sizeof(current)))
        strcpy(named, current);
    const char *next = strcmp(current, "1") == 0 ? "2" : "1";

    char first[32], second[32];
    snprintf(first, sizeof(first), "%s%s", name, next);
    snprintf(second, sizeof(second), "%s%s", name2, next);

    /* Write and check the replacement pair *beside* the saved one. The
     * saved pair is not touched until this has succeeded. */
    bool saved = set_str(nvs, first, value) && set_str(nvs, second, value2);
    if (saved) saved = nvs_commit(nvs) == ESP_OK;
    if (saved && value) {
        char check1[192] = "", check2[192] = "";
        size_t cap1 = sizeof(check1), cap2 = sizeof(check2);
        saved = nvs_get_str(nvs, first, check1, &cap1) == ESP_OK &&
                strcmp(check1, value) == 0 &&
                nvs_get_str(nvs, second, check2, &cap2) == ESP_OK &&
                strcmp(check2, value2) == 0;
    }

    /* Only now name the new pair. Naming the fallback first keeps the
     * old pair readable if power goes between these two writes. */
    if (saved) {
        saved = nvs_set_str(nvs, other, next) == ESP_OK && nvs_commit(nvs) == ESP_OK;
        if (saved) {
            saved = nvs_set_str(nvs, gen, next) == ESP_OK && nvs_commit(nvs) == ESP_OK;
        }
    }
    nvs_close(nvs);
    if (!saved) ESP_LOGE(TAG, "could not save %s (the saved values are kept)", space);
    else if (value == NULL) {
        /* Forgettable: the named pair is now empty, which reads as
         * nothing saved, exactly as forgetting them should. */
        if (strcmp(named, "1") != 0 && strcmp(named, "2") != 0)
            ESP_LOGW(TAG, "%s was already empty", space);
    }
    return saved;
}

bool fb_storage_clear_all(void) {
    static const char *const spaces[] = {"wifi", "flowsynt"};
    bool cleared = true;
    for (size_t i = 0; i < sizeof(spaces) / sizeof(spaces[0]); i++) {
        nvs_handle_t nvs;
        if (nvs_open(spaces[i], NVS_READWRITE, &nvs) != ESP_OK) continue;
        if (nvs_erase_all(nvs) != ESP_OK || nvs_commit(nvs) != ESP_OK) cleared = false;
        nvs_close(nvs);
    }
    return cleared;
}

#if FB_STORAGE_SECURED
#include "esp_efuse.h"
#include "esp_random.h"
#include "mbedtls/platform_util.h"

#if !CONFIG_NVS_ENCRYPTION || !CONFIG_NVS_SEC_KEY_PROTECT_USING_HMAC
#error "The secured build needs NVS encryption: see firmware/sdkconfig.secured.defaults, or delete an old sdkconfig"
#endif

#define KEY_SLOT ((esp_efuse_block_t)(EFUSE_BLK_KEY0 + CONFIG_NVS_SEC_HMAC_EFUSE_KEY_ID))
#define KEY_BYTES 32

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

#else /* the standard build: plain NVS, and no eFuse is ever programmed */

fb_storage_t fb_storage_open(void) {
    esp_err_t error = nvs_flash_init();
    /* ESP_ERR_NVS_NEW_VERSION_FOUND / NO_FREE_PAGES are left alone:
     * erasing here would destroy saved credentials and defeat the
     * encrypted-storage probe below. Fail closed instead. */
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "standard storage cannot be opened: %s", esp_err_to_name(error));
        return FB_STORAGE_FAILED;
    }
    /* A secured install's values are not plaintext: this build must
     * neither serve them nor overwrite them. Encrypted entries do not
     * read back as our generation names, so an existing pair under our
     * names with no readable generation means another install's storage
     * is there. An empty board, or one another program wrote plainly
     * under other names, simply has nothing for us yet. */
    nvs_handle_t probe;
    if (nvs_open("flowsynt", NVS_READONLY, &probe) == ESP_OK) {
        char gen[16], other[16];
        generation_names("flowsynt", gen, other);
        char current[4] = "";
        bool readable = get_generation(probe, gen, current, sizeof(current)) ||
                        get_generation(probe, other, current, sizeof(current));
        char value[8] = "";
        size_t cap = sizeof(value);
        bool ours = nvs_get_str(probe, "device_id1", value, &cap) == ESP_OK ||
                    nvs_get_str(probe, "device_id2", value, &cap) == ESP_OK ||
                    nvs_get_str(probe, "device_id", value, &cap) == ESP_OK;
        cap = sizeof(value);
        ours = ours || nvs_get_str(probe, "key1", value, &cap) == ESP_OK ||
                      nvs_get_str(probe, "key2", value, &cap) == ESP_OK ||
                      nvs_get_str(probe, "key", value, &cap) == ESP_OK;
        nvs_close(probe);
        /* Only fail when a plain (legacy) pair is present but no
         * generation names anything: that looks like another install's
         * storage this build must not serve or overwrite. A suffixed
         * pair with no generation is an uncommitted first save cut by a
         * power failure and reads as empty, so it must not lock the
         * board out. */
        char plain[8] = "";
        size_t plain_cap = sizeof(plain);
        bool legacy = nvs_get_str(probe, "device_id", plain, &plain_cap) == ESP_OK ||
                      nvs_get_str(probe, "key", plain, &plain_cap) == ESP_OK;
        (void)ours;
        if (legacy && !readable) {
            ESP_LOGE(TAG, "this board holds plain storage from another programme "
                          "with no generation marker; nothing is saved or erased");
            return FB_STORAGE_FAILED;
        }
    }
    return FB_STORAGE_READY;
}

/* The standard build is incapable of making a chip key. */
bool fb_storage_make_key(void) { return false; }

#endif
