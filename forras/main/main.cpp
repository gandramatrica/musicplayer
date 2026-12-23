#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_check.h"
#include "esp_memory_utils.h"
#include "esp_heap_caps.h"
#include "lvgl.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "bsp_board_extra.h"

#include "esp_brookesia.hpp"
#include "app_examples/phone/squareline/src/phone_app_squareline.hpp"
#include "apps.h"

static const char *TAG = "main";

/* Software version for About device */
#define APP_SOFTWARE_VERSION    "v3.3.0"
const char *app_software_version = APP_SOFTWARE_VERSION;

#define SCREEN_IDLE_OFF_MS      (60 * 1000)
#define SCREEN_BRIGHTNESS_MIN   (20)
#define SCREEN_BRIGHTNESS_MAX   (100)

static lv_obj_t *s_wake_layer = NULL;
static bool s_screen_asleep = false;

static int screen_saved_brightness(void)
{
    int brightness = SCREEN_BRIGHTNESS_MAX;
    nvs_handle_t handle;
    if (nvs_open("storage", NVS_READONLY, &handle) == ESP_OK) {
        int32_t value = SCREEN_BRIGHTNESS_MAX;
        if (nvs_get_i32(handle, "brightness", &value) == ESP_OK) {
            brightness = (int)value;
        }
        nvs_close(handle);
    }
    if (brightness < SCREEN_BRIGHTNESS_MIN) {
        brightness = SCREEN_BRIGHTNESS_MIN;
    }
    if (brightness > SCREEN_BRIGHTNESS_MAX) {
        brightness = SCREEN_BRIGHTNESS_MAX;
    }
    return brightness;
}

static void screen_wake_event(lv_event_t *e)
{
    (void)e;
    if (!s_screen_asleep) {
        return;
    }

    s_screen_asleep = false;
    if (s_wake_layer != NULL) {
        lv_obj_del(s_wake_layer);
        s_wake_layer = NULL;
    }
    lv_disp_trig_activity(NULL);
    bsp_display_brightness_set(screen_saved_brightness());
    ESP_LOGI(TAG, "Screen wake");
}

extern "C" void phone_screen_wake(void)
{
    lv_disp_trig_activity(NULL);
    screen_wake_event(NULL);
}

static void screen_sleep_now(void)
{
    if (s_screen_asleep) {
        return;
    }

    s_wake_layer = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_wake_layer);
    lv_obj_set_size(s_wake_layer, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_wake_layer, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(s_wake_layer, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(s_wake_layer, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_wake_layer, screen_wake_event, LV_EVENT_PRESSED, NULL);
    s_screen_asleep = true;
    bsp_display_backlight_off();
    ESP_LOGI(TAG, "Screen sleep");
}

static void screen_sleep_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "Screen sleep armed, idle %d ms", SCREEN_IDLE_OFF_MS);
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(500));
        if (s_screen_asleep) {
            continue;
        }
        if (!bsp_display_lock(100)) {
            continue;
        }
        if (lv_disp_get_inactive_time(NULL) >= SCREEN_IDLE_OFF_MS) {
            screen_sleep_now();
        }
        bsp_display_unlock();
    }
}

extern "C" void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    ESP_ERROR_CHECK(bsp_spiffs_mount());
    ESP_LOGI(TAG, "SPIFFS mount successfully");

#if CONFIG_EXAMPLE_ENABLE_SD_CARD
    esp_err_t sd_ret = ESP_FAIL;
    bool sd_card_available = false;
    for (int attempt = 0; attempt < 4; attempt++) {
        if (attempt > 0) {
            vTaskDelay(pdMS_TO_TICKS(300));
            ESP_LOGW(TAG, "SD card mount retry %d", attempt);
        }
        sd_ret = bsp_sdcard_mount();
        if (sd_ret == ESP_OK) {
            ESP_LOGI(TAG, "SD card mount successfully");
            sd_card_available = true;
            break;
        }
        ESP_LOGW(TAG, "SD card mount failed (err: 0x%x)", sd_ret);
    }
    if (!sd_card_available) {
        ESP_LOGW(TAG, "SD card mount failed (err: 0x%x), continuing without SD card", sd_ret);
    }
#endif

    ESP_ERROR_CHECK(bsp_extra_codec_init());

    bsp_display_cfg_t cfg = {
        .lvgl_port_cfg = ESP_LVGL_PORT_INIT_CONFIG(),
        .buffer_size = BSP_LCD_H_RES * BSP_LCD_V_RES,
        // .buffer_size = BSP_LCD_DRAW_BUFF_SIZE,
        .double_buffer = BSP_LCD_DRAW_BUFF_DOUBLE,
        .flags = {
            .buff_dma = false,
            .buff_spiram = true,
            .sw_rotate = false,
        }
    };
    bsp_display_start_with_config(&cfg);
    bsp_display_backlight_on();

    bsp_display_lock(0);

    ESP_Brookesia_Phone *phone = new ESP_Brookesia_Phone();
    assert(phone != nullptr && "Failed to create phone");

    ESP_Brookesia_PhoneStylesheet_t *phone_stylesheet = new ESP_Brookesia_PhoneStylesheet_t ESP_BROOKESIA_PHONE_800_1280_DARK_STYLESHEET();
    ESP_BROOKESIA_CHECK_NULL_EXIT(phone_stylesheet, "Create phone stylesheet failed");
    ESP_BROOKESIA_CHECK_FALSE_EXIT(phone->addStylesheet(*phone_stylesheet), "Add phone stylesheet failed");
    ESP_BROOKESIA_CHECK_FALSE_EXIT(phone->activateStylesheet(*phone_stylesheet), "Activate phone stylesheet failed");

    assert(phone->begin() && "Failed to begin phone");

    PhoneAppSquareline *smart_gadget = new PhoneAppSquareline();
    assert(smart_gadget != nullptr && "Failed to create phone app squareline");
    assert((phone->installApp(smart_gadget) >= 0) && "Failed to install phone app squareline");

    Calculator *calculator = new Calculator();
    assert(calculator != nullptr && "Failed to create calculator");
    assert((phone->installApp(calculator) >= 0) && "Failed to begin calculator");

    MusicPlayer *music_player = new MusicPlayer();
    assert(music_player != nullptr && "Failed to create music_player");
    assert((phone->installApp(music_player) >= 0) && "Failed to begin music_player");

    AppSettings *app_settings = new AppSettings();
    assert(app_settings != nullptr && "Failed to create app_settings");
    assert((phone->installApp(app_settings) >= 0) && "Failed to begin app_settings");

    Game2048 *game_2048 = new Game2048();
    assert(game_2048 != nullptr && "Failed to create game_2048");
    assert((phone->installApp(game_2048) >= 0) && "Failed to begin game_2048");

    Camera *camera = new Camera(BSP_LCD_H_RES, BSP_LCD_V_RES);
    assert(camera != nullptr && "Failed to create camera");
    assert((phone->installApp(camera) >= 0) && "Failed to begin camera");

    AppImageDisplay *image = new AppImageDisplay();
    assert(image != nullptr && "Failed to create image");
    assert((phone->installApp(image) >= 0) && "Failed to begin image");

    NewApp *new_app = new NewApp(BSP_LCD_H_RES, BSP_LCD_V_RES);
    assert(new_app != nullptr && "Failed to create new_app");
    assert((phone->installApp(new_app) >= 0) && "Failed to begin new_app");

    TouchDraw *touch_draw = new TouchDraw(800, 1280);
    assert(touch_draw != nullptr && "Failed to create touch_draw");
    assert((phone->installApp(touch_draw) >= 0) && "Failed to begin touch_draw");
#if CONFIG_EXAMPLE_ENABLE_SD_CARD
    if (sd_card_available) {
        ESP_LOGI(TAG, "SD card available, enabling Video Player");
        AppVideoPlayer *app_video_player = new AppVideoPlayer(BSP_LCD_H_RES, BSP_LCD_V_RES);
        assert(app_video_player != nullptr && "Failed to create app_video_player");
        assert((phone->installApp(app_video_player) >= 0) && "Failed to begin app_video_player");
    } else {
        ESP_LOGW(TAG, "SD card not available, skipping Video Player installation");
    }
#endif

    if (xTaskCreate(screen_sleep_task, "scr_sleep", 3072, NULL, 3, NULL) != pdPASS) {
        ESP_LOGW(TAG, "Screen sleep task failed");
    }

    bsp_display_unlock();
}