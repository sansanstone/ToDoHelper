/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "th_bsp.h"

#include <string.h>

#include "bsp/display.h"
#include "bsp/esp32_p4_function_ev_board.h"
#include "bsp/touch.h"
#include "driver/i2c_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_touch_gt911.h"
#include "esp_lv_adapter.h"

static const char *TAG = "bsp";

/*
 * Display bring-up numbers (ESP32-P4 Function EV Board, 1024x600 MIPI-DSI).
 *
 * TRIPLE_FULL is used so that LVGL renders directly into the panel's own PSRAM
 * frame buffers. The PARTIAL modes allocate the LVGL draw buffer from internal
 * RAM (hardcoded non-PSRAM in esp_lvgl_adapter), which would starve the network /
 * DMA / task-stack budget on this board. FULL mode needs the panel to have been
 * created with exactly 3 frame buffers (CONFIG_BSP_LCD_DPI_BUFFER_NUMS=3).
 */
#define TH_BSP_DISPLAY_BUFFER_HEIGHT 50
/*
 * LVGL task stack.
 *
 * This is the same task that *renders*, because LV_DRAW_SW_DRAW_UNIT_CNT = 1
 * means LVGL has no separate draw thread. With FreeType enabled, glyph
 * rasterisation runs on this stack, and LVGL's own configuration note says
 * "If FreeType or ThorVG is enabled, it is recommended to set it to 32KB or
 * more". Keep it internal: this task writes NVS, and a cache-disabled flash
 * write cannot access a PSRAM stack.
 */
#define TH_BSP_DISPLAY_TASK_STACK    (32 * 1024)
#define TH_BSP_DISPLAY_PPA_ACCEL     true

static bool s_ready;
static lv_display_t *s_display;
static esp_lcd_touch_handle_t s_touch;
static esp_lcd_panel_io_handle_t s_touch_io;
static uint8_t s_brightness = 100;

/* ------------------------------------------------------------------------- */
/* Locking                                                                   */
/* ------------------------------------------------------------------------- */

bool th_bsp_lock(int32_t timeout_ms)
{
    /* esp_lv_adapter_lock() uses a recursive mutex, so nesting is allowed. */
    return esp_lv_adapter_lock(timeout_ms) == ESP_OK;
}

void th_bsp_unlock(void)
{
    esp_lv_adapter_unlock();
}

/* ------------------------------------------------------------------------- */
/* Brightness (real LEDC PWM backlight on the P4 Function EV Board)          */
/* ------------------------------------------------------------------------- */

esp_err_t th_bsp_set_brightness(uint8_t percent)
{
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (percent > 100) {
        percent = 100;
    }

    esp_err_t err = bsp_display_brightness_set((int)percent);
    if (err != ESP_OK) {
        SYS_LOGW(TAG, "backlight brightness set failed: %s", esp_err_to_name(err));
        return err;
    }
    s_brightness = percent;
    sys_events_post(SYS_EVENT_BRIGHTNESS, &percent, sizeof(percent));
    return ESP_OK;
}

uint8_t th_bsp_get_brightness(void)
{
    return s_brightness;
}

esp_err_t th_bsp_restore_brightness(void)
{
    int32_t stored = sys_config_get_i32_or(SYS_KEY_BRIGHTNESS, 100);
    if (stored < 0) {
        stored = 0;
    }
    if (stored > 100) {
        stored = 100;
    }
    return th_bsp_set_brightness((uint8_t)stored);
}

/* ------------------------------------------------------------------------- */
/* Init                                                                      */
/* ------------------------------------------------------------------------- */

/*
 * GT911 touch bring-up with address auto-detection.
 *
 * The BSP hardcodes the 0x5D address. Some ESP32-P4 Function EV Board
 * revisions strap the GT911 to its backup address 0x14 instead, so probe both
 * before declaring the touch controller unavailable.
 */
static esp_err_t touch_try_address(i2c_master_bus_handle_t bus, uint8_t addr,
                                   esp_lcd_touch_handle_t *ret_touch)
{
    const esp_lcd_touch_config_t tp_cfg = {
        .x_max = BSP_LCD_H_RES,
        .y_max = BSP_LCD_V_RES,
        .rst_gpio_num = BSP_LCD_TOUCH_RST,
        .int_gpio_num = BSP_LCD_TOUCH_INT,
        .levels = {
            .reset = 0,
            .interrupt = 0,
        },
        .flags = {
            .swap_xy = 0,
#if CONFIG_BSP_LCD_TYPE_1024_600
            .mirror_x = 1,
            .mirror_y = 1,
#else
            .mirror_x = 0,
            .mirror_y = 0,
#endif
        },
    };
    esp_lcd_panel_io_i2c_config_t io_cfg = ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG();
    io_cfg.dev_addr = addr;
    io_cfg.scl_speed_hz = CONFIG_BSP_I2C_CLK_SPEED_HZ;

    esp_lcd_panel_io_handle_t io = NULL;
    esp_err_t err = esp_lcd_new_panel_io_i2c(bus, &io_cfg, &io);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_lcd_touch_new_i2c_gt911(io, &tp_cfg, ret_touch);
    if (err != ESP_OK) {
        esp_lcd_panel_io_del(io);
        return err;
    }
    s_touch_io = io;
    return ESP_OK;
}

static bool touch_init(void)
{
    esp_err_t err = bsp_i2c_init();
    if (err != ESP_OK) {
        SYS_LOGW(TAG, "touch I2C init failed: %s", esp_err_to_name(err));
        return false;
    }
    i2c_master_bus_handle_t bus = bsp_i2c_get_handle();
    static const uint8_t addresses[] = {
        ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS,
        ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS_BACKUP,
    };
    for (size_t i = 0; i < sizeof(addresses); i++) {
        uint8_t addr = addresses[i];
        esp_err_t perr = i2c_master_probe(bus, addr, 100);
        if (perr != ESP_OK) {
            SYS_LOGW(TAG, "touch probe 0x%02X: %s", addr, esp_err_to_name(perr));
            continue;
        }
        SYS_LOGI(TAG, "touch ACK at 0x%02X", addr);
        if (touch_try_address(bus, addr, &s_touch) == ESP_OK && s_touch != NULL) {
            SYS_LOGI(TAG, "GT911 ready at 0x%02X", addr);
            return true;
        }
        SYS_LOGW(TAG, "GT911 init failed at 0x%02X", addr);
    }
    return false;
}

static esp_err_t lcd_and_touch_init(void)
{
    bsp_display_config_t disp_hw = {
        .hdmi_resolution = BSP_HDMI_RES_NONE,
        .dsi_bus = {
            .phy_clk_src = MIPI_DSI_PHY_CLK_SRC_DEFAULT,
            .lane_bit_rate_mbps = BSP_LCD_MIPI_DSI_LANE_BITRATE_MBPS,
        },
    };
    bsp_lcd_handles_t handles = {0};
    esp_err_t err = bsp_display_new_with_handles(&disp_hw, &handles);
    if (err != ESP_OK) {
        SYS_LOGE(TAG, "display panel init failed: %s", esp_err_to_name(err));
        return err;
    }

    esp_lv_adapter_display_config_t disp_cfg = ESP_LV_ADAPTER_DISPLAY_MIPI_DEFAULT_CONFIG(
        handles.panel, handles.io, BSP_LCD_H_RES, BSP_LCD_V_RES, ESP_LV_ADAPTER_ROTATE_0);
    disp_cfg.tear_avoid_mode = ESP_LV_ADAPTER_TEAR_AVOID_MODE_TRIPLE_FULL;
    disp_cfg.profile.buffer_height = TH_BSP_DISPLAY_BUFFER_HEIGHT;
    disp_cfg.profile.use_psram = true;
    disp_cfg.profile.enable_ppa_accel = TH_BSP_DISPLAY_PPA_ACCEL;

    s_display = esp_lv_adapter_register_display(&disp_cfg);
    if (s_display == NULL) {
        SYS_LOGE(TAG, "LVGL display registration failed");
        return ESP_FAIL;
    }

    /* Touch is optional: a failed GT911 probe must not stop the UI. */
    if (touch_init()) {
        esp_lv_adapter_touch_config_t touch_cfg =
            ESP_LV_ADAPTER_TOUCH_DEFAULT_CONFIG(s_display, s_touch);
        touch_cfg.scale.x = 1.0f;
        touch_cfg.scale.y = 1.0f;
        if (esp_lv_adapter_register_touch(&touch_cfg) == NULL) {
            SYS_LOGW(TAG, "LVGL touch registration failed");
        }
    } else {
        SYS_LOGW(TAG, "touch controller unavailable");
    }

    err = esp_lv_adapter_start();
    if (err != ESP_OK) {
        SYS_LOGE(TAG, "LVGL adapter start failed: %s", esp_err_to_name(err));
        return err;
    }
    return ESP_OK;
}

esp_err_t th_bsp_init(void)
{
    if (s_ready) {
        return ESP_OK;
    }

    /*
     * Initialise the LVGL adapter before the BSP so the render task gets the
     * 32 KB stack FreeType needs and the stack stays in internal RAM.
     */
    if (!esp_lv_adapter_is_initialized()) {
        esp_lv_adapter_config_t adapter_cfg = ESP_LV_ADAPTER_DEFAULT_CONFIG();
        adapter_cfg.task_stack_size = TH_BSP_DISPLAY_TASK_STACK;
        adapter_cfg.stack_in_psram = false;
        esp_err_t aerr = esp_lv_adapter_init(&adapter_cfg);
        if (aerr != ESP_OK) {
            SYS_LOGE(TAG, "LVGL adapter init failed: %s", esp_err_to_name(aerr));
            return aerr;
        }
        SYS_LOGI(TAG, "LVGL adapter pre-initialised (task stack %u KB, internal)",
                 (unsigned)(TH_BSP_DISPLAY_TASK_STACK / 1024));
    }

    esp_err_t err = lcd_and_touch_init();
    if (err != ESP_OK) {
        return err;
    }

    s_ready = true;

    /* The P4 Function EV Board has no status LED; the facade keeps the state
     * machine as a no-op so business code stays board-agnostic. */
    (void)th_bsp_led_set_base(TH_BSP_LED_STANDBY);

    esp_err_t berr = th_bsp_buttons_start();
    if (berr != ESP_OK && berr != ESP_ERR_NOT_SUPPORTED) {
        SYS_LOGW(TAG, "buttons unavailable");
    }
    if (th_bsp_idle_init() != ESP_OK) {
        SYS_LOGW(TAG, "idle watchdog unavailable");
    }

    (void)th_bsp_restore_brightness();

    SYS_LOGI(TAG, "ready: %dx%d MIPI-DSI, tear-avoid=triple-full (draw buffers in PSRAM), ppa=%d, brightness=%u%%",
             BSP_LCD_H_RES, BSP_LCD_V_RES, (int)TH_BSP_DISPLAY_PPA_ACCEL, s_brightness);
    return ESP_OK;
}

lv_display_t *th_bsp_display(void)
{
    return s_display;
}
