/*
 * SPDX-FileCopyrightText: 2026 ToDoHelper
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file th_bsp.h
 * @brief L1 board facade for ESP32-P4 Function EV Board (P4 + onboard C6).
 *
 * Business components must go through this facade instead of calling the
 * board BSP directly, so the board can be swapped in one place.
 *
 * The symbol prefix is `th_bsp_` (not `bsp_`) because the BSP
 * already exports `bsp_display_*` / `bsp_sdcard_*` / `bsp_led_*`.
 *
 * Display bring-up registers the BSP's MIPI-DSI panel and GT911 touch with
 * esp_lvgl_adapter; the adapter owns the LVGL task, tear-avoidance and input
 * devices.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "lvgl.h"

#include "sys_utils.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Status LED policy, mapped to colours by the facade. */
typedef enum {
    TH_BSP_LED_OFF = 0,
    TH_BSP_LED_STANDBY,  /**< gentle steady white: powered / offline baseline */
    TH_BSP_LED_WIFI,     /**< soft blue: WiFi connected baseline */
    TH_BSP_LED_SYNC,     /**< cyan: sync / focus break */
    TH_BSP_LED_ERROR,    /**< red: failed state, needs attention */
    TH_BSP_LED_FOCUS,    /**< soft violet: focus / pomodoro session running */
    TH_BSP_LED_REMINDER, /**< warm amber: todo due reminder alert */
    TH_BSP_LED_AI,       /**< ice blue: AI thinking / speaking */
} th_bsp_led_state_t;

/**
 * @brief Bring up display + LVGL + touch, then the idle watchdog. Idempotent.
 *
 * 1024x600 MIPI-DSI panel (EK79007) + GT911 touch, triple-full tear avoidance
 * so the LVGL draw buffers are the panel's PSRAM frame buffers, PPA acceleration
 * enabled, and a 32 KB internal-RAM render task stack for FreeType.
 */
esp_err_t th_bsp_init(void);

/** @brief The LVGL display created by the adapter, or NULL before th_bsp_init(). */
lv_display_t *th_bsp_display(void);

/**
 * @brief Take the LVGL adapter lock. The lock is recursive, so nesting inside a
 *        UI callback is safe.
 */
bool th_bsp_lock(int32_t timeout_ms);

/** @brief Release the LVGL adapter lock. */
void th_bsp_unlock(void);

/* ---- Brightness -------------------------------------------------------- */

/**
 * @brief Backlight brightness in percent (0..100).
 *
 * The P4 Function EV Board drives its backlight with LEDC PWM, so this is real
 * hardware dimming. The value is persisted via SYS_EVENT_BRIGHTNESS.
 *
 * May be called from any task.
 */
esp_err_t th_bsp_set_brightness(uint8_t percent);

/** @brief Last brightness value set, in percent. */
uint8_t th_bsp_get_brightness(void);

/** @brief Convenience: restore the user-configured active brightness. */
esp_err_t th_bsp_restore_brightness(void);

/* ---- Input ------------------------------------------------------------- */

/** @brief Buttons are not present on the P4 Function EV Board (returns ESP_ERR_NOT_SUPPORTED). */
esp_err_t th_bsp_buttons_start(void);

/**
 * @brief Start the idle watchdog (500 ms poll) that posts SYS_EVENT_IDLE_TIMEOUT.
 *
 * The timeout comes from NVS key `idle_timeout` (seconds, default 30).
 * Called by th_bsp_init(); exposed so tests can restart it after changing NVS.
 */
esp_err_t th_bsp_idle_init(void);

/** @brief Stop the idle watchdog. */
esp_err_t th_bsp_idle_stop(void);

/**
 * @brief Report user interaction. Feeds the adapter activity tracker and the
 *        project idle timer used by FR6 (auto idle after 30 s).
 */
void th_bsp_report_activity(void);

/** @brief Milliseconds since the last reported user interaction. */
uint32_t th_bsp_idle_ms(void);

/** @brief True while the idle timeout configured in NVS has elapsed. */
bool th_bsp_is_idle(void);

/** @brief Re-evaluate the idle flag; posts SYS_EVENT_IDLE_TIMEOUT on entry. */
void th_bsp_poll_idle(void);

/**
 * @brief Control whether touch activity automatically wakes from idle.
 *
 * When false and the device is in idle, LVGL touch events no longer trigger
 * th_bsp_report_activity() so interactive standby gestures can run.
 * Always restore to true when leaving the idle screen.
 */
void th_bsp_idle_set_touch_wake(bool enabled);

/** @brief Current touch-wake enable flag (default true). */
bool th_bsp_idle_get_touch_wake(void);

/* ---- Status LED (no-op state machine: the P4 board has no status LED) --- */

/**
 * @brief Set a transient LED overlay (FOCUS/SYNC/REMINDER/AI/ERROR).
 *
 * Passing TH_BSP_LED_OFF clears the transient overlay and automatically
 * restores the steady-on baseline state (e.g. TH_BSP_LED_WIFI or STANDBY).
 */
esp_err_t th_bsp_led_set(th_bsp_led_state_t state);

/** @brief Set the steady-on baseline LED state restored when idle. */
esp_err_t th_bsp_led_set_base(th_bsp_led_state_t base);

/** @brief Manually enable/disable the status LED (e.g. long-press VOLDOWN). */
esp_err_t th_bsp_led_set_enabled(bool enabled);

/** @brief True when the status LED is not manually muted. */
bool th_bsp_led_is_enabled(void);

/** @brief Enable/disable night quiet dimming on the status LED. */
void th_bsp_led_set_quiet(bool quiet);

/* ---- SD card ----------------------------------------------------------- */

/** @brief Mount the SD card. Returns ESP_OK when it is (already) mounted. */
esp_err_t th_bsp_sdcard_mount(void);

esp_err_t th_bsp_sdcard_unmount(void);

bool th_bsp_sdcard_mounted(void);

const char *th_bsp_sdcard_mount_point(void);

/* ---- Audio (lazy) ------------------------------------------------------ */

/**
 * @brief Initialise I2S + codec devices on first use.
 *
 * Audio hardware failures must not block boot, so callers treat a failure as
 * "no speaker/microphone" and degrade (FR7).
 */
esp_err_t th_bsp_audio_init(void);

/** @brief Speaker codec handle, or NULL when unavailable. */
void *th_bsp_audio_speaker(void);

/** @brief Microphone codec handle, or NULL when unavailable. */
void *th_bsp_audio_mic(void);

/** @brief True when the speaker path was successfully created. */
bool th_bsp_audio_available(void);

#ifdef __cplusplus
}
#endif
