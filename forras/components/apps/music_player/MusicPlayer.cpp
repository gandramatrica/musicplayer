/*
 * SPDX-FileCopyrightText: 2023 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_random.h"
#include "nvs.h"
#include "sdkconfig.h"
#include "bsp/esp-bsp.h"
#include "bsp_board_extra.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "MusicPlayer.hpp"
#include "MusicBt.hpp"

#define MUSIC_DIR_SD        BSP_SD_MOUNT_POINT
#define MUSIC_MAX_TRACKS    1000
#define MUSIC_MAX_DEPTH     8
#define MUSIC_PATH_MAX      512
#define MUSIC_NAME_MAX      192
#define MUSIC_HEADER_H      68
#define MUSIC_VOL_W         92
#define MUSIC_SEARCH_MAX    48
#define MUSIC_FOLDER_MAX    128
#define MUSIC_VIEW_MAX      (MUSIC_MAX_TRACKS + MUSIC_FOLDER_MAX + 1)
#define MUSIC_VIEW_NONE     (-1)
#define MUSIC_VIEW_UP       (-2)
#define MUSIC_FOOTER_H      140
#define MUSIC_PROG_H        56
#define MUSIC_FOLDER_ROW_H  50
#define MUSIC_FOLDER_COLS   3
#define MUSIC_TILE_H        108
#define MUSIC_TILE_GAP      8
#define MUSIC_TOAST_MS      2000
#define MUSIC_GESTURE_PAD   36
#define MUSIC_NVS_NAMESPACE "storage"
#define MUSIC_NVS_VOLUME    "volume"
#define MUSIC_ROW_H         80
#define MUSIC_ROW_GAP       8
#define MUSIC_STRIDE        (MUSIC_ROW_H + MUSIC_ROW_GAP)
#define MUSIC_POOL          36
#define MUSIC_INPUT_GUARD_MS 250
#define MUSIC_COL_BG        0x0077B6
#define MUSIC_COL_FOOTER    0x023E8A
#define MUSIC_COL_TITLE     0xFFE600
#define MUSIC_COL_NOW       0x00F5D4
#define MUSIC_COL_COUNT     0xB8FF6A
#define MUSIC_COL_ROW_A     0x00A3FF
#define MUSIC_COL_ROW_B     0xC44DFF
#define MUSIC_COL_ROW_C     0x00B894
#define MUSIC_COL_ROW_NOW   0xFF6D00
#define MUSIC_COL_FOLDER    0x00B4D8
#define MUSIC_COL_PREV      0x00C9A7
#define MUSIC_COL_PLAY      0xFF4D6D
#define MUSIC_COL_NEXT      0x00C9A7
#define MUSIC_COL_SHUFFLE   0xD16BFF
#define MUSIC_COL_SHUFFLE_ON 0x00E676
#define MUSIC_COL_BT        0xFF2E93
#define MUSIC_COL_BT_ON     0x00E676
#define MUSIC_COL_TRACK     0x005F8A
#define MUSIC_COL_SEARCH    0x0096C7
#define MUSIC_COL_TOAST     0x0077B6
#define MUSIC_COL_DANGER    0xFF3B30

using namespace std;

LV_IMG_DECLARE(img_app_music_player);

static const char *TAG = "MusicPlayer";

typedef struct {
    char **items;
    size_t count;
    size_t cap;
} music_scan_t;

static file_iterator_instance_t *s_iterator = NULL;
static lv_obj_t *s_list = NULL;
static lv_obj_t *s_title_label = NULL;
static lv_obj_t *s_back_btn = NULL;
static lv_obj_t *s_count_label = NULL;
static lv_obj_t *s_play_label = NULL;
static lv_obj_t *s_pool[MUSIC_POOL];
static lv_obj_t *s_pool_label[MUSIC_POOL];
static lv_obj_t *s_pool_icon[MUSIC_POOL];
static int s_pool_index[MUSIC_POOL];
static lv_obj_t *s_vol_slider = NULL;
static lv_obj_t *s_vol_label = NULL;
static lv_obj_t *s_prog_slider = NULL;
static lv_obj_t *s_time_label = NULL;
static lv_obj_t *s_shuffle_btn = NULL;
static lv_obj_t *s_shuffle_label = NULL;
static lv_obj_t *s_repeat_btn = NULL;
static lv_obj_t *s_repeat_label = NULL;
static lv_obj_t *s_bt_btn = NULL;
static lv_obj_t *s_search = NULL;
static lv_obj_t *s_search_btn = NULL;
static lv_obj_t *s_search_btn_label = NULL;
static lv_obj_t *s_keyboard = NULL;
static lv_obj_t *s_no_hit_label = NULL;
static lv_obj_t *s_toast = NULL;
static lv_timer_t *s_toast_timer = NULL;
static lv_obj_t *s_bt_panel = NULL;
static lv_obj_t *s_bt_status = NULL;
static lv_obj_t *s_bt_rows[8];
static lv_obj_t *s_bt_row_labels[8];
static int s_bt_selected = -1;
static lv_timer_t *s_end_timer = NULL;
static lv_timer_t *s_bt_timer = NULL;
static int s_current = 0;
static int s_last_first = -999;
static int s_window_first = 0;
static int s_folder_first = 0;
static int s_visible_rows = 12;
static int s_drawn_first = -999;
static int s_drawn_folder_first = -999;
static bool s_drag_folders = false;
static int s_drawn_current = -999;
static int s_drawn_visible = -999;
static uint32_t s_input_enable_tick = 0;
static uint32_t s_play_started_tick = 0;
static bool s_refreshing = false;
static bool s_list_dragged = false;
static bool s_list_follow = false;
static lv_coord_t s_drag_anchor_y = 0;
static bool s_shuffle = false;
static int s_repeat = 1;
static bool s_prog_drag = false;
static bool s_ui_active = false;
static bool s_switching = false;
static bool s_user_paused = false;
static volatile bool s_track_ended = false;
static bool s_expect_auto_next = false;
static int s_pending_play_index = -1;
static bool s_stop_sent = false;
static volatile uint32_t s_play_gen = 0;
static volatile bool s_play_ui_dirty = false;
static bool s_resume_pending = false;
static uint32_t s_resume_tick = 0;
static uint32_t s_vol_local_tick = 0;
static bool s_vol_drag = false;
static TaskHandle_t s_play_task = NULL;
static int *s_order = NULL;
static size_t s_order_count = 0;
static int s_order_pos = 0;
static int s_filter[MUSIC_VIEW_MAX];
static int s_filter_count = 0;
static char s_search_text[MUSIC_SEARCH_MAX];
static bool s_search_long = false;
static char s_browse_dir[MUSIC_PATH_MAX];
static char s_folders[MUSIC_FOLDER_MAX][MUSIC_NAME_MAX];
static int s_folder_count = 0;

static bool music_is_mp3(const char *name)
{
    size_t len = strlen(name);
    if (len < 4) {
        return false;
    }
    return strcasecmp(name + len - 4, ".mp3") == 0;
}

static bool music_scan_add(music_scan_t *scan, const char *rel_path)
{
    if (scan->count >= MUSIC_MAX_TRACKS) {
        return false;
    }
    if (scan->count == scan->cap) {
        size_t new_cap = scan->cap ? scan->cap * 2 : 32;
        char **grown = (char **)realloc(scan->items, new_cap * sizeof(char *));
        if (grown == NULL) {
            return false;
        }
        scan->items = grown;
        scan->cap = new_cap;
    }
    scan->items[scan->count] = strdup(rel_path);
    if (scan->items[scan->count] == NULL) {
        return false;
    }
    scan->count++;
    return true;
}

static int music_name_cmp(const void *a, const void *b)
{
    const char * const *left = (const char * const *)a;
    const char * const *right = (const char * const *)b;
    return strcasecmp(*left, *right);
}

static void music_scan_dir(music_scan_t *scan, const char *root, const char *rel, int depth)
{
    if (depth > MUSIC_MAX_DEPTH || scan->count >= MUSIC_MAX_TRACKS) {
        return;
    }

    char *dir_path = (char *)malloc(MUSIC_PATH_MAX);
    char *child_rel = (char *)malloc(MUSIC_PATH_MAX);
    char *child_path = (char *)malloc(MUSIC_PATH_MAX);
    if (dir_path == NULL || child_rel == NULL || child_path == NULL) {
        free(dir_path);
        free(child_rel);
        free(child_path);
        return;
    }

    if (rel[0] != '\0') {
        snprintf(dir_path, MUSIC_PATH_MAX, "%s/%s", root, rel);
    } else {
        snprintf(dir_path, MUSIC_PATH_MAX, "%s", root);
    }

    DIR *dir = opendir(dir_path);
    if (dir == NULL) {
        free(dir_path);
        free(child_rel);
        free(child_path);
        return;
    }

    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_name[0] == '.') {
            continue;
        }
        if (strcasecmp(entry->d_name, "System Volume Information") == 0) {
            continue;
        }

        if (rel[0] != '\0') {
            snprintf(child_rel, MUSIC_PATH_MAX, "%s/%s", rel, entry->d_name);
        } else {
            snprintf(child_rel, MUSIC_PATH_MAX, "%s", entry->d_name);
        }

        snprintf(child_path, MUSIC_PATH_MAX, "%s/%s", root, child_rel);

        bool is_dir = false;
        struct stat st;
        if (stat(child_path, &st) == 0) {
            is_dir = S_ISDIR(st.st_mode);
        } else if (entry->d_type == DT_DIR) {
            is_dir = true;
        }

        if (is_dir) {
            music_scan_dir(scan, root, child_rel, depth + 1);
        } else if (music_is_mp3(entry->d_name)) {
            if (!music_scan_add(scan, child_rel)) {
                break;
            }
        }
    }

    closedir(dir);
    free(dir_path);
    free(child_rel);
    free(child_path);
}

static file_iterator_instance_t *music_iterator_from_scan(const char *root, music_scan_t *scan)
{
    file_iterator_instance_t *iterator = (file_iterator_instance_t *)calloc(1, sizeof(file_iterator_instance_t));
    if (iterator == NULL) {
        return NULL;
    }

    iterator->index = 0;
    iterator->count = scan->count;
    iterator->list = scan->items;
    iterator->directory_path = strdup(root);
    if (iterator->directory_path == NULL) {
        free(iterator);
        return NULL;
    }

    scan->items = NULL;
    scan->count = 0;
    scan->cap = 0;
    return iterator;
}

static void music_scan_free(music_scan_t *scan)
{
    if (scan->items == NULL) {
        return;
    }
    for (size_t i = 0; i < scan->count; i++) {
        free(scan->items[i]);
    }
    free(scan->items);
    scan->items = NULL;
    scan->count = 0;
    scan->cap = 0;
}

static void music_iterator_free(file_iterator_instance_t *iterator)
{
    if (iterator == NULL) {
        return;
    }
    if (iterator->list != NULL) {
        for (size_t i = 0; i < iterator->count; i++) {
            free(iterator->list[i]);
        }
        free(iterator->list);
    }
    free((void *)iterator->directory_path);
    free(iterator);
}

static file_iterator_instance_t *music_scan_root(const char *root, bool dump_names)
{
    music_scan_t scan = {};
    music_scan_dir(&scan, root, "", 0);
    if (scan.count == 0) {
        ESP_LOGW(TAG, "No MP3 files in %s", root);
    } else {
        qsort(scan.items, scan.count, sizeof(char *), music_name_cmp);
        ESP_LOGI(TAG, "Found %u MP3 files in %s", (unsigned)scan.count, root);
        if (dump_names) {
            for (size_t i = 0; i < scan.count; i++) {
                ESP_LOGI(TAG, "MP3 : %s", scan.items[i]);
            }
        }
    }

    file_iterator_instance_t *iterator = music_iterator_from_scan(root, &scan);
    if (iterator == NULL) {
        music_scan_free(&scan);
    }
    return iterator;
}

static const char *music_display_name(const char *rel_path, char *out, size_t out_len)
{
    const char *name = rel_path ? rel_path : "?";
    size_t oi = 0;
    for (size_t i = 0; name[i] != '\0' && oi + 1 < out_len; ) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x80) {
            out[oi++] = (char)c;
            i++;
            continue;
        }

        unsigned char c1 = (unsigned char)name[i + 1];
        char folded = '?';
        if (c == 0xC3 && c1 != 0) {
            switch (c1) {
            case 0x81: case 0xA1: folded = 'a'; break;
            case 0x89: case 0xA9: folded = 'e'; break;
            case 0x8D: case 0xAD: folded = 'i'; break;
            case 0x93: case 0xB3: folded = 'o'; break;
            case 0x96: case 0xB6: folded = 'o'; break;
            case 0x9A: case 0xBA: folded = 'u'; break;
            case 0x9C: case 0xBC: folded = 'u'; break;
            default: folded = '?'; break;
            }
            i += 2;
        } else if (c == 0xC5 && c1 != 0) {
            switch (c1) {
            case 0x90: case 0x91: folded = 'o'; break;
            case 0xB0: case 0xB1: folded = 'u'; break;
            default: folded = '?'; break;
            }
            i += 2;
        } else {
            i++;
            while (((unsigned char)name[i] & 0xC0) == 0x80) {
                i++;
            }
        }
        out[oi++] = folded;
    }
    out[oi] = '\0';

    size_t n = strlen(out);
    if (n >= 4 && strcasecmp(out + n - 4, ".mp3") == 0) {
        out[n - 4] = '\0';
    }
    return out;
}

static void music_fold_text(const char *in, char *out, size_t out_len)
{
    const char *name = in ? in : "";
    size_t oi = 0;
    for (size_t i = 0; name[i] != '\0' && oi + 1 < out_len; ) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x80) {
            if (c >= 'A' && c <= 'Z') {
                c = (unsigned char)(c - 'A' + 'a');
            }
            out[oi++] = (char)c;
            i++;
            continue;
        }

        unsigned char c1 = (unsigned char)name[i + 1];
        char folded = '?';
        if (c == 0xC3 && c1 != 0) {
            switch (c1) {
            case 0x81: case 0xA1: folded = 'a'; break;
            case 0x89: case 0xA9: folded = 'e'; break;
            case 0x8D: case 0xAD: folded = 'i'; break;
            case 0x93: case 0xB3: folded = 'o'; break;
            case 0x96: case 0xB6: folded = 'o'; break;
            case 0x9A: case 0xBA: folded = 'u'; break;
            case 0x9C: case 0xBC: folded = 'u'; break;
            default: folded = '?'; break;
            }
            i += 2;
        } else if (c == 0xC5 && c1 != 0) {
            switch (c1) {
            case 0x90: case 0x91: folded = 'o'; break;
            case 0xB0: case 0xB1: folded = 'u'; break;
            default: folded = '?'; break;
            }
            i += 2;
        } else {
            i++;
            while (((unsigned char)name[i] & 0xC0) == 0x80) {
                i++;
            }
        }
        out[oi++] = folded;
    }
    out[oi] = '\0';
}

static bool music_text_contains(const char *hay, const char *needle)
{
    if (needle == NULL || needle[0] == '\0') {
        return true;
    }
    if (hay == NULL) {
        return false;
    }
    size_t nlen = strlen(needle);
    for (size_t i = 0; hay[i] != '\0'; i++) {
        size_t j = 0;
        while (j < nlen && hay[i + j] != '\0' && hay[i + j] == needle[j]) {
            j++;
        }
        if (j == nlen) {
            return true;
        }
    }
    return false;
}

static bool music_track_matches(int index, const char *query_folded)
{
    if (query_folded == NULL || query_folded[0] == '\0') {
        return true;
    }
    const char *name = NULL;
    if (s_iterator != NULL) {
        name = file_iterator_get_name_from_index(s_iterator, (size_t)index);
    }
    char folded[MUSIC_PATH_MAX];
    music_fold_text(name ? name : "", folded, sizeof(folded));
    return music_text_contains(folded, query_folded);
}

static int music_list_count(void)
{
    return s_filter_count;
}

static int music_filter_pos_of(int track)
{
    for (int i = 0; i < s_filter_count; i++) {
        if (s_filter[i] == track) {
            return i;
        }
    }
    return -1;
}

static bool music_view_is_folder(int view)
{
    return view <= -3;
}

static int music_view_folder_index(int view)
{
    return -3 - view;
}

static const char *music_browse_rest(const char *path)
{
    if (path == NULL) {
        return NULL;
    }
    if (s_browse_dir[0] == '\0') {
        return path;
    }
    size_t n = strlen(s_browse_dir);
    if (strncmp(path, s_browse_dir, n) != 0 || path[n] != '/') {
        return NULL;
    }
    return path + n + 1;
}

static void music_folder_add(const char *name)
{
    if (name == NULL || name[0] == '\0' || s_folder_count >= MUSIC_FOLDER_MAX) {
        return;
    }
    for (int i = 0; i < s_folder_count; i++) {
        if (strcasecmp(s_folders[i], name) == 0) {
            return;
        }
    }
    snprintf(s_folders[s_folder_count], MUSIC_NAME_MAX, "%s", name);
    s_folder_count++;
}

static int music_folder_cmp(const void *a, const void *b)
{
    return strcasecmp((const char *)a, (const char *)b);
}

static void music_browse_enter(int folder_index)
{
    if (folder_index < 0 || folder_index >= s_folder_count) {
        return;
    }
    char next[MUSIC_PATH_MAX];
    if (s_browse_dir[0] == '\0') {
        snprintf(next, sizeof(next), "%s", s_folders[folder_index]);
    } else {
        snprintf(next, sizeof(next), "%s/%s", s_browse_dir, s_folders[folder_index]);
    }
    snprintf(s_browse_dir, sizeof(s_browse_dir), "%s", next);
}

static void music_browse_up(void)
{
    char *slash = strrchr(s_browse_dir, '/');
    if (slash != NULL) {
        *slash = '\0';
    } else {
        s_browse_dir[0] = '\0';
    }
}

static void music_search_rebuild(void)
{
    char query[MUSIC_SEARCH_MAX];
    music_fold_text(s_search_text, query, sizeof(query));
    s_filter_count = 0;
    s_folder_count = 0;
    int count = (s_iterator != NULL) ? (int)s_iterator->count : 0;
    if (count > MUSIC_MAX_TRACKS) {
        count = MUSIC_MAX_TRACKS;
    }

    if (query[0] != '\0') {
        for (int i = 0; i < count; i++) {
            if (music_track_matches(i, query) && s_filter_count < MUSIC_VIEW_MAX) {
                s_filter[s_filter_count++] = i;
            }
        }
        return;
    }

    for (int i = 0; i < count; i++) {
        const char *name = file_iterator_get_name_from_index(s_iterator, (size_t)i);
        const char *rest = music_browse_rest(name);
        if (rest == NULL) {
            continue;
        }
        const char *slash = strchr(rest, '/');
        if (slash == NULL) {
            continue;
        }
        char folder[MUSIC_NAME_MAX];
        size_t n = (size_t)(slash - rest);
        if (n >= sizeof(folder)) {
            n = sizeof(folder) - 1;
        }
        memcpy(folder, rest, n);
        folder[n] = '\0';
        music_folder_add(folder);
    }
    if (s_folder_count > 1) {
        qsort(s_folders, (size_t)s_folder_count, MUSIC_NAME_MAX, music_folder_cmp);
    }
    for (int i = 0; i < s_folder_count && s_filter_count < MUSIC_VIEW_MAX; i++) {
        s_filter[s_filter_count++] = -3 - i;
    }
    for (int i = 0; i < count && s_filter_count < MUSIC_VIEW_MAX; i++) {
        const char *name = file_iterator_get_name_from_index(s_iterator, (size_t)i);
        const char *rest = music_browse_rest(name);
        if (rest != NULL && strchr(rest, '/') == NULL) {
            s_filter[s_filter_count++] = i;
        }
    }
}

static void music_search_hide_keyboard(void)
{
    if (s_keyboard != NULL) {
        lv_obj_add_flag(s_keyboard, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_search != NULL) {
        lv_obj_clear_state(s_search, LV_STATE_FOCUSED);
        lv_obj_add_flag(s_search, LV_OBJ_FLAG_HIDDEN);
    }
}

static bool music_input_ready(void)
{
    return lv_tick_elaps(s_input_enable_tick) >= MUSIC_INPUT_GUARD_MS;
}

static void music_ui_clear_refs(void)
{
    s_ui_active = false;
    s_last_first = -999;
    s_window_first = 0;
    s_folder_first = 0;
    s_drawn_first = -999;
    s_drawn_folder_first = -999;
    s_drawn_current = -999;
    s_drawn_visible = -999;
    s_list_dragged = false;
    s_drag_folders = false;
    s_list = NULL;
    s_search_btn = NULL;
    s_search_btn_label = NULL;
    s_title_label = NULL;
    s_back_btn = NULL;
    s_count_label = NULL;
    s_play_label = NULL;
    s_vol_slider = NULL;
    s_vol_label = NULL;
    s_prog_slider = NULL;
    s_time_label = NULL;
    s_prog_drag = false;
    s_vol_drag = false;
    s_shuffle_btn = NULL;
    s_shuffle_label = NULL;
    s_repeat_btn = NULL;
    s_repeat_label = NULL;
    s_bt_btn = NULL;
    s_search = NULL;
    s_keyboard = NULL;
    s_no_hit_label = NULL;
    s_toast = NULL;
    if (s_toast_timer != NULL) {
        lv_timer_del(s_toast_timer);
        s_toast_timer = NULL;
    }
    s_bt_panel = NULL;
    s_bt_status = NULL;
    for (int i = 0; i < 8; i++) {
        s_bt_rows[i] = NULL;
        s_bt_row_labels[i] = NULL;
    }
    for (int i = 0; i < MUSIC_POOL; i++) {
        s_pool[i] = NULL;
        s_pool_label[i] = NULL;
        s_pool_icon[i] = NULL;
        s_pool_index[i] = MUSIC_VIEW_NONE;
    }
}

static void music_volume_save(int volume)
{
    nvs_handle_t handle;
    if (nvs_open(MUSIC_NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        return;
    }
    nvs_set_i32(handle, MUSIC_NVS_VOLUME, volume);
    nvs_commit(handle);
    nvs_close(handle);
}

static void music_volume_apply_ex(int volume, bool save, bool send_bt, bool sync_slider)
{
    if (volume < 0) {
        volume = 0;
    }
    if (volume > 100) {
        volume = 100;
    }
    bsp_extra_codec_volume_set(volume, NULL);
    if (send_bt) {
        music_bt_set_volume(volume);
    }
    if (sync_slider && s_vol_slider != NULL &&
        (int)lv_slider_get_value(s_vol_slider) != volume) {
        lv_slider_set_value(s_vol_slider, volume, LV_ANIM_OFF);
    }
    if (s_vol_label != NULL) {
        char text[24];
        snprintf(text, sizeof(text), "%d%%", volume);
        lv_label_set_text(s_vol_label, text);
    }
    if (save) {
        music_volume_save(volume);
    }
}

static void music_volume_apply(int volume, bool save)
{
    s_vol_local_tick = lv_tick_get();
    music_volume_apply_ex(volume, save, true, true);
}

static void music_order_free(void)
{
    free(s_order);
    s_order = NULL;
    s_order_count = 0;
    s_order_pos = 0;
}

static void music_track_dir(int index, char *out, size_t out_len)
{
    if (out == NULL || out_len == 0) {
        return;
    }
    out[0] = '\0';
    if (s_iterator == NULL || index < 0 || (size_t)index >= s_iterator->count) {
        return;
    }
    const char *name = file_iterator_get_name_from_index(s_iterator, (size_t)index);
    if (name == NULL) {
        return;
    }
    snprintf(out, out_len, "%s", name);
    char *slash = strrchr(out, '/');
    if (slash == NULL) {
        slash = strrchr(out, '\\');
    }
    if (slash != NULL) {
        *slash = '\0';
    } else {
        out[0] = '\0';
    }
}

static bool music_track_in_dir(int index, const char *dir)
{
    char track_dir[MUSIC_PATH_MAX];
    music_track_dir(index, track_dir, sizeof(track_dir));
    return strcasecmp(track_dir, (dir != NULL) ? dir : "") == 0;
}

static void music_order_rebuild(int keep_index)
{
    size_t count = (s_iterator != NULL) ? s_iterator->count : 0;
    music_order_free();
    if (count == 0) {
        return;
    }
    s_order = (int *)malloc(count * sizeof(int));
    if (s_order == NULL) {
        return;
    }

    if (s_shuffle) {
        int anchor = keep_index;
        if (anchor < 0 || (size_t)anchor >= count) {
            anchor = s_current;
        }
        if (anchor < 0 || (size_t)anchor >= count) {
            anchor = 0;
        }
        char dir[MUSIC_PATH_MAX];
        music_track_dir(anchor, dir, sizeof(dir));
        size_t n = 0;
        for (size_t i = 0; i < count; i++) {
            if (music_track_in_dir((int)i, dir)) {
                s_order[n++] = (int)i;
            }
        }
        if (n == 0) {
            s_order[0] = anchor;
            n = 1;
        }
        s_order_count = n;
        if (n > 1) {
            for (size_t i = n - 1; i > 0; i--) {
                size_t j = (size_t)(esp_random() % (uint32_t)(i + 1));
                int tmp = s_order[i];
                s_order[i] = s_order[j];
                s_order[j] = tmp;
            }
        }
        if (keep_index >= 0) {
            for (size_t i = 0; i < n; i++) {
                if (s_order[i] == keep_index) {
                    int tmp = s_order[0];
                    s_order[0] = s_order[i];
                    s_order[i] = tmp;
                    break;
                }
            }
        }
        s_order_pos = 0;
        ESP_LOGI(TAG, "Shuffle folder '%s', %u tracks", dir[0] ? dir : "/", (unsigned)n);
        return;
    }

    s_order_count = count;
    for (size_t i = 0; i < count; i++) {
        s_order[i] = (int)i;
    }
    if (keep_index >= 0 && (size_t)keep_index < count) {
        s_order_pos = keep_index;
    }
}

static void music_order_sync_current(void)
{
    if (s_order == NULL || s_order_count == 0) {
        music_order_rebuild(s_current);
        return;
    }
    for (size_t i = 0; i < s_order_count; i++) {
        if (s_order[i] == s_current) {
            s_order_pos = (int)i;
            return;
        }
    }
    music_order_rebuild(s_current);
}

static void music_label_set_if_changed(lv_obj_t *label, const char *text);

static void music_shuffle_update_btn(void)
{
    if (s_shuffle_btn == NULL) {
        return;
    }
    if (s_shuffle) {
        lv_obj_set_style_bg_color(s_shuffle_btn, lv_color_hex(MUSIC_COL_SHUFFLE_ON), 0);
    } else {
        lv_obj_set_style_bg_color(s_shuffle_btn, lv_color_hex(MUSIC_COL_SHUFFLE), 0);
    }
}

static void music_repeat_update_btn(void)
{
    if (s_repeat_btn == NULL || s_repeat_label == NULL) {
        return;
    }
    if (s_repeat == 2) {
        lv_label_set_text(s_repeat_label, "1");
        lv_obj_set_style_bg_color(s_repeat_btn, lv_color_hex(MUSIC_COL_SHUFFLE_ON), 0);
    } else if (s_repeat == 1) {
        lv_label_set_text(s_repeat_label, "Mind");
        lv_obj_set_style_bg_color(s_repeat_btn, lv_color_hex(MUSIC_COL_PLAY), 0);
    } else {
        lv_label_set_text(s_repeat_label, "Ism");
        lv_obj_set_style_bg_color(s_repeat_btn, lv_color_hex(MUSIC_COL_SHUFFLE), 0);
    }
}

static void music_format_time(uint32_t ms, char *out, size_t out_len)
{
    uint32_t sec = ms / 1000u;
    snprintf(out, out_len, "%u:%02u", (unsigned)(sec / 60u), (unsigned)(sec % 60u));
}

static void music_progress_refresh(void)
{
    if (s_prog_slider == NULL || s_time_label == NULL || s_prog_drag) {
        return;
    }

    uint32_t elapsed = 0;
    uint32_t duration = 0;
    audio_player_get_time(&elapsed, &duration);
    int value = 0;
    if (duration > 0) {
        value = (int)((elapsed * 1000u) / duration);
        if (value > 1000) {
            value = 1000;
        }
    }
    if ((int)lv_slider_get_value(s_prog_slider) != value) {
        lv_slider_set_value(s_prog_slider, value, LV_ANIM_OFF);
    }

    char left[12];
    char right[12];
    char text[28];
    music_format_time(elapsed, left, sizeof(left));
    music_format_time(duration, right, sizeof(right));
    snprintf(text, sizeof(text), "%s / %s", left, right);
    music_label_set_if_changed(s_time_label, text);
}

static void music_btn_quiet(lv_obj_t *btn)
{
    if (btn == NULL) {
        return;
    }
    lv_obj_set_style_anim_time(btn, 0, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_set_style_color_filter_opa(btn, LV_OPA_TRANSP, LV_STATE_PRESSED);
    lv_obj_set_style_transform_width(btn, 0, LV_STATE_PRESSED);
    lv_obj_set_style_transform_height(btn, 0, LV_STATE_PRESSED);
}

static void music_label_set_if_changed(lv_obj_t *label, const char *text)
{
    if (label == NULL || text == NULL) {
        return;
    }
    const char *shown = lv_label_get_text(label);
    if (shown == NULL || strcmp(shown, text) != 0) {
        lv_label_set_text(label, text);
    }
}

static void music_ui_update_now(void)
{
    if (s_iterator == NULL || s_iterator->count == 0) {
        return;
    }
    if (s_count_label != NULL) {
        char count_text[64];
        if (s_search_text[0] != '\0') {
            snprintf(count_text, sizeof(count_text), "%d talalat", s_filter_count);
        } else if (s_browse_dir[0] != '\0') {
            const char *leaf = strrchr(s_browse_dir, '/');
            char shown[40];
            music_display_name(leaf ? leaf + 1 : s_browse_dir, shown, sizeof(shown));
            snprintf(count_text, sizeof(count_text), "%s", shown);
        } else {
            snprintf(count_text, sizeof(count_text), "%d / %u", s_current + 1, (unsigned)s_iterator->count);
        }
        music_label_set_if_changed(s_count_label, count_text);
    }

    bool browsing = (s_browse_dir[0] != '\0' && s_search_text[0] == '\0');
    if (s_back_btn != NULL) {
        if (browsing) {
            lv_obj_clear_flag(s_back_btn, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_back_btn, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (s_title_label != NULL) {
        if (browsing) {
            lv_obj_add_flag(s_title_label, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_clear_flag(s_title_label, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (s_count_label != NULL) {
        lv_obj_align(s_count_label, LV_ALIGN_TOP_LEFT, browsing ? 96 : 220, 12);
    }
    if (s_back_btn != NULL) {
        lv_obj_move_foreground(s_back_btn);
    }
    if (s_count_label != NULL) {
        lv_obj_move_foreground(s_count_label);
    }
    if (s_search_btn != NULL) {
        lv_obj_move_foreground(s_search_btn);
    }
    if (s_bt_btn != NULL) {
        lv_obj_move_foreground(s_bt_btn);
    }
}

static void music_toast_hide_cb(lv_timer_t *timer)
{
    LV_UNUSED(timer);
    if (s_toast != NULL) {
        lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_toast_timer != NULL) {
        lv_timer_del(s_toast_timer);
        s_toast_timer = NULL;
    }
}

static void music_toast_show_track(int index)
{
    if (s_toast == NULL || s_iterator == NULL || index < 0) {
        return;
    }
    const char *name = file_iterator_get_name_from_index(s_iterator, (size_t)index);
    const char *leaf = name ? name : "?";
    const char *slash = strrchr(leaf, '/');
    if (slash != NULL) {
        leaf = slash + 1;
    }
    char shown[MUSIC_NAME_MAX];
    char line[MUSIC_NAME_MAX + 24];
    music_display_name(leaf, shown, sizeof(shown));
    snprintf(line, sizeof(line), "%d. %s", index + 1, shown);
    lv_label_set_text(s_toast, line);
    lv_obj_clear_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_toast);
    if (s_toast_timer != NULL) {
        lv_timer_del(s_toast_timer);
        s_toast_timer = NULL;
    }
    s_toast_timer = lv_timer_create(music_toast_hide_cb, MUSIC_TOAST_MS, NULL);
    lv_timer_set_repeat_count(s_toast_timer, 1);
}

static void music_ui_update_play_btn(void)
{
    if (s_play_label == NULL) {
        return;
    }
    if (audio_player_get_state() == AUDIO_PLAYER_STATE_PLAYING) {
        music_label_set_if_changed(s_play_label, LV_SYMBOL_PAUSE);
    } else {
        music_label_set_if_changed(s_play_label, LV_SYMBOL_PLAY);
    }
}

static void music_format_row(int view, char *row_text, size_t row_len)
{
    if (view == MUSIC_VIEW_UP) {
        snprintf(row_text, row_len, "<< Vissza");
        return;
    }
    if (music_view_is_folder(view)) {
        int folder = music_view_folder_index(view);
        char shown[MUSIC_NAME_MAX];
        const char *name = (folder >= 0 && folder < s_folder_count) ? s_folders[folder] : "?";
        music_display_name(name, shown, sizeof(shown));
        snprintf(row_text, row_len, "%s", shown);
        return;
    }

    const char *name = NULL;
    char shown[MUSIC_NAME_MAX];
    if (s_iterator != NULL && view >= 0) {
        name = file_iterator_get_name_from_index(s_iterator, (size_t)view);
    }
    const char *leaf = name ? name : "?";
    if (s_search_text[0] == '\0') {
        const char *slash = strrchr(leaf, '/');
        if (slash != NULL) {
            leaf = slash + 1;
        }
    }
    music_display_name(leaf, shown, sizeof(shown));
    if (view == s_current) {
        snprintf(row_text, row_len, "> %d. %s", view + 1, shown);
    } else {
        snprintf(row_text, row_len, "%d. %s", view + 1, shown);
    }
}

static lv_color_t music_row_color(int view)
{
    if (view == MUSIC_VIEW_UP || music_view_is_folder(view)) {
        return lv_color_hex(MUSIC_COL_FOLDER);
    }
    if (view == s_current) {
        return lv_color_hex(MUSIC_COL_ROW_NOW);
    }
    switch (view % 3) {
    case 0: return lv_color_hex(MUSIC_COL_ROW_A);
    case 1: return lv_color_hex(MUSIC_COL_ROW_B);
    default: return lv_color_hex(MUSIC_COL_ROW_C);
    }
}

static bool music_row_compact(int view)
{
    return view == MUSIC_VIEW_UP || music_view_is_folder(view);
}

static int music_row_height(int view)
{
    return music_row_compact(view) ? MUSIC_FOLDER_ROW_H : MUSIC_ROW_H;
}

static int music_row_stride(int view)
{
    return music_row_height(view) + MUSIC_ROW_GAP;
}

static int music_folder_span(void)
{
    int n = 0;
    while (n < s_filter_count && music_view_is_folder(s_filter[n])) {
        n++;
    }
    return n;
}

static int music_tile_width(void)
{
    lv_coord_t list_w = (s_list != NULL) ? lv_obj_get_width(s_list) : 700;
    int gaps = MUSIC_TILE_GAP * (MUSIC_FOLDER_COLS - 1);
    int width = ((int)list_w - 16 - gaps) / MUSIC_FOLDER_COLS;
    if (width < 80) {
        width = 80;
    }
    return width;
}

static int music_folder_row_h(void)
{
    return MUSIC_TILE_H + MUSIC_TILE_GAP;
}

static int music_folder_rows_shown(void)
{
    int folders = music_folder_span();
    int total_rows = (folders + MUSIC_FOLDER_COLS - 1) / MUSIC_FOLDER_COLS;
    int height = (s_list != NULL) ? lv_obj_get_height(s_list) : 0;
    int row_h = music_folder_row_h();
    int fit;
    if (total_rows <= 0 || row_h <= 0) {
        return 0;
    }
    if (height <= 0) {
        return total_rows;
    }
    fit = height / row_h;
    if (music_list_count() > folders) {
        int leave = 3 * MUSIC_STRIDE;
        int max_h = height - leave;
        if (max_h < row_h) {
            max_h = row_h;
        }
        fit = max_h / row_h;
    }
    if (fit < 1) {
        fit = 1;
    }
    if (fit > total_rows) {
        fit = total_rows;
    }
    return fit;
}

static int music_folder_band_h(void)
{
    return music_folder_rows_shown() * music_folder_row_h();
}

static int music_folder_shown_count(void)
{
    int folders = music_folder_span();
    int shown = music_folder_rows_shown() * MUSIC_FOLDER_COLS;
    if (s_folder_first < 0) {
        s_folder_first = 0;
    }
    if (s_folder_first > folders) {
        s_folder_first = folders;
    }
    if (s_folder_first + shown > folders) {
        shown = folders - s_folder_first;
    }
    if (shown < 0) {
        shown = 0;
    }
    return shown;
}

static int music_list_rows_fit(void)
{
    int height = (s_list != NULL) ? lv_obj_get_height(s_list) : 0;
    int count = music_list_count();
    int folders = music_folder_span();
    int view = s_window_first;
    int used = 0;
    int y = music_folder_band_h();
    if (view < folders) {
        view = folders;
    }
    if (height <= 0) {
        return 12;
    }
    while (used < MUSIC_POOL && view < count) {
        int stride = music_row_stride(s_filter[view]);
        if (used > 0 && y + stride > height) {
            break;
        }
        if (y + MUSIC_ROW_H > height && used > 0) {
            break;
        }
        y += stride;
        view++;
        used++;
    }
    if (used < 1 && count > folders) {
        used = 1;
    }
    {
        int room = MUSIC_POOL - music_folder_shown_count();
        if (room < 1) {
            room = 1;
        }
        if (used > room) {
            used = room;
        }
    }
    return used;
}

static void music_list_clamp_window(void)
{
    int count = music_list_count();
    int folders = music_folder_span();
    int folder_rows = music_folder_rows_shown();
    int total_folder_rows = (folders + MUSIC_FOLDER_COLS - 1) / MUSIC_FOLDER_COLS;
    int max_folder_first = (total_folder_rows - folder_rows) * MUSIC_FOLDER_COLS;
    if (max_folder_first < 0) {
        max_folder_first = 0;
    }
    if (s_folder_first < 0) {
        s_folder_first = 0;
    }
    s_folder_first = (s_folder_first / MUSIC_FOLDER_COLS) * MUSIC_FOLDER_COLS;
    if (s_folder_first > max_folder_first) {
        s_folder_first = max_folder_first;
    }
    if (s_window_first < folders) {
        s_window_first = folders;
    }
    if (s_window_first > count) {
        s_window_first = count;
    }
    s_visible_rows = music_list_rows_fit();
    int max_first = count - s_visible_rows;
    if (max_first < folders) {
        max_first = folders;
    }
    if (s_window_first > max_first) {
        s_window_first = max_first;
        s_visible_rows = music_list_rows_fit();
    }
}

static void music_style_pool_row(int slot, int view)
{
    lv_obj_t *btn = s_pool[slot];
    if (btn == NULL || s_list == NULL) {
        return;
    }

    bool folder = music_view_is_folder(view);
    lv_coord_t row_w = folder ? music_tile_width() : (lv_obj_get_width(s_list) - 24);
    if (row_w < 80) {
        row_w = 80;
    }
    lv_coord_t row_h = folder ? MUSIC_TILE_H : MUSIC_ROW_H;
    lv_obj_set_size(btn, row_w, row_h);
    lv_obj_set_style_min_height(btn, row_h, 0);
    lv_obj_set_style_max_height(btn, row_h, 0);
    lv_obj_set_style_min_width(btn, row_w, 0);
    lv_obj_set_style_max_width(btn, row_w, 0);

    if (s_pool_icon[slot] != NULL) {
        if (folder) {
            lv_label_set_text(s_pool_icon[slot], LV_SYMBOL_DIRECTORY);
            lv_obj_set_style_text_font(s_pool_icon[slot], &lv_font_montserrat_28, 0);
            lv_obj_clear_flag(s_pool_icon[slot], LV_OBJ_FLAG_HIDDEN);
            lv_obj_align(s_pool_icon[slot], LV_ALIGN_TOP_MID, 0, 12);
        } else {
            lv_obj_add_flag(s_pool_icon[slot], LV_OBJ_FLAG_HIDDEN);
        }
    }

    if (s_pool_label[slot] != NULL) {
        if (folder) {
            lv_obj_set_style_text_font(s_pool_label[slot], &lv_font_montserrat_18, 0);
            lv_obj_set_width(s_pool_label[slot], row_w - 12);
            lv_label_set_long_mode(s_pool_label[slot], LV_LABEL_LONG_DOT);
            lv_obj_set_style_text_align(s_pool_label[slot], LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_align(s_pool_label[slot], LV_ALIGN_BOTTOM_MID, 0, -10);
        } else {
            lv_obj_set_style_text_font(s_pool_label[slot], &lv_font_montserrat_28, 0);
            lv_obj_set_width(s_pool_label[slot], row_w - 20);
            lv_label_set_long_mode(s_pool_label[slot], LV_LABEL_LONG_DOT);
            lv_obj_set_style_text_align(s_pool_label[slot], LV_TEXT_ALIGN_LEFT, 0);
            lv_obj_align(s_pool_label[slot], LV_ALIGN_LEFT_MID, 10, 0);
        }
    }
}

static void music_list_refresh_visible(void)
{
    if (s_refreshing || s_list == NULL || s_iterator == NULL) {
        return;
    }
    s_refreshing = true;
    music_list_clamp_window();

    if (s_drawn_first == s_window_first && s_drawn_folder_first == s_folder_first &&
        s_drawn_current == s_current && s_drawn_visible == s_visible_rows) {
        s_refreshing = false;
        return;
    }

    int count = music_list_count();
    int first = s_window_first;
    int y = 0;
    int view = first;
    int pool = 0;
    int tile_w = music_tile_width();
    int folder_shown = music_folder_shown_count();
    char row_text[MUSIC_NAME_MAX + 24];
    if (s_no_hit_label != NULL) {
        if (count == 0) {
            lv_label_set_text(s_no_hit_label, s_search_text[0] != '\0' ? "Nincs talalat" : "Ures mappa");
            lv_obj_clear_flag(s_no_hit_label, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_no_hit_label, LV_OBJ_FLAG_HIDDEN);
        }
    }
    view = s_folder_first;
    while (pool < folder_shown && view < music_folder_span() && pool < MUSIC_POOL) {
        int col = 0;
        while (col < MUSIC_FOLDER_COLS && pool < folder_shown && view < music_folder_span() &&
               pool < MUSIC_POOL) {
            lv_obj_t *btn = s_pool[pool];
            int index = s_filter[view];
            if (btn != NULL) {
                music_format_row(index, row_text, sizeof(row_text));
                music_style_pool_row(pool, index);
                lv_obj_set_pos(btn, 8 + col * (tile_w + MUSIC_TILE_GAP), y);
                if (s_pool_label[pool] != NULL) {
                    music_label_set_if_changed(s_pool_label[pool], row_text);
                }
                s_pool_index[pool] = index;
                if (lv_obj_has_flag(btn, LV_OBJ_FLAG_HIDDEN)) {
                    lv_obj_clear_flag(btn, LV_OBJ_FLAG_HIDDEN);
                }
                lv_color_t want = music_row_color(index);
                if (lv_obj_get_style_bg_color(btn, 0).full != want.full) {
                    lv_obj_set_style_bg_color(btn, want, 0);
                }
            }
            view++;
            pool++;
            col++;
        }
        y += music_folder_row_h();
    }
    y = music_folder_band_h();
    view = first;
    {
        int tracks_drawn = 0;
        while (tracks_drawn < s_visible_rows && view < count && pool < MUSIC_POOL) {
            int index = s_filter[view];
            if (music_view_is_folder(index)) {
                view++;
                continue;
            }
            lv_obj_t *btn = s_pool[pool];
            if (btn != NULL) {
                music_format_row(index, row_text, sizeof(row_text));
                music_style_pool_row(pool, index);
                lv_obj_set_pos(btn, 8, y);
                if (s_pool_label[pool] != NULL) {
                    music_label_set_if_changed(s_pool_label[pool], row_text);
                }
                s_pool_index[pool] = index;
                if (lv_obj_has_flag(btn, LV_OBJ_FLAG_HIDDEN)) {
                    lv_obj_clear_flag(btn, LV_OBJ_FLAG_HIDDEN);
                }
                lv_color_t want = music_row_color(index);
                if (lv_obj_get_style_bg_color(btn, 0).full != want.full) {
                    lv_obj_set_style_bg_color(btn, want, 0);
                }
            }
            y += music_row_stride(index);
            view++;
            pool++;
            tracks_drawn++;
        }
    }
    for (int i = pool; i < MUSIC_POOL; i++) {
        if (s_pool[i] != NULL && !lv_obj_has_flag(s_pool[i], LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_add_flag(s_pool[i], LV_OBJ_FLAG_HIDDEN);
        }
        s_pool_index[i] = MUSIC_VIEW_NONE;
    }

    s_last_first = first;
    s_drawn_first = first;
    s_drawn_folder_first = s_folder_first;
    s_drawn_current = s_current;
    s_drawn_visible = s_visible_rows;
    s_refreshing = false;
}

static void music_search_update_btn(void);

static void music_list_center_current(void)
{
    int pos;
    int folders;
    int visible;
    int saved;

    if (s_list == NULL || s_iterator == NULL || s_current < 0) {
        return;
    }

    folders = music_folder_span();
    pos = music_filter_pos_of(s_current);
    if (pos < folders) {
        s_window_first = folders;
        s_drawn_first = -999;
        music_list_refresh_visible();
        return;
    }

    saved = s_window_first;
    s_window_first = folders;
    visible = music_list_rows_fit();
    s_window_first = saved;
    if (visible < 1) {
        visible = 1;
    }

    s_window_first = pos - (visible / 2);
    if (s_window_first < folders) {
        s_window_first = folders;
    }
    music_list_clamp_window();
    s_drawn_first = -999;
    music_list_refresh_visible();
    ESP_LOGI(TAG, "List center track %d pos %d window %d rows %d",
             s_current, pos, s_window_first, s_visible_rows);
}

static bool music_list_reveal_current(void)
{
    char dir[MUSIC_PATH_MAX];

    if (music_filter_pos_of(s_current) >= 0) {
        return true;
    }
    if (s_iterator == NULL || s_current < 0) {
        return false;
    }

    music_track_dir(s_current, dir, sizeof(dir));
    s_list_follow = true;
    if (s_search_text[0] != '\0') {
        s_search_text[0] = '\0';
        if (s_search != NULL) {
            lv_textarea_set_text(s_search, "");
        }
        music_search_hide_keyboard();
    }
    snprintf(s_browse_dir, sizeof(s_browse_dir), "%s", dir);
    s_folder_first = 0;
    music_search_rebuild();
    music_search_update_btn();
    s_drawn_first = -999;
    s_drawn_folder_first = -999;
    s_drawn_current = -999;
    s_drawn_visible = -999;
    s_list_follow = false;
    ESP_LOGI(TAG, "List follow folder '%s' track %d", dir[0] ? dir : "/", s_current);
    return music_filter_pos_of(s_current) >= 0;
}

static void music_list_show_current(void)
{
    music_list_center_current();
}

static void music_list_follow_current(void)
{
    if (s_list == NULL || s_iterator == NULL || s_current < 0) {
        return;
    }
    music_list_reveal_current();
    music_list_center_current();
}

static void music_list_drag_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_get_act();
    if (indev == NULL || s_list == NULL) {
        return;
    }

    lv_point_t point;
    lv_indev_get_point(indev, &point);
    if (code == LV_EVENT_PRESSED) {
        lv_area_t area;
        s_drag_anchor_y = point.y;
        s_list_dragged = false;
        s_drag_folders = false;
        if (s_list != NULL) {
            lv_obj_get_coords(s_list, &area);
            if ((point.y - area.y1) < music_folder_band_h()) {
                s_drag_folders = true;
            }
        }
        return;
    }
    if (code != LV_EVENT_PRESSING) {
        return;
    }

    lv_coord_t dy = s_drag_anchor_y - point.y;
    if (dy > 220 || dy < -220) {
        s_drag_anchor_y = point.y;
        return;
    }
    if (dy > 24 || dy < -24) {
        s_list_dragged = true;
    }
    int stride = MUSIC_STRIDE;
    int step_items = 1;
    if (s_drag_folders) {
        stride = music_folder_row_h();
        step_items = MUSIC_FOLDER_COLS;
    }
    if (stride < 1) {
        stride = MUSIC_STRIDE;
    }
    if (dy < stride && dy > -stride) {
        return;
    }

    int steps = dy / stride;
    if (steps == 0) {
        return;
    }
    if (s_drag_folders) {
        s_folder_first += steps * step_items;
    } else {
        s_window_first += steps;
    }
    s_drag_anchor_y -= (lv_coord_t)(steps * stride);
    music_list_refresh_visible();
}

static void music_highlight_visible(void)
{
    char row_text[MUSIC_NAME_MAX + 24];
    for (int i = 0; i < MUSIC_POOL; i++) {
        if (s_pool[i] == NULL || s_pool_index[i] == MUSIC_VIEW_NONE) {
            continue;
        }
        music_format_row(s_pool_index[i], row_text, sizeof(row_text));
        if (s_pool_label[i] != NULL) {
            music_label_set_if_changed(s_pool_label[i], row_text);
        }
        lv_color_t want = music_row_color(s_pool_index[i]);
        if (lv_obj_get_style_bg_color(s_pool[i], 0).full != want.full) {
            lv_obj_set_style_bg_color(s_pool[i], want, 0);
        }
    }
}

static bool music_player_busy(void)
{
    audio_player_state_t state = audio_player_get_state();
    return state == AUDIO_PLAYER_STATE_PLAYING || state == AUDIO_PLAYER_STATE_PAUSE;
}

static void music_request_stop(void)
{
    if (!music_player_busy()) {
        s_stop_sent = true;
        return;
    }
    if (audio_player_stop() == ESP_OK) {
        s_stop_sent = true;
    } else {
        s_stop_sent = false;
        ESP_LOGW(TAG, "Stop before next track failed");
    }
}

static bool music_wait_stopped(uint32_t gen)
{
    for (int i = 0; i < 150; i++) {
        if (gen != s_play_gen) {
            return false;
        }
        if (!music_player_busy()) {
            return true;
        }
        if ((i % 8) == 0) {
            music_request_stop();
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    ESP_LOGW(TAG, "Stop wait timed out, state %d", (int)audio_player_get_state());
    return !music_player_busy();
}

static void music_play_worker(void *arg)
{
    LV_UNUSED(arg);
    uint32_t seen = 0;
    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        uint32_t gen = s_play_gen;
        if (gen == seen) {
            continue;
        }
        seen = gen;

        int index = s_pending_play_index;
        s_stop_sent = false;
        music_request_stop();
        if (!music_wait_stopped(gen)) {
            if (gen == s_play_gen) {
                ESP_LOGE(TAG, "Track change aborted, player still busy");
                s_switching = false;
                s_pending_play_index = -1;
                s_play_ui_dirty = true;
            }
            continue;
        }
        if (gen != s_play_gen) {
            continue;
        }
        if (index < 0 || s_iterator == NULL) {
            s_switching = false;
            s_pending_play_index = -1;
            s_play_ui_dirty = true;
            continue;
        }

        file_iterator_set_index(s_iterator, (size_t)index);
        if (bsp_extra_player_play_index(s_iterator, index) != ESP_OK) {
            ESP_LOGE(TAG, "Play failed, index %d", index);
            if (gen == s_play_gen) {
                s_switching = false;
                s_pending_play_index = -1;
            }
        } else if (gen == s_play_gen) {
            s_pending_play_index = -1;
            s_switching = false;
            ESP_LOGI(TAG, "Track change started, index %d", index);
        }
        s_stop_sent = false;
        s_play_ui_dirty = true;
    }
}

static void music_play_index(int index)
{
    if (s_iterator == NULL || s_iterator->count == 0) {
        return;
    }
    if (index < 0) {
        index = (int)s_iterator->count - 1;
    }
    if (index >= (int)s_iterator->count) {
        index = 0;
    }

    s_current = index;
    s_user_paused = false;
    s_resume_pending = false;
    s_track_ended = false;
    s_expect_auto_next = false;
    s_switching = true;
    s_pending_play_index = index;
    s_stop_sent = false;
    s_play_gen = s_play_gen + 1;
    music_order_sync_current();
    music_list_follow_current();
    music_ui_update_now();
    music_highlight_visible();
    music_ui_update_play_btn();
    music_toast_show_track(index);

    if (s_play_task != NULL) {
        xTaskNotifyGive(s_play_task);
    }
}

static void music_play_step(int step)
{
    if (s_iterator == NULL || s_iterator->count == 0) {
        return;
    }
    if (s_order == NULL || s_order_count == 0 ||
        (!s_shuffle && s_order_count != s_iterator->count)) {
        music_order_rebuild(s_current);
    }
    if (s_order == NULL || s_order_count == 0) {
        music_play_index(s_current + step);
        return;
    }

    s_order_pos += step;
    if (s_order_pos < 0) {
        if (s_shuffle) {
            music_order_rebuild(s_current);
        }
        s_order_pos = (int)s_order_count - 1;
    } else if ((size_t)s_order_pos >= s_order_count) {
        if (s_shuffle) {
            music_order_rebuild(-1);
        }
        s_order_pos = 0;
    }
    music_play_index(s_order[s_order_pos]);
}

static void music_search_refresh_list(void);

static void music_count_click_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (!music_input_ready()) {
        return;
    }
    if (s_browse_dir[0] == '\0' || s_search_text[0] != '\0') {
        return;
    }
    music_search_hide_keyboard();
    music_browse_up();
    music_search_refresh_list();
}

static void music_row_event_cb(lv_event_t *e)
{
    if (!music_input_ready() || s_list_dragged) {
        return;
    }
    int pool_i = (int)(intptr_t)lv_event_get_user_data(e);
    if (pool_i < 0 || pool_i >= MUSIC_POOL) {
        return;
    }
    int view = s_pool_index[pool_i];
    if (view == MUSIC_VIEW_NONE) {
        return;
    }
    music_search_hide_keyboard();
    if (view == MUSIC_VIEW_UP) {
        music_browse_up();
        music_search_refresh_list();
        return;
    }
    if (music_view_is_folder(view)) {
        music_browse_enter(music_view_folder_index(view));
        music_search_refresh_list();
        return;
    }
    if (view >= 0) {
        music_play_index(view);
    }
}

static void music_prev_event_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (!music_input_ready()) {
        return;
    }
    music_play_step(-1);
}

static void music_next_event_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (!music_input_ready()) {
        return;
    }
    music_play_step(1);
}

static void music_toggle_play(void)
{
    if (s_iterator == NULL || s_iterator->count == 0) {
        return;
    }

    if (s_switching || s_pending_play_index >= 0) {
        ESP_LOGI(TAG, "Play tap ignored while track is starting");
        return;
    }

    audio_player_state_t state = audio_player_get_state();
    ESP_LOGI(TAG, "Play tap, state %d", (int)state);
    if (state == AUDIO_PLAYER_STATE_PLAYING) {
        s_user_paused = true;
        s_resume_pending = false;
        s_expect_auto_next = false;
        if (audio_player_pause() != ESP_OK) {
            ESP_LOGW(TAG, "Pause request failed");
        }
    } else if (state == AUDIO_PLAYER_STATE_PAUSE) {
        s_user_paused = false;
        if (audio_player_resume() != ESP_OK) {
            ESP_LOGW(TAG, "Resume failed, restart track %d", s_current);
            music_play_index(s_current);
            return;
        }
        s_resume_pending = true;
        s_resume_tick = lv_tick_get();
    } else {
        music_play_index(s_current);
        return;
    }
    s_play_ui_dirty = true;
    music_ui_update_play_btn();
}

static void music_play_event_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (!music_input_ready()) {
        return;
    }
    music_toggle_play();
}

extern "C" void phone_screen_wake(void);

static void music_bt_media_poll(void)
{
    if (!s_ui_active) {
        return;
    }

    for (;;) {
        int cmd = music_bt_take_media_command();
        if (cmd == MUSIC_BT_MEDIA_NONE) {
            break;
        }
        phone_screen_wake();
        ESP_LOGI(TAG, "BT remote %d", cmd);
        if (cmd == MUSIC_BT_MEDIA_PLAY) {
            audio_player_state_t state = audio_player_get_state();
            if (state != AUDIO_PLAYER_STATE_PLAYING) {
                music_toggle_play();
            }
        } else if (cmd == MUSIC_BT_MEDIA_PAUSE || cmd == MUSIC_BT_MEDIA_STOP) {
            if (audio_player_get_state() == AUDIO_PLAYER_STATE_PLAYING) {
                music_toggle_play();
            }
        } else if (cmd == MUSIC_BT_MEDIA_NEXT) {
            music_play_step(1);
        } else if (cmd == MUSIC_BT_MEDIA_PREV) {
            music_play_step(-1);
        } else if (cmd == MUSIC_BT_MEDIA_VOL_UP) {
            music_volume_apply(bsp_extra_codec_volume_get() + 5, true);
            ESP_LOGI(TAG, "BT remote volume up %d%%", bsp_extra_codec_volume_get());
        } else if (cmd == MUSIC_BT_MEDIA_VOL_DOWN) {
            music_volume_apply(bsp_extra_codec_volume_get() - 5, true);
            ESP_LOGI(TAG, "BT remote volume down %d%%", bsp_extra_codec_volume_get());
        }
    }

    int peer_pct = 0;
    if (music_bt_take_peer_volume(&peer_pct)) {
        bool local_hold = s_vol_drag ||
                          (s_vol_local_tick != 0 && lv_tick_elaps(s_vol_local_tick) < 800);
        if (local_hold) {
            ESP_LOGI(TAG, "BT peer volume ignored %d%%", peer_pct);
        } else if (peer_pct == bsp_extra_codec_volume_get()) {
            ESP_LOGI(TAG, "BT peer volume same %d%%", peer_pct);
        } else {
            phone_screen_wake();
            music_volume_apply_ex(peer_pct, false, false, true);
            ESP_LOGI(TAG, "BT remote volume %d%%", peer_pct);
        }
    }
}

static void music_shuffle_event_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (!music_input_ready() || s_switching) {
        return;
    }
    s_shuffle = !s_shuffle;
    music_order_rebuild(s_current);
    music_shuffle_update_btn();
    ESP_LOGI(TAG, "Shuffle %s", s_shuffle ? "on" : "off");
}

static void music_volume_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t *slider = lv_event_get_target(e);
    if (slider == NULL) {
        return;
    }
    if (code == LV_EVENT_PRESSED) {
        s_vol_drag = true;
        s_vol_local_tick = lv_tick_get();
        return;
    }
    if (code == LV_EVENT_PRESS_LOST) {
        s_vol_drag = false;
        s_vol_local_tick = lv_tick_get();
        return;
    }
    int volume = (int)lv_slider_get_value(slider);
    bool save = (code == LV_EVENT_RELEASED);
    if (save) {
        s_vol_drag = false;
    }
    s_vol_local_tick = lv_tick_get();
    music_volume_apply_ex(volume, save, true, false);
    if (save) {
        ESP_LOGI(TAG, "Volume slider %d%%", volume);
    }
}

static void music_repeat_event_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (!music_input_ready()) {
        return;
    }
    s_repeat = (s_repeat + 1) % 3;
    music_repeat_update_btn();
    ESP_LOGI(TAG, "Repeat %d", s_repeat);
}

static void music_progress_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED || code == LV_EVENT_PRESSING) {
        s_prog_drag = true;
        return;
    }
    if (code != LV_EVENT_RELEASED && code != LV_EVENT_PRESS_LOST) {
        return;
    }
    s_prog_drag = false;
    if (s_prog_slider == NULL) {
        return;
    }
    int value = (int)lv_slider_get_value(s_prog_slider);
    int percent = value / 10;
    if (audio_player_seek_percent(percent) == ESP_OK) {
        ESP_LOGI(TAG, "Seek %d%%", percent);
    }
}

static void music_audio_cb(audio_player_cb_ctx_t *ctx)
{
    if (ctx == NULL) {
        return;
    }
    if (ctx->audio_event == AUDIO_PLAYER_CALLBACK_EVENT_PLAYING) {
        s_switching = false;
        s_track_ended = false;
        s_user_paused = false;
        s_resume_pending = false;
        s_expect_auto_next = true;
        s_play_started_tick = xTaskGetTickCount();
        s_play_ui_dirty = true;
        ESP_LOGI(TAG, "Playback started");
    } else if (ctx->audio_event == AUDIO_PLAYER_CALLBACK_EVENT_PAUSE) {
        if (!s_resume_pending) {
            s_user_paused = true;
        }
        s_expect_auto_next = false;
        s_play_ui_dirty = true;
        ESP_LOGI(TAG, "Playback paused");
    } else if (ctx->audio_event == AUDIO_PLAYER_CALLBACK_EVENT_IDLE) {
        s_play_ui_dirty = true;
        if (!s_switching && !s_user_paused && s_ui_active) {
            s_track_ended = true;
        }
    }
}

static void music_end_timer_cb(lv_timer_t *timer)
{
    LV_UNUSED(timer);
    audio_player_state_t state = audio_player_get_state();

    music_bt_media_poll();

    if (s_ui_active) {
        music_ui_update_play_btn();
        music_progress_refresh();
    }
    s_play_ui_dirty = false;

    if (s_resume_pending && !s_user_paused) {
        if (state == AUDIO_PLAYER_STATE_PLAYING) {
            s_resume_pending = false;
        } else if (lv_tick_elaps(s_resume_tick) >= 400) {
            s_resume_pending = false;
            ESP_LOGW(TAG, "Resume stayed paused, restart track %d", s_current);
            music_play_index(s_current);
            return;
        }
    }

    if (s_pending_play_index >= 0 || s_switching) {
        if (state == AUDIO_PLAYER_STATE_PLAYING && s_pending_play_index < 0) {
            s_switching = false;
            s_expect_auto_next = !s_user_paused;
        }
        return;
    }

    if (state == AUDIO_PLAYER_STATE_PLAYING) {
        s_expect_auto_next = !s_user_paused;
    }

    if (!s_ui_active || s_user_paused) {
        return;
    }
    if (state != AUDIO_PLAYER_STATE_IDLE) {
        return;
    }
    if (!s_track_ended && !s_expect_auto_next) {
        return;
    }
    if (s_play_started_tick != 0 &&
        (xTaskGetTickCount() - s_play_started_tick) < pdMS_TO_TICKS(800)) {
        return;
    }

    s_track_ended = false;
    s_expect_auto_next = false;
    if (s_repeat == 0) {
        ESP_LOGI(TAG, "Track ended, stop");
        music_ui_update_play_btn();
        return;
    }
    if (s_repeat == 2) {
        ESP_LOGI(TAG, "Track ended, repeat");
        music_play_index(s_current);
        return;
    }

    ESP_LOGI(TAG, "Track ended, next");
    music_play_step(1);
}

static lv_obj_t *music_make_ctrl_btn(lv_obj_t *parent, const char *symbol, lv_event_cb_t cb, uint32_t color)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_size(btn, 112, 70);
    lv_obj_set_style_radius(btn, 16, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(color), 0);
    music_btn_quiet(btn);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *label = lv_label_create(btn);
    lv_label_set_text(label, symbol);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_28, 0);
    lv_obj_center(label);
    return btn;
}

static void music_bt_refresh_ui(void)
{
    if (s_bt_panel == NULL || s_bt_status == NULL) {
        return;
    }

    music_bt_view_t view;
    if (!music_bt_get_view(&view)) {
        return;
    }
    const char *shown = lv_label_get_text(s_bt_status);
    if (shown == NULL || strcmp(shown, view.status) != 0) {
        lv_label_set_text(s_bt_status, view.status);
    }

    for (int i = 0; i < 8; i++) {
        if (s_bt_rows[i] == NULL) {
            continue;
        }
        if (i < view.device_count) {
            if (s_bt_row_labels[i] != NULL) {
                const char *row_shown = lv_label_get_text(s_bt_row_labels[i]);
                if (row_shown == NULL || strcmp(row_shown, view.names[i]) != 0) {
                    lv_label_set_text(s_bt_row_labels[i], view.names[i]);
                }
            }
            lv_color_t want = (i == s_bt_selected) ? lv_color_hex(MUSIC_COL_PLAY)
                                                   : lv_color_hex((i % 2) ? MUSIC_COL_ROW_B : MUSIC_COL_ROW_A);
            if (lv_obj_get_style_bg_color(s_bt_rows[i], 0).full != want.full) {
                lv_obj_set_style_bg_color(s_bt_rows[i], want, 0);
            }
            if (lv_obj_has_flag(s_bt_rows[i], LV_OBJ_FLAG_HIDDEN)) {
                lv_obj_clear_flag(s_bt_rows[i], LV_OBJ_FLAG_HIDDEN);
            }
        } else if (!lv_obj_has_flag(s_bt_rows[i], LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_add_flag(s_bt_rows[i], LV_OBJ_FLAG_HIDDEN);
        }
    }

    if (s_bt_btn != NULL) {
        lv_color_t want = view.connected ? lv_color_hex(MUSIC_COL_BT_ON) : lv_color_hex(MUSIC_COL_BT);
        if (lv_obj_get_style_bg_color(s_bt_btn, 0).full != want.full) {
            lv_obj_set_style_bg_color(s_bt_btn, want, 0);
        }
    }
}

static void music_bt_timer_cb(lv_timer_t *timer)
{
    LV_UNUSED(timer);
    if (s_ui_active && s_bt_panel != NULL && !lv_obj_has_flag(s_bt_panel, LV_OBJ_FLAG_HIDDEN)) {
        music_bt_refresh_ui();
    } else if (s_ui_active && s_bt_btn != NULL) {
        music_bt_view_t view;
        if (!music_bt_get_view(&view)) {
            return;
        }
        lv_color_t want = view.connected ? lv_color_hex(MUSIC_COL_BT_ON) : lv_color_hex(MUSIC_COL_BT);
        if (lv_obj_get_style_bg_color(s_bt_btn, 0).full != want.full) {
            lv_obj_set_style_bg_color(s_bt_btn, want, 0);
        }
    }
}

static void music_bt_open_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (!music_input_ready() || s_bt_panel == NULL) {
        return;
    }
    music_search_hide_keyboard();
    lv_obj_clear_flag(s_bt_panel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_bt_panel);
    music_bt_request_panel_open();
    music_bt_refresh_ui();
}

static void music_bt_close_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (s_bt_panel != NULL) {
        lv_obj_add_flag(s_bt_panel, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_vol_slider != NULL) {
        lv_obj_move_foreground(s_vol_slider);
    }
    if (s_vol_label != NULL) {
        lv_obj_move_foreground(s_vol_label);
    }
}

static void music_bt_scan_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    music_bt_request_scan();
    music_bt_refresh_ui();
}

static void music_bt_reconn_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    music_bt_request_reconnect();
}

static void music_bt_disc_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    music_bt_request_disconnect();
}

static void music_bt_c6_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    music_bt_request_install_c6();
    music_bt_refresh_ui();
}

static bool s_bt_row_forgotten = false;

static void music_bt_clear_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    s_bt_selected = -1;
    music_bt_request_clear();
    music_bt_refresh_ui();
}

static void music_bt_row_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    int index = (int)(intptr_t)lv_event_get_user_data(e);
    if (index < 0 || index >= 8 || s_bt_rows[index] == NULL) {
        return;
    }
    if (code == LV_EVENT_LONG_PRESSED) {
        s_bt_row_forgotten = true;
        s_bt_selected = -1;
        music_bt_request_forget(index);
        music_bt_refresh_ui();
        return;
    }
    if (code != LV_EVENT_CLICKED) {
        return;
    }
    if (s_bt_row_forgotten) {
        s_bt_row_forgotten = false;
        return;
    }
    music_bt_view_t view;
    if (music_bt_get_view(&view) && view.busy && !view.scanning) {
        return;
    }
    s_bt_selected = index;
    for (int i = 0; i < 8; i++) {
        if (s_bt_rows[i] == NULL || lv_obj_has_flag(s_bt_rows[i], LV_OBJ_FLAG_HIDDEN)) {
            continue;
        }
        lv_obj_set_style_bg_color(s_bt_rows[i],
                                  (i == s_bt_selected) ? lv_color_hex(MUSIC_COL_PLAY)
                                                       : lv_color_hex((i % 2) ? MUSIC_COL_ROW_B : MUSIC_COL_ROW_A),
                                  0);
    }
    if (s_bt_status != NULL && s_bt_row_labels[index] != NULL) {
        const char *name = lv_label_get_text(s_bt_row_labels[index]);
        char text[96];
        snprintf(text, sizeof(text), "Kapcsolodas: %s", (name != NULL && name[0] != '\0') ? name : "BT");
        lv_label_set_text(s_bt_status, text);
    }
    ESP_LOGI(TAG, "BT row selected %d", index);
    music_bt_request_connect(index);
}

static lv_obj_t *music_bt_make_btn(lv_obj_t *parent, const char *text, lv_event_cb_t cb, uint32_t color)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_size(btn, 230, 78);
    lv_obj_set_style_radius(btn, 16, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(color), 0);
    music_btn_quiet(btn);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *label = lv_label_create(btn);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_22, 0);
    lv_obj_center(label);
    return btn;
}

static void music_bt_panel_create(lv_obj_t *scr, lv_coord_t scr_w, lv_coord_t scr_h)
{
    s_bt_panel = lv_obj_create(scr);
    lv_obj_set_size(s_bt_panel, scr_w, scr_h);
    lv_obj_align(s_bt_panel, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(s_bt_panel, lv_color_hex(MUSIC_COL_BG), 0);
    lv_obj_set_style_bg_opa(s_bt_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_bt_panel, 0, 0);
    lv_obj_set_style_pad_all(s_bt_panel, 16, 0);
    lv_obj_clear_flag(s_bt_panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_bt_panel, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *title = lv_label_create(s_bt_panel);
    lv_label_set_text(title, "Bluetooth");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(MUSIC_COL_TITLE), 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 8, 8);

    s_bt_status = lv_label_create(s_bt_panel);
    lv_obj_set_width(s_bt_status, scr_w - 48);
    lv_label_set_long_mode(s_bt_status, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(s_bt_status, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_bt_status, lv_color_hex(MUSIC_COL_NOW), 0);
    lv_obj_align(s_bt_status, LV_ALIGN_TOP_LEFT, 8, 52);

    lv_obj_t *hint = lv_label_create(s_bt_panel);
    lv_label_set_text(hint, "Hosszan nyomva egy eszkoz torolheto");
    lv_obj_set_style_text_font(hint, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(MUSIC_COL_COUNT), 0);
    lv_obj_align(hint, LV_ALIGN_TOP_LEFT, 8, 78);

    for (int i = 0; i < 8; i++) {
        lv_obj_t *row = lv_btn_create(s_bt_panel);
        lv_obj_set_size(row, scr_w - 48, 72);
        lv_obj_align(row, LV_ALIGN_TOP_MID, 0, 108 + i * 80);
        lv_obj_set_style_bg_color(row, lv_color_hex((i % 2) ? MUSIC_COL_ROW_B : MUSIC_COL_ROW_A), 0);
        music_btn_quiet(row);
        lv_obj_add_event_cb(row, music_bt_row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_add_event_cb(row, music_bt_row_cb, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)i);
        lv_obj_t *label = lv_label_create(row);
        lv_label_set_text(label, "");
        lv_obj_set_style_text_font(label, &lv_font_montserrat_24, 0);
        lv_obj_align(label, LV_ALIGN_LEFT_MID, 12, 0);
        lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
        s_bt_rows[i] = row;
        s_bt_row_labels[i] = label;
    }

    lv_obj_t *row1 = lv_obj_create(s_bt_panel);
    lv_obj_set_size(row1, scr_w - 32, 90);
    lv_obj_align(row1, LV_ALIGN_BOTTOM_MID, 0, -168);
    lv_obj_set_style_bg_opa(row1, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row1, 0, 0);
    lv_obj_set_style_pad_all(row1, 0, 0);
    lv_obj_clear_flag(row1, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(row1, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row1, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    music_bt_make_btn(row1, "Kereses", music_bt_scan_cb, MUSIC_COL_PLAY);
    music_bt_make_btn(row1, "Ujra", music_bt_reconn_cb, MUSIC_COL_SHUFFLE_ON);
    music_bt_make_btn(row1, "Bontas", music_bt_disc_cb, MUSIC_COL_DANGER);

    lv_obj_t *row2 = lv_obj_create(s_bt_panel);
    lv_obj_set_size(row2, scr_w - 32, 90);
    lv_obj_align(row2, LV_ALIGN_BOTTOM_MID, 0, -64);
    lv_obj_set_style_bg_opa(row2, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row2, 0, 0);
    lv_obj_set_style_pad_all(row2, 0, 0);
    lv_obj_clear_flag(row2, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(row2, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row2, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    music_bt_make_btn(row2, "Torles", music_bt_clear_cb, MUSIC_COL_DANGER);
    music_bt_make_btn(row2, "C6 telepites", music_bt_c6_cb, MUSIC_COL_SHUFFLE);
    music_bt_make_btn(row2, "Bezar", music_bt_close_cb, MUSIC_COL_PREV);
}

static void music_search_event_cb(lv_event_t *e);
static void music_search_clear_cb(lv_event_t *e);
static void music_search_btn_cb(lv_event_t *e);
static void music_keyboard_event_cb(lv_event_t *e);
static void music_search_refresh_list(void);
static void music_search_update_btn(void);
static void music_search_show_keyboard(void);

static void music_ui_create(void)
{
    lv_obj_t *scr = lv_scr_act();
    lv_obj_clean(scr);
    music_ui_clear_refs();

    lv_obj_set_style_bg_color(scr, lv_color_hex(MUSIC_COL_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    s_title_label = lv_label_create(scr);
    lv_label_set_text(s_title_label, "Zeneszamok");
    lv_obj_set_style_text_font(s_title_label, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_title_label, lv_color_hex(MUSIC_COL_TITLE), 0);
    lv_obj_align(s_title_label, LV_ALIGN_TOP_LEFT, 24, 12);

    s_back_btn = lv_btn_create(scr);
    lv_obj_set_size(s_back_btn, 72, 44);
    lv_obj_align(s_back_btn, LV_ALIGN_TOP_LEFT, 16, 10);
    lv_obj_set_style_radius(s_back_btn, 12, 0);
    lv_obj_set_style_bg_color(s_back_btn, lv_color_hex(MUSIC_COL_PREV), 0);
    music_btn_quiet(s_back_btn);
    lv_obj_add_event_cb(s_back_btn, music_count_click_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *back_label = lv_label_create(s_back_btn);
    lv_label_set_text(back_label, LV_SYMBOL_LEFT);
    lv_obj_set_style_text_font(back_label, &lv_font_montserrat_22, 0);
    lv_obj_center(back_label);
    lv_obj_add_flag(s_back_btn, LV_OBJ_FLAG_HIDDEN);

    s_count_label = lv_label_create(scr);
    lv_obj_set_style_text_font(s_count_label, &lv_font_montserrat_22, 0);
    lv_obj_set_style_text_color(s_count_label, lv_color_hex(MUSIC_COL_COUNT), 0);
    lv_obj_set_size(s_count_label, 300, 44);
    lv_label_set_long_mode(s_count_label, LV_LABEL_LONG_DOT);
    lv_obj_align(s_count_label, LV_ALIGN_TOP_LEFT, 220, 12);

    s_search_btn = lv_btn_create(scr);
    lv_obj_set_size(s_search_btn, 132, 44);
    lv_obj_align(s_search_btn, LV_ALIGN_TOP_RIGHT, -112, 10);
    lv_obj_set_style_radius(s_search_btn, 12, 0);
    lv_obj_set_style_bg_color(s_search_btn, lv_color_hex(MUSIC_COL_PREV), 0);
    music_btn_quiet(s_search_btn);
    lv_obj_add_event_cb(s_search_btn, music_search_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_search_btn, music_search_clear_cb, LV_EVENT_LONG_PRESSED, NULL);
    s_search_btn_label = lv_label_create(s_search_btn);
    lv_label_set_text(s_search_btn_label, "Kereses");
    lv_label_set_long_mode(s_search_btn_label, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_search_btn_label, 116);
    lv_obj_set_style_text_align(s_search_btn_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_search_btn_label, &lv_font_montserrat_20, 0);
    lv_obj_center(s_search_btn_label);

    s_bt_btn = lv_btn_create(scr);
    lv_obj_set_size(s_bt_btn, 88, 44);
    lv_obj_align(s_bt_btn, LV_ALIGN_TOP_RIGHT, -16, 10);
    lv_obj_set_style_radius(s_bt_btn, 12, 0);
    lv_obj_set_style_bg_color(s_bt_btn, lv_color_hex(MUSIC_COL_BT), 0);
    music_btn_quiet(s_bt_btn);
    lv_obj_add_event_cb(s_bt_btn, music_bt_open_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bt_label = lv_label_create(s_bt_btn);
    lv_label_set_text(bt_label, "BT");
    lv_obj_set_style_text_font(bt_label, &lv_font_montserrat_20, 0);
    lv_obj_center(bt_label);

    music_search_rebuild();
    music_search_update_btn();

    size_t count = (s_iterator != NULL) ? s_iterator->count : 0;
    char count_text[32];
    snprintf(count_text, sizeof(count_text), "%u dal", (unsigned)count);
    lv_label_set_text(s_count_label, count_text);

    lv_obj_update_layout(scr);
    lv_coord_t scr_w = lv_obj_get_width(scr);
    lv_coord_t list_h = lv_obj_get_height(scr) - MUSIC_HEADER_H - MUSIC_PROG_H - MUSIC_FOOTER_H;
    if (list_h < 200) {
        list_h = 200;
    }
    if (scr_w < 200) {
        scr_w = 200;
    }

    s_search = lv_textarea_create(scr);
    lv_obj_set_size(s_search, scr_w - 32, 56);
    lv_obj_align(s_search, LV_ALIGN_BOTTOM_MID, 0, -528);
    lv_textarea_set_one_line(s_search, true);
    lv_textarea_set_max_length(s_search, MUSIC_SEARCH_MAX - 1);
    lv_textarea_set_placeholder_text(s_search, "Kereses");
    lv_textarea_set_text(s_search, s_search_text);
    lv_obj_set_style_text_font(s_search, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_font(s_search, &lv_font_montserrat_28, LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_bg_color(s_search, lv_color_hex(MUSIC_COL_SEARCH), 0);
    lv_obj_set_style_text_color(s_search, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_pad_top(s_search, 10, 0);
    lv_obj_set_style_pad_bottom(s_search, 8, 0);
    lv_obj_add_event_cb(s_search, music_search_event_cb, LV_EVENT_ALL, NULL);
    lv_obj_add_flag(s_search, LV_OBJ_FLAG_HIDDEN);

    lv_coord_t list_w = scr_w - MUSIC_VOL_W;
    if (list_w < 200) {
        list_w = 200;
    }

    s_vol_label = lv_label_create(scr);
    lv_obj_set_style_text_font(s_vol_label, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_vol_label, lv_color_hex(MUSIC_COL_TITLE), 0);
    lv_obj_align(s_vol_label, LV_ALIGN_TOP_RIGHT, -16, MUSIC_HEADER_H + 8);

    s_vol_slider = lv_slider_create(scr);
    lv_obj_set_size(s_vol_slider, 64, list_h - 56);
    lv_obj_align(s_vol_slider, LV_ALIGN_TOP_RIGHT, -14, MUSIC_HEADER_H + 44);
    lv_obj_set_ext_click_area(s_vol_slider, 20);
    lv_obj_add_flag(s_vol_slider, LV_OBJ_FLAG_CLICKABLE);
    lv_slider_set_range(s_vol_slider, 0, 100);
    lv_obj_set_style_radius(s_vol_slider, 16, LV_PART_MAIN);
    lv_obj_set_style_radius(s_vol_slider, 16, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_vol_slider, lv_color_hex(MUSIC_COL_TRACK), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_vol_slider, lv_color_hex(MUSIC_COL_PLAY), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_vol_slider, lv_color_hex(MUSIC_COL_TITLE), LV_PART_KNOB);
    lv_obj_set_style_pad_all(s_vol_slider, 14, LV_PART_KNOB);
    lv_obj_set_style_radius(s_vol_slider, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_add_event_cb(s_vol_slider, music_volume_event_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_vol_slider, music_volume_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_vol_slider, music_volume_event_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_vol_slider, music_volume_event_cb, LV_EVENT_PRESS_LOST, NULL);
    lv_obj_move_foreground(s_vol_slider);

    s_list = lv_obj_create(scr);
    lv_obj_set_size(s_list, list_w, list_h);
    lv_obj_align(s_list, LV_ALIGN_TOP_LEFT, 0, MUSIC_HEADER_H);
    lv_obj_set_style_pad_all(s_list, 0, 0);
    lv_obj_set_style_bg_color(s_list, lv_color_hex(MUSIC_COL_BG), 0);
    lv_obj_set_style_bg_opa(s_list, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_list, 0, 0);
    lv_obj_clear_flag(s_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(s_list, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(s_list, music_list_drag_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_list, music_list_drag_cb, LV_EVENT_PRESSING, NULL);

    s_no_hit_label = lv_label_create(s_list);
    lv_label_set_text(s_no_hit_label, "Nincs talalat");
    lv_obj_set_style_text_font(s_no_hit_label, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(s_no_hit_label, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(s_no_hit_label, LV_ALIGN_TOP_LEFT, 24, 16);
    lv_obj_add_flag(s_no_hit_label, LV_OBJ_FLAG_HIDDEN);

    if (count == 0) {
        lv_obj_t *empty = lv_label_create(s_list);
        lv_label_set_text(empty, "Nincs MP3 az SD kartyan");
        lv_obj_set_style_text_font(empty, &lv_font_montserrat_24, 0);
        lv_obj_set_style_text_color(empty, lv_color_hex(0xFFFFFF), 0);
        lv_obj_align(empty, LV_ALIGN_TOP_LEFT, 24, 16);
        music_ui_update_now();
    } else {
        lv_coord_t row_w = list_w - 24;
        if (row_w < 120) {
            row_w = 120;
        }
        for (int i = 0; i < MUSIC_POOL; i++) {
            lv_obj_t *btn = lv_btn_create(s_list);
            lv_obj_set_size(btn, row_w, MUSIC_ROW_H);
            lv_obj_set_pos(btn, 8, i * MUSIC_STRIDE);
            lv_obj_set_style_radius(btn, 10, 0);
            lv_obj_set_style_bg_color(btn, lv_color_hex(MUSIC_COL_ROW_A), 0);
            music_btn_quiet(btn);
            lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_add_event_cb(btn, music_row_event_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
            lv_obj_add_event_cb(btn, music_list_drag_cb, LV_EVENT_PRESSED, NULL);
            lv_obj_add_event_cb(btn, music_list_drag_cb, LV_EVENT_PRESSING, NULL);

            lv_obj_t *icon = lv_label_create(btn);
            lv_label_set_text(icon, LV_SYMBOL_DIRECTORY);
            lv_obj_set_style_text_font(icon, &lv_font_montserrat_16, 0);
            lv_obj_set_style_text_color(icon, lv_color_hex(0xFFFFFF), 0);
            lv_obj_align(icon, LV_ALIGN_LEFT_MID, 8, 0);
            lv_obj_add_flag(icon, LV_OBJ_FLAG_HIDDEN);

            lv_obj_t *label = lv_label_create(btn);
            lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
            lv_obj_set_width(label, row_w - 20);
            lv_obj_set_style_text_font(label, &lv_font_montserrat_28, 0);
            lv_obj_set_style_text_color(label, lv_color_hex(0xFFFFFF), 0);
            lv_obj_align(label, LV_ALIGN_LEFT_MID, 10, 0);

            s_pool[i] = btn;
            s_pool_label[i] = label;
            s_pool_icon[i] = icon;
            s_pool_index[i] = MUSIC_VIEW_NONE;
        }
        if (s_current < 0 || (size_t)s_current >= count) {
            s_current = 0;
        }
        music_ui_update_now();
        music_list_show_current();
    }

    s_toast = lv_label_create(scr);
    lv_obj_set_width(s_toast, list_w - 32);
    lv_label_set_long_mode(s_toast, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(s_toast, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_toast, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_bg_color(s_toast, lv_color_hex(MUSIC_COL_TOAST), 0);
    lv_obj_set_style_bg_opa(s_toast, LV_OPA_80, 0);
    lv_obj_set_style_pad_all(s_toast, 16, 0);
    lv_obj_set_style_radius(s_toast, 12, 0);
    lv_obj_set_style_text_align(s_toast, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_toast, LV_ALIGN_CENTER, -((MUSIC_VOL_W) / 2), 0);
    lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *prog_row = lv_obj_create(scr);
    lv_obj_set_size(prog_row, scr_w, MUSIC_PROG_H);
    lv_obj_align(prog_row, LV_ALIGN_BOTTOM_MID, 0, -MUSIC_FOOTER_H);
    lv_obj_set_style_bg_color(prog_row, lv_color_hex(MUSIC_COL_FOOTER), 0);
    lv_obj_set_style_bg_opa(prog_row, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(prog_row, 0, 0);
    lv_obj_set_style_pad_all(prog_row, 6, 0);
    lv_obj_clear_flag(prog_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_move_foreground(prog_row);

    s_time_label = lv_label_create(prog_row);
    lv_label_set_text(s_time_label, "0:00 / 0:00");
    lv_obj_set_style_text_font(s_time_label, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_time_label, lv_color_hex(MUSIC_COL_NOW), 0);
    lv_obj_align(s_time_label, LV_ALIGN_TOP_MID, 0, 0);

    s_prog_slider = lv_slider_create(prog_row);
    lv_obj_set_size(s_prog_slider, scr_w - 48, 24);
    lv_obj_align(s_prog_slider, LV_ALIGN_BOTTOM_MID, 0, -2);
    lv_slider_set_range(s_prog_slider, 0, 1000);
    lv_obj_set_style_bg_color(s_prog_slider, lv_color_hex(MUSIC_COL_TRACK), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_prog_slider, lv_color_hex(MUSIC_COL_NOW), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_prog_slider, lv_color_hex(MUSIC_COL_TITLE), LV_PART_KNOB);
    lv_obj_set_style_pad_all(s_prog_slider, 8, LV_PART_KNOB);
    lv_obj_add_event_cb(s_prog_slider, music_progress_event_cb, LV_EVENT_ALL, NULL);

    lv_obj_t *footer = lv_obj_create(scr);
    lv_obj_set_size(footer, scr_w, MUSIC_FOOTER_H);
    lv_obj_align(footer, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(footer, lv_color_hex(MUSIC_COL_FOOTER), 0);
    lv_obj_set_style_bg_opa(footer, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(footer, 0, 0);
    lv_obj_set_style_pad_all(footer, 8, 0);
    lv_obj_set_style_pad_bottom(footer, MUSIC_GESTURE_PAD, 0);
    lv_obj_set_style_pad_row(footer, 8, 0);
    lv_obj_clear_flag(footer, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(footer, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(footer, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_move_foreground(footer);

    lv_obj_t *ctrl_row = lv_obj_create(footer);
    lv_obj_set_size(ctrl_row, lv_pct(100), 78);
    lv_obj_set_style_bg_opa(ctrl_row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(ctrl_row, 0, 0);
    lv_obj_set_style_pad_all(ctrl_row, 0, 0);
    lv_obj_clear_flag(ctrl_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(ctrl_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ctrl_row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    s_shuffle_btn = music_make_ctrl_btn(ctrl_row, LV_SYMBOL_SHUFFLE, music_shuffle_event_cb, MUSIC_COL_SHUFFLE);
    s_shuffle_label = lv_obj_get_child(s_shuffle_btn, 0);
    music_make_ctrl_btn(ctrl_row, LV_SYMBOL_PREV, music_prev_event_cb, MUSIC_COL_PREV);
    lv_obj_t *play_btn = music_make_ctrl_btn(ctrl_row, LV_SYMBOL_PLAY, music_play_event_cb, MUSIC_COL_PLAY);
    s_play_label = lv_obj_get_child(play_btn, 0);
    music_make_ctrl_btn(ctrl_row, LV_SYMBOL_NEXT, music_next_event_cb, MUSIC_COL_NEXT);
    s_repeat_btn = lv_btn_create(ctrl_row);
    lv_obj_set_size(s_repeat_btn, 112, 70);
    lv_obj_set_style_radius(s_repeat_btn, 16, 0);
    music_btn_quiet(s_repeat_btn);
    lv_obj_add_event_cb(s_repeat_btn, music_repeat_event_cb, LV_EVENT_CLICKED, NULL);
    s_repeat_label = lv_label_create(s_repeat_btn);
    lv_obj_set_style_text_font(s_repeat_label, &lv_font_montserrat_22, 0);
    lv_obj_center(s_repeat_label);
    music_ui_update_play_btn();
    music_shuffle_update_btn();
    music_repeat_update_btn();
    music_progress_refresh();

    music_volume_apply(bsp_extra_codec_volume_get(), false);
    s_keyboard = lv_keyboard_create(scr);
    lv_obj_set_size(s_keyboard, scr_w, 520);
    lv_obj_align(s_keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_text_font(s_keyboard, &lv_font_montserrat_28, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(s_keyboard, lv_color_hex(MUSIC_COL_FOOTER), 0);
    lv_obj_set_style_bg_color(s_keyboard, lv_color_hex(MUSIC_COL_ROW_A), LV_PART_ITEMS);
    lv_obj_set_style_text_color(s_keyboard, lv_color_hex(0xFFFFFF), LV_PART_ITEMS);
    lv_keyboard_set_textarea(s_keyboard, s_search);
    lv_obj_add_flag(s_keyboard, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(s_keyboard, music_keyboard_event_cb, LV_EVENT_ALL, NULL);

    if (s_vol_slider != NULL) {
        lv_obj_move_foreground(s_vol_slider);
    }
    if (s_vol_label != NULL) {
        lv_obj_move_foreground(s_vol_label);
    }
    music_bt_panel_create(scr, scr_w, lv_obj_get_height(scr));
    if (s_bt_timer == NULL) {
        s_bt_timer = lv_timer_create(music_bt_timer_cb, 400, NULL);
    }
    music_bt_refresh_ui();
    if (s_list != NULL && s_iterator != NULL && s_iterator->count > 0) {
        lv_obj_update_layout(scr);
        music_list_show_current();
    }

    lv_indev_t *indev = lv_indev_get_act();
    if (indev != NULL) {
        lv_indev_wait_release(indev);
    }
    if (s_back_btn != NULL) {
        lv_obj_move_foreground(s_back_btn);
    }
    if (s_count_label != NULL) {
        lv_obj_move_foreground(s_count_label);
    }
    if (s_search_btn != NULL) {
        lv_obj_move_foreground(s_search_btn);
    }
    if (s_bt_btn != NULL) {
        lv_obj_move_foreground(s_bt_btn);
    }
    music_ui_update_now();

    s_input_enable_tick = lv_tick_get();
    s_ui_active = true;

    ESP_LOGI(TAG, "Music UI shown, %u tracks, list %d", (unsigned)count,
             (s_list != NULL) ? (int)lv_obj_get_height(s_list) : 0);
}

static void music_search_update_btn(void)
{
    if (s_search_btn_label == NULL) {
        return;
    }
    if (s_search_text[0] == '\0') {
        music_label_set_if_changed(s_search_btn_label, "Kereses");
        return;
    }
    char shown[18];
    snprintf(shown, sizeof(shown), "%s", s_search_text);
    music_label_set_if_changed(s_search_btn_label, shown);
}

static void music_search_show_keyboard(void)
{
    static bool opening = false;
    if (opening || s_search == NULL || s_keyboard == NULL) {
        return;
    }
    opening = true;
    lv_obj_clear_flag(s_search, LV_OBJ_FLAG_HIDDEN);
    lv_obj_align(s_search, LV_ALIGN_BOTTOM_MID, 0, -528);
    lv_keyboard_set_textarea(s_keyboard, s_search);
    lv_obj_clear_flag(s_keyboard, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_search);
    lv_obj_move_foreground(s_keyboard);
    lv_obj_add_state(s_search, LV_STATE_FOCUSED);
    opening = false;
}

static void music_search_refresh_list(void)
{
    music_search_rebuild();
    s_folder_first = 0;
    s_window_first = music_folder_span();
    s_drawn_first = -999;
    s_drawn_folder_first = -999;
    s_drawn_current = -999;
    s_drawn_visible = -999;
    music_ui_update_now();
    music_search_update_btn();
    if (s_list != NULL && s_iterator != NULL && s_iterator->count > 0) {
        if (music_filter_pos_of(s_current) >= music_folder_span()) {
            music_list_show_current();
        } else if (s_browse_dir[0] != '\0' && s_search_text[0] == '\0') {
            s_window_first = music_folder_span();
            music_list_refresh_visible();
        } else {
            music_list_show_current();
            music_list_refresh_visible();
        }
    }
}

static void music_search_btn_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    if (!music_input_ready()) {
        return;
    }
    if (s_search_long) {
        s_search_long = false;
        return;
    }
    music_search_show_keyboard();
}

static void music_search_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (s_search == NULL) {
        return;
    }
    if (code == LV_EVENT_FOCUSED) {
        music_search_show_keyboard();
        return;
    }
    if (code == LV_EVENT_VALUE_CHANGED) {
        const char *text = lv_textarea_get_text(s_search);
        snprintf(s_search_text, sizeof(s_search_text), "%s", text ? text : "");
        if (!s_list_follow) {
            music_search_refresh_list();
        }
        return;
    }
    if (code == LV_EVENT_READY || code == LV_EVENT_CANCEL) {
        music_search_hide_keyboard();
    }
}

static void music_search_clear_cb(lv_event_t *e)
{
    LV_UNUSED(e);
    s_search_long = true;
    if (s_search != NULL) {
        lv_textarea_set_text(s_search, "");
    }
    s_search_text[0] = '\0';
    music_search_hide_keyboard();
    music_search_refresh_list();
}

static void music_keyboard_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY || code == LV_EVENT_CANCEL) {
        music_search_hide_keyboard();
    }
}

static void music_bind_iterator(file_iterator_instance_t *iterator)
{
    s_iterator = iterator;
    if (iterator != NULL && iterator->count > 0) {
        s_current = (int)file_iterator_get_index(iterator);
        if (s_current < 0 || (size_t)s_current >= iterator->count) {
            s_current = 0;
        }
    } else {
        s_current = 0;
    }
}

MusicPlayer::MusicPlayer():
    ESP_Brookesia_PhoneApp("Music Player", &img_app_music_player, true),
    _file_iterator(NULL)
{
}

MusicPlayer::~MusicPlayer()
{
}

bool MusicPlayer::run(void)
{
    if (_file_iterator == NULL) {
        _file_iterator = music_scan_root(MUSIC_DIR_SD, false);
    }
    if (_file_iterator == NULL) {
        ESP_LOGE(TAG, "Music list is empty");
        return false;
    }

    music_bind_iterator(_file_iterator);
    music_order_rebuild(s_current);
    music_ui_create();
    return true;
}

bool MusicPlayer::pause(void)
{
    s_ui_active = false;
    s_pending_play_index = -1;
    s_stop_sent = false;
    if (audio_player_get_state() == AUDIO_PLAYER_STATE_PLAYING) {
        s_user_paused = true;
        audio_player_pause();
    }
    music_ui_clear_refs();
    return true;
}

bool MusicPlayer::resume(void)
{
    if (_file_iterator == NULL) {
        return false;
    }
    music_bind_iterator(_file_iterator);
    if (s_order == NULL || s_order_count == 0 ||
        (!s_shuffle && s_order_count != _file_iterator->count)) {
        music_order_rebuild(s_current);
    }
    music_ui_create();
    if (s_user_paused && audio_player_get_state() == AUDIO_PLAYER_STATE_PAUSE) {
        audio_player_resume();
        s_user_paused = false;
        music_ui_update_play_btn();
    }
    return true;
}

bool MusicPlayer::back(void)
{
    notifyCoreClosed();
    return true;
}

bool MusicPlayer::close(void)
{
    s_ui_active = false;
    s_track_ended = false;
    s_expect_auto_next = false;
    s_pending_play_index = -1;
    s_stop_sent = false;
    s_user_paused = false;
    s_resume_pending = false;
    s_play_gen = s_play_gen + 1;
    if (s_play_task != NULL) {
        xTaskNotifyGive(s_play_task);
    }
    if (music_player_busy()) {
        if (audio_player_stop() != ESP_OK) {
            ESP_LOGE(TAG, "audio_player_stop failed");
        }
    }
    music_ui_clear_refs();
    lv_obj_clean(lv_scr_act());
    s_iterator = NULL;
    s_browse_dir[0] = '\0';
    s_search_text[0] = '\0';
    return true;
}

bool MusicPlayer::init(void)
{
    if (bsp_extra_player_init() != ESP_OK) {
        ESP_LOGE(TAG, "Play init failed");
        return false;
    }

    _file_iterator = music_scan_root(MUSIC_DIR_SD, true);
    if (_file_iterator == NULL) {
        ESP_LOGE(TAG, "SD music list create failed");
        return false;
    }
    s_iterator = _file_iterator;
    music_order_rebuild(0);
    bsp_extra_player_register_callback(music_audio_cb, NULL);
    music_bt_init();
    bsp_extra_set_pcm_sink(music_bt_pcm_sink);
    if (s_play_task == NULL) {
        if (xTaskCreate(music_play_worker, "musicplay", 8192, NULL, 4, &s_play_task) != pdPASS) {
            s_play_task = NULL;
            ESP_LOGE(TAG, "Track change task failed");
        }
    }
    if (s_end_timer == NULL) {
        s_end_timer = lv_timer_create(music_end_timer_cb, 50, NULL);
    }

    return true;
}
