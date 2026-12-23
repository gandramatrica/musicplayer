#include "MusicBt.hpp"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "bsp_board_extra.h"
#include "bt_classic.h"
#include "esp_hosted_cyberdeck.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "le_audio.h"
#include "nvs.h"

extern const uint8_t c6_image_start[] asm("_binary_network_adapter_bin_start");
extern const uint8_t c6_image_end[] asm("_binary_network_adapter_bin_end");

static const char *TAG = "MusicBt";
static constexpr size_t BOND_MAX = 512;

enum music_bt_cmd_t : uint8_t {
    MUSIC_BT_SCAN = 1,
    MUSIC_BT_CONNECT,
    MUSIC_BT_RECONNECT,
    MUSIC_BT_DISCONNECT,
    MUSIC_BT_FORGET,
    MUSIC_BT_CLEAR,
    MUSIC_BT_INSTALL_C6,
    MUSIC_BT_AUTO,
};

typedef struct {
    music_bt_cmd_t cmd;
    int index;
    bt_classic_device_t dev;
    bool have_dev;
} music_bt_msg_t;

static QueueHandle_t s_q = NULL;
static SemaphoreHandle_t s_lock = NULL;
static SemaphoreHandle_t s_bond_lock = NULL;
static QueueHandle_t s_bond_q = NULL;
static uint8_t s_bond[BOND_MAX];
static size_t s_bond_len = 0;
static bool s_started = false;
static bool s_bt_ready = false;
static bool s_scanning = false;
static bool s_busy = false;
static int s_c6_pct = -1;
static char s_status[96] = "Bluetooth indul...";
static bt_classic_device_t s_found[MUSIC_BT_MAX_DEVICES];
static int s_found_count = 0;
static constexpr int SEEN_MAX = 6;
static bt_classic_device_t s_seen[SEEN_MAX];
static int s_seen_count = 0;
static bool s_seen_dirty = false;
static bt_classic_device_t s_pending_dev = {};
static bool s_pending_connect = false;
static TickType_t s_connect_request_tick = 0;
static bool s_hold_auto = false;

static void music_bt_set_status(const char *text);
static void music_bt_post(music_bt_cmd_t cmd, int index);
static void music_bt_post_dev(music_bt_cmd_t cmd, const bt_classic_device_t *dev);
static bool music_bt_copy_index(int index, bt_classic_device_t *out);
static void music_bt_connect_dev(const bt_classic_device_t *chosen);
static bool music_bt_is_connected(void);
static bool music_bt_has_bond(void);
static void music_bt_log_fail(const char *what, esp_err_t err);
static void music_bt_merge_known_locked(void);
static void music_bt_rebuild_list_locked(const bt_classic_device_t *scan, int n);
static void music_bt_remember_found_locked(void);
static void music_bt_live_merge_locked(void);
static void music_bt_drop_seen_locked(const uint8_t addr[6]);
static void music_bt_clear_list_locked(void);
static void seen_store_load(void);
static void seen_store_save_if_dirty(void);

static void music_bt_set_status(const char *text)
{
    if (s_lock != NULL) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    snprintf(s_status, sizeof(s_status), "%s", text ? text : "");
    if (s_lock != NULL) {
        xSemaphoreGive(s_lock);
    }
}

static esp_err_t music_bt_finish_connect(void)
{
    esp_err_t start = bt_classic_start();
    if (start != ESP_OK) {
        ESP_LOGW(TAG, "stream start failed: %s", esp_err_to_name(start));
        music_bt_log_fail("start", start);
        return start;
    }

    music_bt_set_volume(bsp_extra_codec_volume_get());

    bt_classic_status_t st = {};
    bt_classic_get_status(&st);
    char text[96];
    snprintf(text, sizeof(text), "Kapcsolodva: %s", st.peer_name[0] ? st.peer_name : "BT");
    music_bt_set_status(text);
    ESP_LOGI(TAG, "connected %s, %lu Hz", st.peer_name, (unsigned long)st.sample_rate);
    return ESP_OK;
}

static esp_err_t music_bt_reconnect_now(void)
{
    esp_err_t err = ESP_FAIL;
    music_bt_set_status("Ujrakapcsolodas...");
    err = bt_classic_connect_bonded();
    if (err == ESP_OK) {
        err = music_bt_finish_connect();
        if (err == ESP_OK) {
            return ESP_OK;
        }
    } else {
        music_bt_log_fail("reconnect", err);
    }
    ESP_LOGW(TAG, "reconnect failed: %s", esp_err_to_name(err));
    return err;
}

static void music_bt_log_fail(const char *what, esp_err_t err)
{
    ESP_LOGW(TAG, "%s: %s", what, esp_err_to_name(err));
    char *lmp = (char *)heap_caps_malloc(1600, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    char *l2 = (char *)heap_caps_malloc(4500, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (lmp != NULL) {
        bt_classic_lmp_trace_text(lmp, 1600);
        ESP_LOGW(TAG, "LMP %s", lmp);
        heap_caps_free(lmp);
    }
    if (l2 != NULL) {
        bt_classic_l2cap_trace_text(l2, 4500);
        ESP_LOGW(TAG, "L2CAP %s", l2);
        heap_caps_free(l2);
    }
}

static int kv_get(void *, const char *key, uint8_t *buf, size_t buf_size, size_t *out_len)
{
    if (key == NULL || buf == NULL || out_len == NULL || strcmp(key, "bt.classic_bond") != 0 || s_bond_lock == NULL) {
        return -1;
    }
    xSemaphoreTake(s_bond_lock, portMAX_DELAY);
    if (s_bond_len == 0 || s_bond_len > buf_size) {
        xSemaphoreGive(s_bond_lock);
        return -1;
    }
    memcpy(buf, s_bond, s_bond_len);
    *out_len = s_bond_len;
    xSemaphoreGive(s_bond_lock);
    return 0;
}

static int kv_set(void *, const char *key, const uint8_t *val, size_t len)
{
    if (key == NULL || val == NULL || len == 0 || len > BOND_MAX || strcmp(key, "bt.classic_bond") != 0 || s_bond_lock == NULL) {
        return -1;
    }
    xSemaphoreTake(s_bond_lock, portMAX_DELAY);
    memcpy(s_bond, val, len);
    s_bond_len = len;
    xSemaphoreGive(s_bond_lock);
    if (s_bond_q != NULL) {
        uint8_t flag = 1;
        xQueueSend(s_bond_q, &flag, 0);
    }
    return 0;
}

static int kv_erase(void *, const char *key)
{
    if (key == NULL || strcmp(key, "bt.classic_bond") != 0 || s_bond_lock == NULL) {
        return -1;
    }
    xSemaphoreTake(s_bond_lock, portMAX_DELAY);
    s_bond_len = 0;
    memset(s_bond, 0, sizeof(s_bond));
    xSemaphoreGive(s_bond_lock);
    if (s_bond_q != NULL) {
        uint8_t flag = 2;
        xQueueSend(s_bond_q, &flag, 0);
    }
    return 0;
}

static void bond_writer_task(void *)
{
    uint8_t flag = 0;
    for (;;) {
        if (xQueueReceive(s_bond_q, &flag, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        nvs_handle_t handle;
        if (nvs_open("musicbt", NVS_READWRITE, &handle) != ESP_OK) {
            continue;
        }
        if (flag == 2) {
            nvs_erase_key(handle, "classic");
        } else {
            uint8_t tmp[BOND_MAX];
            size_t n = 0;
            xSemaphoreTake(s_bond_lock, portMAX_DELAY);
            n = s_bond_len;
            memcpy(tmp, s_bond, n);
            xSemaphoreGive(s_bond_lock);
            if (n > 0) {
                nvs_set_blob(handle, "classic", tmp, n);
            }
        }
        nvs_commit(handle);
        nvs_close(handle);
    }
}

static void bond_store_init(void)
{
    s_bond_lock = xSemaphoreCreateMutex();
    s_bond_q = xQueueCreate(4, sizeof(uint8_t));
    nvs_handle_t handle;
    if (nvs_open("musicbt", NVS_READONLY, &handle) == ESP_OK) {
        size_t n = BOND_MAX;
        if (nvs_get_blob(handle, "classic", s_bond, &n) == ESP_OK) {
            s_bond_len = n;
        }
        nvs_close(handle);
    }
    seen_store_load();
    xTaskCreate(bond_writer_task, "btbond", 3072, NULL, 3, NULL);
}

static void seen_store_load(void)
{
    nvs_handle_t handle;
    if (nvs_open("musicbt", NVS_READONLY, &handle) != ESP_OK) {
        return;
    }
    size_t n = sizeof(s_seen);
    if (nvs_get_blob(handle, "seen", s_seen, &n) == ESP_OK && n >= sizeof(bt_classic_device_t)) {
        s_seen_count = (int)(n / sizeof(bt_classic_device_t));
        if (s_seen_count > SEEN_MAX) {
            s_seen_count = SEEN_MAX;
        }
    }
    nvs_close(handle);
    ESP_LOGI(TAG, "seen devices loaded: %d", s_seen_count);
    for (int i = 0; i < s_seen_count; i++) {
        ESP_LOGI(TAG, "seen %s", s_seen[i].name[0] ? s_seen[i].name : "BT");
    }
}

static void seen_store_save_if_dirty(void)
{
    if (!s_seen_dirty) {
        return;
    }
    nvs_handle_t handle;
    if (nvs_open("musicbt", NVS_READWRITE, &handle) != ESP_OK) {
        return;
    }
    if (s_seen_count > 0) {
        nvs_set_blob(handle, "seen", s_seen, (size_t)s_seen_count * sizeof(bt_classic_device_t));
    } else {
        nvs_erase_key(handle, "seen");
    }
    nvs_commit(handle);
    nvs_close(handle);
    s_seen_dirty = false;
}

static bool music_bt_list_has_addr_locked(const uint8_t addr[6])
{
    for (int i = 0; i < s_found_count; i++) {
        if (memcmp(s_found[i].addr, addr, 6) == 0) {
            return true;
        }
    }
    return false;
}

static void music_bt_append_device_locked(const bt_classic_device_t *dev)
{
    if (dev == NULL || s_found_count >= MUSIC_BT_MAX_DEVICES || music_bt_list_has_addr_locked(dev->addr)) {
        return;
    }
    s_found[s_found_count++] = *dev;
}

static void music_bt_merge_known_locked(void)
{
    /* Known speakers stay at the top. A powered-on device often stops answering
     * inquiry, but it can still be selected by the address saved last time. */
    for (int i = 0; i < s_seen_count; i++) {
        music_bt_append_device_locked(&s_seen[i]);
    }

    bt_classic_saved_t saved[4];
    int saved_n = bt_classic_saved(saved, 4);
    for (int s = 0; s < saved_n; s++) {
        if (music_bt_list_has_addr_locked(saved[s].addr)) {
            continue;
        }
        bt_classic_device_t d = {};
        memcpy(d.addr, saved[s].addr, 6);
        d.is_audio_sink = true;
        d.rssi = -127;
        snprintf(d.name, sizeof(d.name), "%s", saved[s].name[0] ? saved[s].name : "Mentett BT");
        music_bt_append_device_locked(&d);
    }
}

static void music_bt_rebuild_list_locked(const bt_classic_device_t *scan, int n)
{
    s_found_count = 0;
    music_bt_merge_known_locked();
    for (int i = 0; i < n; i++) {
        if (scan[i].is_audio_sink || scan[i].name[0]) {
            music_bt_append_device_locked(&scan[i]);
        }
    }
}

static void music_bt_remember_found_locked(void)
{
    for (int i = 0; i < s_found_count; i++) {
        if (!s_found[i].is_audio_sink) {
            continue;
        }
        bool bonded = false;
        bt_classic_saved_t saved[4];
        int saved_n = bt_classic_saved(saved, 4);
        for (int s = 0; s < saved_n; s++) {
            if (memcmp(saved[s].addr, s_found[i].addr, 6) == 0) {
                bonded = true;
                break;
            }
        }
        if (bonded) {
            continue;
        }
        int at = -1;
        for (int s = 0; s < s_seen_count; s++) {
            if (memcmp(s_seen[s].addr, s_found[i].addr, 6) == 0) {
                at = s;
                break;
            }
        }
        if (at < 0) {
            if (s_seen_count < SEEN_MAX) {
                at = s_seen_count++;
            } else {
                at = SEEN_MAX - 1;
                memmove(&s_seen[0], &s_seen[1], sizeof(s_seen[0]) * (SEEN_MAX - 1));
            }
        }
        s_seen[at] = s_found[i];
        s_seen_dirty = true;
        ESP_LOGI(TAG, "remembered nearby %s", s_seen[at].name[0] ? s_seen[at].name : "BT");
    }
}

static void music_bt_drop_seen_locked(const uint8_t addr[6])
{
    for (int i = 0; i < s_seen_count; i++) {
        if (memcmp(s_seen[i].addr, addr, 6) != 0) {
            continue;
        }
        if (i + 1 < s_seen_count) {
            memmove(&s_seen[i], &s_seen[i + 1], sizeof(s_seen[0]) * (size_t)(s_seen_count - i - 1));
        }
        s_seen_count--;
        s_seen_dirty = true;
        return;
    }
}

static void music_bt_clear_list_locked(void)
{
    s_found_count = 0;
    s_seen_count = 0;
    memset(s_seen, 0, sizeof(s_seen));
    s_seen_dirty = true;
}

static void music_bt_live_merge_locked(void)
{
    bt_classic_device_t live[16];
    int n = bt_classic_scan_copy(live, 16);
    music_bt_rebuild_list_locked(live, n);
}

static void c6_progress(int pct, void *)
{
    s_c6_pct = pct;
}

static bool music_bt_wait_transport(uint32_t timeout_ms)
{
    uint32_t waited = 0;
    while (waited < timeout_ms) {
        if (esp_hosted_cyberdeck_transport_up()) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(200));
        waited += 200;
    }
    return esp_hosted_cyberdeck_transport_up();
}

static void music_bt_refresh_status_locked(void)
{
    bt_classic_status_t st = {};
    if (s_bt_ready) {
        bt_classic_get_status(&st);
    }

    if (s_c6_pct >= 0 && s_c6_pct < 100) {
        snprintf(s_status, sizeof(s_status), "C6 telepites: %d%%", s_c6_pct);
    } else if (s_c6_pct >= 100) {
        snprintf(s_status, sizeof(s_status), "C6 kesz, ujraindulas...");
    } else if (!s_bt_ready) {
        snprintf(s_status, sizeof(s_status), "Bluetooth nem indult");
    } else if (!st.c6_soft_br_ready) {
        snprintf(s_status, sizeof(s_status), "C6 firmware kell a Bluetoothhoz");
    } else if (s_scanning || st.state == BT_CLASSIC_SCANNING) {
        snprintf(s_status, sizeof(s_status), "Kereses...");
    } else if (st.state == BT_CLASSIC_CONNECTING || st.state == BT_CLASSIC_PAIRING || st.state == BT_CLASSIC_CONFIGURING) {
        snprintf(s_status, sizeof(s_status), "Kapcsolodas: %s", st.peer_name[0] ? st.peer_name : "...");
    } else if (st.state == BT_CLASSIC_READY || st.state == BT_CLASSIC_STREAMING) {
        snprintf(s_status, sizeof(s_status), "Kapcsolodva: %s", st.peer_name[0] ? st.peer_name : "BT");
    } else if (st.bond_name[0]) {
        snprintf(s_status, sizeof(s_status), "Mentett: %s", st.bond_name);
    } else if (s_found_count == 0 && strcmp(s_status, "Nem talaltam Bluetooth eszkozt") == 0) {
        /* keep empty-scan text */
    } else {
        snprintf(s_status, sizeof(s_status), "Nincs Bluetooth kapcsolat");
    }
}

static void music_bt_worker(void *)
{
    if (!music_bt_wait_transport(20000)) {
        if (esp_hosted_cyberdeck_connect(20000) != ESP_OK) {
            music_bt_set_status("C6 SDIO kapcsolat sikertelen");
        }
    }

    if (esp_hosted_cyberdeck_transport_up()) {
        bt_classic_config_t cfg = BT_CLASSIC_CONFIG_DEFAULT();
        cfg.device_name = "JC8012 Zene";
        cfg.kv = {kv_get, kv_set, kv_erase, NULL};
        if (bt_classic_init(&cfg) == ESP_OK) {
            s_bt_ready = true;
            music_bt_set_volume(bsp_extra_codec_volume_get());
            if (!bt_classic_c6_supported()) {
                music_bt_set_status("C6 telepites indul");
                ESP_LOGI(TAG, "C6 firmware missing, automatic install");
                music_bt_post(MUSIC_BT_INSTALL_C6, -1);
            } else {
                seen_store_load();
                xSemaphoreTake(s_lock, portMAX_DELAY);
                music_bt_rebuild_list_locked(NULL, 0);
                for (int i = 0; i < s_found_count; i++) {
                    ESP_LOGI(TAG, "list %s", s_found[i].name[0] ? s_found[i].name : "BT");
                }
                xSemaphoreGive(s_lock);
                music_bt_set_status(s_found_count > 0 ? "Valassz eszkozt, vagy keress" : "Bluetooth keszen all");
                if (music_bt_has_bond()) {
                    s_busy = true;
                    ESP_LOGI(TAG, "auto reconnect last pairing");
                    esp_err_t err = music_bt_reconnect_now();
                    if (err != ESP_OK) {
                        if (err == ESP_ERR_NOT_ALLOWED) {
                            music_bt_set_status("Az eszkoz foglalt, bontsd mashol");
                        } else {
                            music_bt_set_status("Mentett eszkoz nem kapcsolodott");
                        }
                    }
                    s_busy = false;
                }
            }
        } else {
            music_bt_set_status("Bluetooth init hiba");
        }
    }

    music_bt_msg_t msg;
    for (;;) {
        if (xQueueReceive(s_q, &msg, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        if (msg.cmd == MUSIC_BT_INSTALL_C6) {
            if (!esp_hosted_cyberdeck_transport_up() && esp_hosted_cyberdeck_connect(20000) != ESP_OK) {
                music_bt_set_status("C6 telepiteshez nincs kapcsolat");
                continue;
            }
            s_busy = true;
            s_c6_pct = 0;
            music_bt_set_status("C6 telepites indul");
            size_t len = (size_t)(c6_image_end - c6_image_start);
            if (len > 0 && c6_image_start[len - 1] == 0) {
                len--;
            }
            ESP_LOGI(TAG, "C6 install %u bytes", (unsigned)len);
            esp_err_t err = le_audio_c6_install(c6_image_start, len, c6_progress, NULL);
            if (err == ESP_OK) {
                s_c6_pct = 100;
                music_bt_set_status("C6 kesz, ujraindulas...");
                vTaskDelay(pdMS_TO_TICKS(6000));
                esp_restart();
            }
            ESP_LOGE(TAG, "C6 install failed: %s", esp_err_to_name(err));
            s_c6_pct = -1;
            s_busy = false;
            music_bt_set_status("C6 telepites sikertelen");
            continue;
        }

        if (!s_bt_ready) {
            music_bt_set_status("Bluetooth nem indult");
            continue;
        }
        if (!bt_classic_c6_supported()) {
            music_bt_set_status("C6 firmware kell a Bluetoothhoz");
            continue;
        }

        s_busy = true;
        if (msg.cmd == MUSIC_BT_AUTO) {
            if (music_bt_is_connected()) {
                ESP_LOGI(TAG, "auto skipped, already connected");
            } else if (!s_hold_auto && music_bt_has_bond()) {
                ESP_LOGI(TAG, "auto reconnect last pairing");
                esp_err_t err = music_bt_reconnect_now();
                if (err != ESP_OK) {
                    if (err == ESP_ERR_NOT_ALLOWED) {
                        music_bt_set_status("Az eszkoz foglalt, bontsd mashol");
                    } else {
                        music_bt_set_status("Mentett eszkoz nem kapcsolodott");
                    }
                    music_bt_post(MUSIC_BT_SCAN, -1);
                }
            } else {
                music_bt_post(MUSIC_BT_SCAN, -1);
            }
        } else if (msg.cmd == MUSIC_BT_SCAN) {
            if (music_bt_is_connected()) {
                ESP_LOGI(TAG, "scan skipped, already connected");
                s_busy = false;
                continue;
            }
            s_scanning = true;
            xSemaphoreTake(s_lock, portMAX_DELAY);
            music_bt_rebuild_list_locked(NULL, 0);
            xSemaphoreGive(s_lock);
            music_bt_set_status("Kereses...");
            bt_classic_device_t tmp[16];
            /* Name resolve pages the speaker and can take it out of pairing mode. */
            int n = bt_classic_scan(tmp, 16, 10240, false);
            bool scan_failed = n < 0;
            if (n < 0) {
                n = 0;
            }
            xSemaphoreTake(s_lock, portMAX_DELAY);
            for (int i = 0; i < n; i++) {
                ESP_LOGI(TAG, "found %s", tmp[i].name[0] ? tmp[i].name : "BT");
            }
            music_bt_rebuild_list_locked(tmp, n);
            music_bt_remember_found_locked();
            s_scanning = false;
            if (s_found_count == 0) {
                snprintf(s_status, sizeof(s_status), scan_failed ? "Kereses sikertelen" : "Nem talaltam Bluetooth eszkozt");
            } else {
                snprintf(s_status, sizeof(s_status), "%d eszkoz a listaban", s_found_count);
            }
            for (int i = 0; i < s_found_count; i++) {
                ESP_LOGI(TAG, "list %s", s_found[i].name[0] ? s_found[i].name : "BT");
            }
            xSemaphoreGive(s_lock);
            seen_store_save_if_dirty();
            ESP_LOGI(TAG, "scan %d kept %d", n, s_found_count);
            if (s_pending_connect) {
                bt_classic_device_t chosen = s_pending_dev;
                s_pending_connect = false;
                music_bt_connect_dev(&chosen);
            }
        } else if (msg.cmd == MUSIC_BT_CONNECT) {
            bt_classic_device_t chosen = {};
            bool have = false;
            if (msg.have_dev) {
                chosen = msg.dev;
                have = true;
            } else if (s_pending_connect) {
                chosen = s_pending_dev;
                have = true;
            } else {
                have = music_bt_copy_index(msg.index, &chosen);
            }
            s_pending_connect = false;
            if (have) {
                bt_classic_status_t st = {};
                bt_classic_get_status(&st);
                bool already = (st.state == BT_CLASSIC_READY || st.state == BT_CLASSIC_STREAMING) &&
                               memcmp(st.peer_addr, chosen.addr, 6) == 0;
                if (!already) {
                    music_bt_connect_dev(&chosen);
                }
            }
        } else if (msg.cmd == MUSIC_BT_RECONNECT) {
            s_hold_auto = false;
            if (music_bt_is_connected()) {
                ESP_LOGI(TAG, "reconnect skipped, already connected");
            } else {
                esp_err_t err = music_bt_reconnect_now();
                if (err != ESP_OK) {
                    if (err == ESP_ERR_NOT_ALLOWED) {
                        music_bt_set_status("Az eszkoz foglalt, bontsd mashol");
                    } else {
                        music_bt_set_status("Mentett eszkoz nem kapcsolodott");
                    }
                }
            }
        } else if (msg.cmd == MUSIC_BT_DISCONNECT) {
            s_hold_auto = true;
            bt_classic_stop();
            bt_classic_disconnect();
            music_bt_set_status("Bluetooth bontva");
            ESP_LOGI(TAG, "user disconnected, auto reconnect held");
        } else if (msg.cmd == MUSIC_BT_FORGET) {
            if (s_pending_connect ||
                (s_connect_request_tick != 0 &&
                 (xTaskGetTickCount() - s_connect_request_tick) < pdMS_TO_TICKS(4000))) {
                ESP_LOGI(TAG, "forget skipped, connect pending");
            } else {
                bt_classic_device_t chosen = {};
                bool have = false;
                if (msg.have_dev) {
                    chosen = msg.dev;
                    have = true;
                } else {
                    have = music_bt_copy_index(msg.index, &chosen);
                }
                if (have) {
                    s_hold_auto = true;
                    bt_classic_status_t st = {};
                    bt_classic_get_status(&st);
                    if (memcmp(st.peer_addr, chosen.addr, 6) == 0) {
                        bt_classic_stop();
                        bt_classic_disconnect();
                    }
                    bt_classic_forget(chosen.addr);
                    xSemaphoreTake(s_lock, portMAX_DELAY);
                    music_bt_drop_seen_locked(chosen.addr);
                    music_bt_rebuild_list_locked(NULL, 0);
                    if (s_found_count == 0) {
                        snprintf(s_status, sizeof(s_status), "Eszkoz torolve");
                    } else {
                        snprintf(s_status, sizeof(s_status), "Torolve: %s", chosen.name[0] ? chosen.name : "BT");
                    }
                    xSemaphoreGive(s_lock);
                    seen_store_save_if_dirty();
                    ESP_LOGI(TAG, "forgot %s", chosen.name[0] ? chosen.name : "BT");
                }
            }
        } else if (msg.cmd == MUSIC_BT_CLEAR) {
            s_hold_auto = true;
            bt_classic_stop();
            bt_classic_disconnect();
            bt_classic_forget_bonds();
            xSemaphoreTake(s_lock, portMAX_DELAY);
            music_bt_clear_list_locked();
            snprintf(s_status, sizeof(s_status), "Lista torolve");
            xSemaphoreGive(s_lock);
            seen_store_save_if_dirty();
            ESP_LOGI(TAG, "BT list cleared");
        }
        s_busy = false;
    }
}

static bool music_bt_is_connected(void)
{
    if (!s_bt_ready) {
        return false;
    }
    bt_classic_status_t st = {};
    bt_classic_get_status(&st);
    return st.state == BT_CLASSIC_READY || st.state == BT_CLASSIC_STREAMING;
}

static bool music_bt_has_bond(void)
{
    if (!s_bt_ready) {
        return false;
    }
    bt_classic_saved_t saved[1];
    return bt_classic_saved(saved, 1) > 0;
}

static bool music_bt_copy_index(int index, bt_classic_device_t *out)
{
    bool have = false;
    if (out == NULL || s_lock == NULL) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (index >= 0 && index < s_found_count) {
        *out = s_found[index];
        have = true;
    }
    xSemaphoreGive(s_lock);
    return have;
}

static void music_bt_connect_dev(const bt_classic_device_t *chosen)
{
    if (chosen == NULL) {
        return;
    }
    music_bt_set_status("Kapcsolodas...");
    ESP_LOGI(TAG, "connect %s", chosen->name[0] ? chosen->name : "BT");
    esp_err_t err = bt_classic_connect_device(chosen);
    if (err == ESP_OK) {
        err = music_bt_finish_connect();
    } else {
        music_bt_log_fail("connect", err);
    }
    if (err != ESP_OK) {
        if (err == ESP_ERR_NOT_ALLOWED) {
            music_bt_set_status("Az eszkoz foglalt, bontsd mashol");
        } else if (err == ESP_ERR_TIMEOUT) {
            music_bt_set_status("A hangcsatorna nem nyilt meg");
        } else {
            music_bt_set_status("Kapcsolodas sikertelen, valassz masikat");
        }
    }
}

static void music_bt_post(music_bt_cmd_t cmd, int index)
{
    if (s_q == NULL) {
        return;
    }
    music_bt_msg_t msg = {};
    msg.cmd = cmd;
    msg.index = index;
    if (xQueueSend(s_q, &msg, 0) != pdTRUE) {
        ESP_LOGW(TAG, "queue full, cmd %u dropped", (unsigned)cmd);
    }
}

static void music_bt_post_dev(music_bt_cmd_t cmd, const bt_classic_device_t *dev)
{
    if (s_q == NULL || dev == NULL) {
        return;
    }
    music_bt_msg_t msg = {};
    msg.cmd = cmd;
    msg.index = -1;
    msg.dev = *dev;
    msg.have_dev = true;
    if (xQueueSend(s_q, &msg, 0) != pdTRUE) {
        ESP_LOGW(TAG, "queue full, cmd %u dropped", (unsigned)cmd);
    }
}

void music_bt_init(void)
{
    if (s_started) {
        return;
    }
    s_started = true;
    s_lock = xSemaphoreCreateMutex();
    s_q = xQueueCreate(8, sizeof(music_bt_msg_t));
    bond_store_init();
    xTaskCreate(music_bt_worker, "musicbt", 12288, NULL, 4, NULL);
}

bool music_bt_pcm_sink(const void *audio_buffer, size_t len, uint32_t sample_rate, int channels, int bits)
{
    if (!s_bt_ready || audio_buffer == NULL || bits != 16 || channels <= 0 || sample_rate == 0) {
        return false;
    }
    if (!bt_classic_ready()) {
        return false;
    }

    bt_classic_status_t st = {};
    bt_classic_get_status(&st);
    if (st.state != BT_CLASSIC_STREAMING) {
        return false;
    }

    const int16_t *pcm = (const int16_t *)audio_buffer;
    size_t frames = len / (size_t)(channels * (int)sizeof(int16_t));
    size_t done = 0;
    for (int tries = 0; done < frames && tries < 12 && bt_classic_ready(); tries++) {
        size_t wrote = bt_classic_write_pcm(pcm + done * (size_t)channels, frames - done, sample_rate, channels, 20);
        if (wrote == 0) {
            break;
        }
        done += wrote;
    }
    return done == frames;
}

void music_bt_set_volume(int volume_pct)
{
    if (!s_bt_ready) {
        return;
    }
    if (volume_pct < 0) {
        volume_pct = 0;
    }
    if (volume_pct > 100) {
        volume_pct = 100;
    }
    if (volume_pct == 0) {
        bt_classic_set_volume(0);
        ESP_LOGI(TAG, "BT volume 0%%");
        return;
    }

    /* The Classic stack maps 0..255 through a 40 dB curve. Convert the Music Player
     * percent so the Bluetooth level follows the slider instead of collapsing at the
     * low speaker setting saved for the onboard amp. */
    float gain = (float)volume_pct / 100.0f;
    float pct = 100.0f + 50.0f * log10f(gain);
    if (pct < 8.0f) {
        pct = 8.0f;
    }
    if (pct > 100.0f) {
        pct = 100.0f;
    }
    uint8_t level = (uint8_t)lroundf(pct * 255.0f / 100.0f);
    bt_classic_set_volume(level);
    ESP_LOGI(TAG, "BT volume %d%% -> %u", volume_pct, (unsigned)level);
}

void music_bt_request_scan(void)
{
    if (s_scanning) {
        return;
    }
    music_bt_post(MUSIC_BT_SCAN, -1);
}

void music_bt_request_connect(int index)
{
    bt_classic_device_t dev = {};
    if (!music_bt_copy_index(index, &dev)) {
        ESP_LOGW(TAG, "connect ignored, row %d missing", index);
        return;
    }
    s_pending_dev = dev;
    s_pending_connect = true;
    s_connect_request_tick = xTaskGetTickCount();
    s_hold_auto = false;
    ESP_LOGI(TAG, "connect queued %s", dev.name[0] ? dev.name : "BT");
    music_bt_post_dev(MUSIC_BT_CONNECT, &dev);
}

void music_bt_request_panel_open(void)
{
    music_bt_post(MUSIC_BT_AUTO, -1);
}

void music_bt_request_reconnect(void)
{
    s_hold_auto = false;
    music_bt_post(MUSIC_BT_RECONNECT, -1);
}

void music_bt_request_disconnect(void)
{
    music_bt_post(MUSIC_BT_DISCONNECT, -1);
}

void music_bt_request_forget(int index)
{
    bt_classic_device_t dev = {};
    if (s_pending_connect) {
        ESP_LOGI(TAG, "forget ignored, connect pending");
        return;
    }
    if (!music_bt_copy_index(index, &dev)) {
        return;
    }
    music_bt_post_dev(MUSIC_BT_FORGET, &dev);
}

void music_bt_request_clear(void)
{
    music_bt_post(MUSIC_BT_CLEAR, -1);
}

void music_bt_request_install_c6(void)
{
    music_bt_post(MUSIC_BT_INSTALL_C6, -1);
}

bool music_bt_get_view(music_bt_view_t *view)
{
    if (view == NULL) {
        return false;
    }
    memset(view, 0, sizeof(*view));
    if (s_lock != NULL && xSemaphoreTake(s_lock, 0) != pdTRUE) {
        return false;
    }
    if (s_scanning && s_bt_ready) {
        music_bt_live_merge_locked();
    }
    snprintf(view->status, sizeof(view->status), "%s", s_status);
    view->device_count = s_found_count;
    for (int i = 0; i < s_found_count; i++) {
        snprintf(view->names[i], sizeof(view->names[i]), "%s", s_found[i].name[0] ? s_found[i].name : "BT eszkoz");
    }
    view->scanning = s_scanning;
    view->busy = s_busy;
    view->c6_pct = s_c6_pct;
    if (s_lock != NULL) {
        xSemaphoreGive(s_lock);
    }

    bt_classic_status_t st = {};
    if (s_bt_ready) {
        bt_classic_get_status(&st);
        view->connected = (st.state == BT_CLASSIC_READY || st.state == BT_CLASSIC_STREAMING);
        view->c6_needed = !st.c6_soft_br_ready;
        if (view->connected && !view->busy && !view->scanning) {
            snprintf(view->status, sizeof(view->status), "Kapcsolodva: %s",
                     st.peer_name[0] ? st.peer_name : "BT");
        }
    } else {
        view->c6_needed = true;
    }
    return true;
}

int music_bt_take_media_command(void)
{
    static_assert(MUSIC_BT_MEDIA_PLAY == (int)BTC_MEDIA_CMD_PLAY, "media play");
    static_assert(MUSIC_BT_MEDIA_PAUSE == (int)BTC_MEDIA_CMD_PAUSE, "media pause");
    static_assert(MUSIC_BT_MEDIA_STOP == (int)BTC_MEDIA_CMD_STOP, "media stop");
    static_assert(MUSIC_BT_MEDIA_NEXT == (int)BTC_MEDIA_CMD_NEXT, "media next");
    static_assert(MUSIC_BT_MEDIA_PREV == (int)BTC_MEDIA_CMD_PREV, "media prev");
    static_assert(MUSIC_BT_MEDIA_VOL_UP == (int)BTC_MEDIA_CMD_VOL_UP, "media vol up");
    static_assert(MUSIC_BT_MEDIA_VOL_DOWN == (int)BTC_MEDIA_CMD_VOL_DOWN, "media vol down");
    if (!s_bt_ready) {
        return MUSIC_BT_MEDIA_NONE;
    }
    return (int)bt_classic_take_media_command();
}

bool music_bt_take_peer_volume(int *volume_pct)
{
    uint8_t level = 0;
    if (volume_pct == NULL || !s_bt_ready || !bt_classic_take_peer_volume(&level)) {
        return false;
    }
    if (level == 0) {
        *volume_pct = 0;
        return true;
    }

    /* Inverse of music_bt_set_volume(): the stack level is a 40 dB curve, the slider is linear percent. */
    float bt_pct = (float)level * 100.0f / 255.0f;
    float gain = powf(10.0f, (bt_pct - 100.0f) / 50.0f);
    int pct = (int)lroundf(gain * 100.0f);
    if (pct < 1) {
        pct = 1;
    }
    if (pct > 100) {
        pct = 100;
    }
    *volume_pct = pct;
    ESP_LOGI(TAG, "peer volume %u -> %d%%", (unsigned)level, pct);
    return true;
}
