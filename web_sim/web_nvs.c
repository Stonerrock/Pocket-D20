#include "nvs.h"
#include "highscores.h"

#include <emscripten.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_HANDLES 16

typedef struct {
    int used;
    char ns[32];
} NvsSlot;

static NvsSlot s_slots[MAX_HANDLES];
static uint32_t s_it_dummy = 0;

EM_JS(int, js_ls_has_ns, (const char *ns_c), {
    try {
        const prefix = "pd20_nvs:" + UTF8ToString(ns_c) + ":";
        for (let i = 0; i < window.localStorage.length; i++) {
            const k = window.localStorage.key(i);
            if (k && k.startsWith(prefix)) return 1;
        }
    } catch (e) {}
    return 0;
});

EM_JS(void, js_ls_erase_ns, (const char *ns_c), {
    try {
        const prefix = "pd20_nvs:" + UTF8ToString(ns_c) + ":";
        const toDel = [];
        for (let i = 0; i < window.localStorage.length; i++) {
            const k = window.localStorage.key(i);
            if (k && k.startsWith(prefix)) toDel.push(k);
        }
        for (const k of toDel) window.localStorage.removeItem(k);
    } catch (e) {}
});

EM_JS(int, js_ls_get_num, (const char *full_key, int *out_val), {
    try {
        const v = window.localStorage.getItem(UTF8ToString(full_key));
        if (v === null) return 0;
        const n = parseInt(v, 10);
        if (isNaN(n)) return 0;
        setValue(out_val, n | 0, 'i32');
        return 1;
    } catch (e) {
        return 0;
    }
});

EM_JS(void, js_ls_set_num, (const char *full_key, int val), {
    try {
        window.localStorage.setItem(UTF8ToString(full_key), String(val >>> 0));
    } catch (e) {}
});

EM_JS(void, js_ls_set_blob, (const char *full_key, const uint8_t *ptr, int len), {
    try {
        let bin = "";
        for (let i = 0; i < len; i++) {
            bin += String.fromCharCode(HEAPU8[ptr + i]);
        }
        window.localStorage.setItem(UTF8ToString(full_key), btoa(bin));
    } catch (e) {}
});

EM_JS(int, js_ls_get_blob, (const char *full_key, uint8_t *out, int max_len), {
    try {
        const s = window.localStorage.getItem(UTF8ToString(full_key));
        if (s === null) return -1;
        const bin = atob(s);
        const n = Math.min(bin.length, max_len);
        for (let i = 0; i < n; i++) {
            HEAPU8[out + i] = bin.charCodeAt(i);
        }
        return bin.length;
    } catch (e) {
        return -1;
    }
});

static void make_key(char *dst, size_t cap, nvs_handle_t h, const char *key) {
    snprintf(dst, cap, "pd20_nvs:%s:%s", s_slots[h - 1].ns, key ? key : "");
}

esp_err_t nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *out) {
    (void)mode;
    if (!ns || !out) return ESP_ERR_INVALID_ARG;
    for (int i = 0; i < MAX_HANDLES; i++) {
        if (!s_slots[i].used) {
            s_slots[i].used = 1;
            snprintf(s_slots[i].ns, sizeof(s_slots[i].ns), "%s", ns);
            *out = (nvs_handle_t)(i + 1);
            return ESP_OK;
        }
    }
    return ESP_ERR_NO_MEM;
}

void nvs_close(nvs_handle_t h) {
    if (h >= 1 && h <= MAX_HANDLES) {
        s_slots[h - 1].used = 0;
    }
}

esp_err_t nvs_get_u8(nvs_handle_t h, const char *key, uint8_t *out) {
    if (h < 1 || h > MAX_HANDLES || !s_slots[h - 1].used || !key || !out) return ESP_ERR_INVALID_ARG;
    char fk[96];
    make_key(fk, sizeof(fk), h, key);
    int v = 0;
    if (!js_ls_get_num(fk, &v)) return ESP_ERR_NVS_NOT_FOUND;
    *out = (uint8_t)(v & 0xFF);
    return ESP_OK;
}

esp_err_t nvs_set_u8(nvs_handle_t h, const char *key, uint8_t val) {
    if (h < 1 || h > MAX_HANDLES || !s_slots[h - 1].used || !key) return ESP_ERR_INVALID_ARG;
    char fk[96];
    make_key(fk, sizeof(fk), h, key);
    js_ls_set_num(fk, (int)val);
    return ESP_OK;
}

esp_err_t nvs_get_u16(nvs_handle_t h, const char *key, uint16_t *out) {
    if (h < 1 || h > MAX_HANDLES || !s_slots[h - 1].used || !key || !out) return ESP_ERR_INVALID_ARG;
    char fk[96];
    make_key(fk, sizeof(fk), h, key);
    int v = 0;
    if (!js_ls_get_num(fk, &v)) return ESP_ERR_NVS_NOT_FOUND;
    *out = (uint16_t)(v & 0xFFFF);
    return ESP_OK;
}

esp_err_t nvs_set_u16(nvs_handle_t h, const char *key, uint16_t val) {
    if (h < 1 || h > MAX_HANDLES || !s_slots[h - 1].used || !key) return ESP_ERR_INVALID_ARG;
    char fk[96];
    make_key(fk, sizeof(fk), h, key);
    js_ls_set_num(fk, (int)val);
    return ESP_OK;
}

esp_err_t nvs_get_u32(nvs_handle_t h, const char *key, uint32_t *out) {
    if (h < 1 || h > MAX_HANDLES || !s_slots[h - 1].used || !key || !out) return ESP_ERR_INVALID_ARG;
    char fk[96];
    make_key(fk, sizeof(fk), h, key);
    int v = 0;
    if (!js_ls_get_num(fk, &v)) return ESP_ERR_NVS_NOT_FOUND;
    *out = (uint32_t)v;
    return ESP_OK;
}

esp_err_t nvs_set_u32(nvs_handle_t h, const char *key, uint32_t val) {
    if (h < 1 || h > MAX_HANDLES || !s_slots[h - 1].used || !key) return ESP_ERR_INVALID_ARG;
    char fk[96];
    make_key(fk, sizeof(fk), h, key);
    js_ls_set_num(fk, (int)val);
    return ESP_OK;
}

esp_err_t nvs_get_blob(nvs_handle_t h, const char *key, void *out, size_t *len) {
    if (h < 1 || h > MAX_HANDLES || !s_slots[h - 1].used || !key || !len) return ESP_ERR_INVALID_ARG;
    char fk[96];
    make_key(fk, sizeof(fk), h, key);
    int n = js_ls_get_blob(fk, (uint8_t *)out, out ? (int)(*len) : 0);
    if (n < 0) return ESP_ERR_NVS_NOT_FOUND;
    *len = (size_t)n;
    return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle_t h, const char *key, const void *data, size_t len) {
    if (h < 1 || h > MAX_HANDLES || !s_slots[h - 1].used || !key) return ESP_ERR_INVALID_ARG;
    char fk[96];
    make_key(fk, sizeof(fk), h, key);
    js_ls_set_blob(fk, (const uint8_t *)data, (int)len);
    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t h) {
    (void)h;
    return ESP_OK;
}

esp_err_t nvs_erase_all(nvs_handle_t h) {
    if (h < 1 || h > MAX_HANDLES || !s_slots[h - 1].used) return ESP_ERR_INVALID_ARG;
    js_ls_erase_ns(s_slots[h - 1].ns);
    return ESP_OK;
}

esp_err_t nvs_entry_find(const char *part, const char *ns, nvs_type_t type, nvs_iterator_t *out_it) {
    (void)part;
    (void)type;
    if (!ns || !out_it) return ESP_ERR_INVALID_ARG;
    if (js_ls_has_ns(ns)) {
        *out_it = &s_it_dummy;
        return ESP_OK;
    }
    *out_it = NULL;
    return ESP_ERR_NVS_NOT_FOUND;
}

void nvs_release_iterator(nvs_iterator_t it) {
    (void)it;
}

/* ============================================================================
 * CLOUD-HIGHSCORE-BRIDGE (WASM <-> Cloudflare Workers D1)
 * ========================================================================== */

static HsTable s_cloud_hs;

EM_JS(void, js_on_hs_submit, (const char *ns_c, const char *name_c, uint32_t score, uint32_t meta), {
    try {
        if (typeof window.pocketOnHighscoreSubmit === "function") {
            window.pocketOnHighscoreSubmit(UTF8ToString(ns_c), UTF8ToString(name_c), score >>> 0, meta >>> 0);
        }
    } catch (e) {}
});

void pocket_web_on_hs_submit(const char *nvs_ns, const char *name4, uint32_t score, uint16_t meta) {
    if (!nvs_ns || !name4 || score == 0u) return;
    js_on_hs_submit(nvs_ns, name4, score, (uint32_t)meta);
}

EMSCRIPTEN_KEEPALIVE void pocket_web_hs_begin(void) {
    memset(&s_cloud_hs, 0, sizeof(s_cloud_hs));
}

EMSCRIPTEN_KEEPALIVE void pocket_web_hs_add(const char *name4, uint32_t score, uint16_t meta) {
    if (s_cloud_hs.count >= HS_MAX_ENTRIES || score == 0u) return;
    HsEntry *e = &s_cloud_hs.entries[s_cloud_hs.count++];
    memset(e, 0, sizeof(*e));
    for (int i = 0; i < 4; i++) {
        e->name[i] = (name4 && name4[i] != '\0') ? name4[i] : ' ';
    }
    e->name[4] = '\0';
    e->score = score;
    e->meta = meta;
}

EMSCRIPTEN_KEEPALIVE void pocket_web_hs_commit(const char *ns) {
    if (!ns || ns[0] == '\0') return;
    hs_save(ns, &s_cloud_hs);
}
