#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MUSIC_BT_MAX_DEVICES 12

typedef struct {
    char status[96];
    char names[MUSIC_BT_MAX_DEVICES][64];
    int device_count;
    bool scanning;
    bool connected;
    bool c6_needed;
    bool busy;
    int c6_pct;
} music_bt_view_t;

void music_bt_init(void);
bool music_bt_pcm_sink(const void *audio_buffer, size_t len, uint32_t sample_rate, int channels, int bits);
void music_bt_set_volume(int volume_pct);
void music_bt_request_scan(void);
void music_bt_request_panel_open(void);
void music_bt_request_connect(int index);
void music_bt_request_reconnect(void);
void music_bt_request_disconnect(void);
void music_bt_request_forget(int index);
void music_bt_request_clear(void);
void music_bt_request_install_c6(void);
bool music_bt_get_view(music_bt_view_t *view);
int music_bt_take_media_command(void);
bool music_bt_take_peer_volume(int *volume_pct);

#define MUSIC_BT_MEDIA_NONE      0
#define MUSIC_BT_MEDIA_PLAY      1
#define MUSIC_BT_MEDIA_PAUSE     2
#define MUSIC_BT_MEDIA_STOP      3
#define MUSIC_BT_MEDIA_NEXT      4
#define MUSIC_BT_MEDIA_PREV      5
#define MUSIC_BT_MEDIA_VOL_UP    6
#define MUSIC_BT_MEDIA_VOL_DOWN  7

#ifdef __cplusplus
}
#endif
